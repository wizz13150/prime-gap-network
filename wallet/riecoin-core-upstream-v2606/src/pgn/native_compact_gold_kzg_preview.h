#pragma once
#include <blst.h>
#include "gold_kzg_setup.h"
#include "native_autonomous_receipt.h"
#include <sstream>

namespace pgn::core::compact_gold_audit::kzg_preview {
constexpr size_t Samples = 8;
using Field = blst_fr;
using Polynomial = std::vector<Field>;
using Indices = std::array<unsigned,Samples>;
using Counts = std::array<uint64_t,Samples>;

inline Field field_from_u64(uint64_t value)
{
    Field result{};
    const uint64_t limbs[4]{value,0,0,0};
    blst_fr_from_uint64(&result,limbs);
    return result;
}

inline Field add(Field a, const Field& b) { blst_fr_add(&a,&a,&b); return a; }
inline Field sub(Field a, const Field& b) { blst_fr_sub(&a,&a,&b); return a; }
inline Field mul(Field a, const Field& b) { blst_fr_mul(&a,&a,&b); return a; }

inline Polynomial vanishing(const Indices& indices, size_t skip = Samples)
{
    Polynomial polynomial{field_from_u64(1)};
    for (size_t i=0; i<Samples; ++i) {
        if (i==skip) continue;
        const Field x=field_from_u64(indices[i]);
        Polynomial next(polynomial.size()+1);
        for (size_t j=0; j<polynomial.size(); ++j) {
            next[j]=sub(next[j],mul(x,polynomial[j]));
            next[j+1]=add(next[j+1],polynomial[j]);
        }
        polynomial=std::move(next);
    }
    return polynomial;
}

inline Field at(const Polynomial& poly, Field x)
{
    Field value{};
    for (auto it=poly.rbegin(); it!=poly.rend(); ++it) value=add(*it,mul(x,value));
    return value;
}

inline Polynomial interpolate(const Indices& indices, const Counts& counts)
{
    Polynomial polynomial(Samples);
    for (size_t i=0; i<Samples; ++i) {
        if (counts[i]==0) continue;
        const auto basis=vanishing(indices,i);
        const auto denominator=at(basis,field_from_u64(indices[i]));
        Field inverse{};
        blst_fr_inverse(&inverse,&denominator);
        const Field weight=mul(field_from_u64(counts[i]),inverse);
        for (size_t j=0; j<Samples; ++j) polynomial[j]=add(polynomial[j],mul(basis[j],weight));
    }
    return polynomial;
}

template <size_t Bytes>
std::array<unsigned char,Bytes> parse(std::istream& input)
{
    std::string hex;
    if (!(input>>hex) || hex.size()!=Bytes*2) throw std::runtime_error("Missing fixture point");
    std::array<unsigned char,Bytes> wire{};
    for (size_t i=0; i<Bytes; ++i) wire[i]=static_cast<unsigned char>(std::stoul(hex.substr(i*2,2),nullptr,16));
    return wire;
}

inline blst_p1_affine import1(const std::array<unsigned char,48>& wire)
{
    blst_p1_affine value{};
    if (blst_p1_uncompress(&value,wire.data())!=BLST_SUCCESS ||
        !blst_p1_affine_in_g1(&value) || blst_p1_affine_is_inf(&value))
        throw std::runtime_error("Invalid fixture G1");
    return value;
}
inline blst_p2_affine import2(const std::array<unsigned char,96>& wire)
{
    blst_p2_affine value{};
    if (blst_p2_uncompress(&value,wire.data())!=BLST_SUCCESS ||
        !blst_p2_affine_in_g2(&value) || blst_p2_affine_is_inf(&value))
        throw std::runtime_error("Invalid fixture G2");
    return value;
}

struct Setup {
    std::array<blst_p1_affine,Samples> first;
    std::array<blst_p2_affine,Samples+1> second;
};
struct Opening {
    std::array<unsigned char,48> root;
    std::array<unsigned char,48> proof;
    Indices indices;
    Counts counts;
};

inline bool verify(const Opening& sample, const Setup& setup)
{
    std::array<bool,100> seen{};
    for (unsigned i : sample.indices) {
        if (i>=seen.size() || seen[i]) return false;
        seen[i]=true;
    }
    const auto root=import1(sample.root);
    const auto proof=import1(sample.proof);
    const auto poly=interpolate(sample.indices,sample.counts);
    const auto divisor=vanishing(sample.indices);
    blst_p1 left{};
    blst_p1_from_affine(&left,&root);
    for (size_t i=0; i<poly.size(); ++i) {
        blst_scalar scalar{};
        blst_scalar_from_fr(&scalar,&poly[i]);
        blst_p1 term{};
        blst_p1_from_affine(&term,&setup.first[i]);
        blst_p1_mult(&term,&term,scalar.b,255);
        blst_p1_cneg(&term,true);
        blst_p1_add_or_double(&left,&left,&term);
    }
    blst_p2 right{};
    blst_p2_from_affine(&right,&setup.second.back());
    for (size_t i=0; i<Samples; ++i) {
        blst_scalar scalar{};
        blst_scalar_from_fr(&scalar,&divisor[i]);
        blst_p2 term{};
        blst_p2_from_affine(&term,&setup.second[i]);
        blst_p2_mult(&term,&term,scalar.b,255);
        blst_p2_add_or_double(&right,&right,&term);
    }
    if (blst_p1_is_inf(&left) || blst_p2_is_inf(&right)) return false;
    blst_p1 negProof{};
    blst_p1_from_affine(&negProof,&proof);
    blst_p1_cneg(&negProof,true);
    blst_p1_affine leftAffine{}, negProofAffine{};
    blst_p2_affine rightAffine{};
    blst_p1_to_affine(&leftAffine,&left);
    blst_p1_to_affine(&negProofAffine,&negProof);
    blst_p2_to_affine(&rightAffine,&right);
    blst_fp12 a{}, b{};
    blst_miller_loop(&a,&setup.second[0],&leftAffine);
    blst_miller_loop(&b,&rightAffine,&negProofAffine);
    blst_fp12_mul(&a,&a,&b);
    blst_final_exp(&a,&a);
    return blst_fp12_is_one(&a);
}



inline std::optional<SampleLeaves> VerifyCompactCountOpenings(const CScript& wire,
    const ReportScope& report, const Partitions& indices, const Hash& expected)
{
    if (wire.size()!=1+96+Samples*8 || wire[0]!=0x4b || SlotCount*SamplesPerSlot!=Samples) return {};
    Opening opening{};
    std::copy_n(wire.begin()+1,48,opening.root.begin());
    std::copy_n(wire.begin()+49,48,opening.proof.begin());
    Hash derived{};
    CSHA256{}.Write(opening.root.data(),opening.root.size()).Finalize(derived.data());
    if (derived!=expected) return {};
    size_t cursor=97;
    SampleLeaves leaves{};
    for (size_t slot=0;slot<SlotCount;++slot) {
        for (size_t idx=0;idx<SamplesPerSlot;++idx) {
            uint64_t count=0;
            for (size_t byte=0;byte<8;++byte) count|=uint64_t(wire[cursor++])<<(8*byte);
            const size_t sample=slot*SamplesPerSlot+idx;
            opening.counts[sample]=count;
            opening.indices[sample]=indices[slot][idx];
            leaves[slot][idx]=CountLeaf(report,indices[slot][idx],count,Hash{});
        }
    }
    try {
        static const Setup setup=[] {
            Setup points{};
            for (size_t i=0;i<points.first.size();++i) {
                std::istringstream hex(FirstSetupPoints[i]);
                points.first[i]=import1(parse<48>(hex));
            }
            for (size_t i=0;i<points.second.size();++i) {
                std::istringstream hex(SecondSetupPoints[i]);
                points.second[i]=import2(parse<96>(hex));
            }
            return points;
        }();
        if (verify(opening,setup)) return leaves;
    } catch (const std::exception&) {}
    return {};
}

constexpr std::string_view CompactEarlyTag{"PGN-EARLY-COUNT-1"};
// The same receipt for a report that is not its block's Gold (ReadOpenReportAudit): its place in the
// block's report batch follows the scientific root. Same length as CompactEarlyTag. A Gold keeps the
// first form, so every receipt has one canonical encoding.
constexpr std::string_view CompactEarlyReportTag{"PGN-EARLY-COUNT-2"};

inline bool IsCompactEarlyReceipt(std::span<const uint8_t> encoded)
{
    return IsAutonomousReceipt(encoded) || (encoded.size()>=CompactEarlyTag.size() &&
        (std::ranges::equal(encoded.first(CompactEarlyTag.size()),CompactEarlyTag) ||
         std::ranges::equal(encoded.first(CompactEarlyReportTag.size()),CompactEarlyReportTag)));
}

inline std::optional<Bytes> EncodeCompactEarlyReceipt(const CompactEarlyReceipt& receipt,WireBudget limits)
{
    if (receipt.autonomous) return EncodeAutonomousReceipt(receipt, limits);
    const auto& terms=receipt.terms;
    const auto& report=terms.report;
    const auto& counts=receipt.sampled_counts;
    const auto& place=report.proof;
    const bool batch_member=place.report_index!=0 || !place.report_path.empty();
    if (counts.size()!=161 || counts[0]!=0x4b || !ValidGoldClaimShape(report,limits.scripts) ||
        place.report_path.size()>MaximumReportPath || place.report_index>=(uint32_t{1}<<place.report_path.size()))
        return {};
    DataStream stream;
    for (uint8_t byte:(batch_member ? CompactEarlyReportTag : CompactEarlyTag)) stream<<byte;
    stream<<report.request<<report.range<<report.round<<report.owner;
    stream<<report.proof.scientific_root;
    if (batch_member) stream<<place.report_index<<place.report_path;
    stream<<report.proof.owner_signature;
    stream<<terms.challenge_anchor<<terms.challenger<<terms.nonce<<terms.pledge;
    for (size_t i=1;i<97;++i) stream<<counts[i];
    for (size_t i=97;i<counts.size();i+=8) {
        uint64_t count=0;
        for (size_t j=0;j<8;++j) count|=uint64_t(counts[i+j])<<(8*j);
        WriteCompactSize(stream,count);
    }
    for (size_t slot=0;slot<SlotCount;++slot) {
        const auto& actor=terms.auditors[slot];
        if (actor==report.owner) stream<<uint8_t{0};
        else if (actor==terms.challenger) stream<<uint8_t{1};
        else if (slot!=0 && actor==terms.auditors[0]) stream<<uint8_t{2};
        else stream<<uint8_t{3}<<actor;
        stream<<terms.answers[slot];
    }
    if (report.lease) WriteGoldClaimLease(stream,*report.lease);
    if (stream.size()>limits.payload_bytes) return {};
    const auto* first=reinterpret_cast<const uint8_t*>(stream.data());
    return Bytes{first,first+stream.size()};
}

inline std::optional<CompactEarlyReceipt> DecodeCompactEarlyReceipt(std::span<const uint8_t> wire,WireBudget limits)
{
    if (IsAutonomousReceipt(wire)) return DecodeAutonomousReceipt(wire, limits);
    if (!IsCompactEarlyReceipt(wire) || wire.size()>limits.payload_bytes) return {};
    const bool batch_member=std::ranges::equal(wire.first(CompactEarlyReportTag.size()),CompactEarlyReportTag);
    try {
        DataStream stream{std::as_bytes(wire.subspan(CompactEarlyTag.size()))};
        CompactEarlyReceipt receipt;
        auto& terms=receipt.terms;
        auto& report=terms.report;
        stream>>report.request>>report.range>>report.round;
        report.owner=wire_detail::ReadScript(stream,limits.scripts.script_bytes);
        stream>>report.proof.scientific_root;
        if (batch_member) {
            stream>>report.proof.report_index;
            report.proof.report_path=wire_detail::ReadHashes(stream,MaximumReportPath);
            // The second form is only for a place in a batch: an empty place uses the first form.
            if ((report.proof.report_index==0 && report.proof.report_path.empty()) ||
                report.proof.report_index>=(uint32_t{1}<<report.proof.report_path.size())) return {};
        }
        report.proof.owner_signature=wire_detail::ReadBytes(stream,limits.scripts.signature_bytes);
        stream>>terms.challenge_anchor;
        terms.challenger=wire_detail::ReadScript(stream,limits.scripts.script_bytes);
        stream>>terms.nonce;
        terms.pledge=wire_detail::ReadBytes(stream,limits.scripts.signature_bytes);
        receipt.sampled_counts.push_back(0x4b);
        for (size_t i=0;i<96;++i) {
            uint8_t part;
            stream>>part;
            receipt.sampled_counts.push_back(part);
        }
        CSHA256{}.Write(receipt.sampled_counts.data()+1,48).Finalize(report.proof.count_root.data());
        for (size_t i=0;i<Samples;++i) {
            const auto count=ReadCompactSize(stream,false);
            for (size_t j=0;j<8;++j) receipt.sampled_counts.push_back(uint8_t(count>>(8*j)));
        }
        for (size_t slot=0;slot<SlotCount;++slot) {
            uint8_t script_selector;
            stream>>script_selector;
            switch (script_selector) {
            case 0: terms.auditors[slot]=report.owner;break;
            case 1: terms.auditors[slot]=terms.challenger;break;
            case 2:
                if (slot==0) return {};
                terms.auditors[slot]=terms.auditors[0];
                break;
            case 3: terms.auditors[slot]=wire_detail::ReadScript(stream,limits.scripts.script_bytes);break;
            default: return {};
            }
            terms.answers[slot]=wire_detail::ReadBytes(stream,limits.scripts.signature_bytes);
        }
        if (!stream.empty()) report.lease = ReadGoldClaimLease(stream,limits.scripts);
        if (stream.empty()) return receipt;
    } catch (const std::ios_base::failure&) {}
    return {};
}

}
