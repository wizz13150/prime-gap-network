// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/social_identity_certificate.h>
#include <optional>

namespace pgn::social::display {
inline constexpr size_t MAX_NAME_OPENING_BYTES = 384;

inline std::string DisplayNameNonce(const UniValue& statement, const UniValue& opening)
{
    auto scope = identity::Obj();
    for (const auto& field : statement.getKeys()) {
        if (field != "nonce") scope.pushKV(field, statement[field]);
    }
    auto transcript = identity::Obj();
    transcript.pushKV("opening", opening);
    transcript.pushKV("scope", scope);
    return identity::Hash(identity::Domain + "/DISPLAY-NAME/1\n" + identity::Canonical(transcript));
}

inline bool BoundedDisplayName(const std::string& value)
{
    UniValue utf8;
    if (!utf8.read(UniValue{value}.write()) || !utf8.isStr() || utf8.get_str() != value) return false;
    size_t units = 0;
    bool visible = false;
    for (size_t i = 0; i < value.size();) {
        const auto first = static_cast<unsigned char>(value[i++]);
        uint32_t codepoint = first;
        if (first >= 128) {
            const int more = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
            if (i + more > value.size()) return false;
            codepoint &= (1U << (6-more)) - 1;
            for (int n = 0; n < more; ++n) codepoint = (codepoint << 6) | (value[i++] & 63);
        }
        units += codepoint > 0xffff ? 2 : 1;
        if (units > 48 || codepoint < 32 || (codepoint >= 0x7f && codepoint <= 0x9f) ||
            codepoint == 0xad || codepoint == 0x61c || codepoint == 0xfeff ||
            (codepoint >= 0x200b && codepoint <= 0x200f) || (codepoint >= 0x2028 && codepoint <= 0x202e) ||
            (codepoint >= 0x2060 && codepoint <= 0x206f)) return false;
        if (codepoint < 127) {
            const bool alphanumeric = (codepoint >= 'a' && codepoint <= 'z') ||
                (codepoint >= 'A' && codepoint <= 'Z') || (codepoint >= '0' && codepoint <= '9');
            if (!alphanumeric && codepoint != ' ' && codepoint != '.' && codepoint != '_' &&
                codepoint != '\'' && codepoint != '-') return false;
            visible |= alphanumeric;
        } else {
            visible = true;
        }
    }
    return visible;
}

// Admission authenticates both signatures on the unmodified V2 certificate first.
inline std::optional<std::string> VerifiedDisplayName(const identity::committed::ConsentCertificate& certificate,
                                                     const UniValue& opening)
{
    if (certificate.action != "bind" || !opening.isObject() || opening.getKeys().size() != 2 ||
        !opening["name_b64"].isStr() || !opening["salt"].isStr()) return {};
    const auto& encoded = opening["name_b64"].get_str();
    if (encoded.empty() || encoded.size() > 256 || !identity::Hex(opening["salt"].get_str(), 64)) return {};
    const auto decoded = DecodeBase64(encoded);
    if (!decoded || decoded->empty() || decoded->size() > 192 || EncodeBase64(*decoded) != encoded) return {};
    const std::string name(decoded->begin(), decoded->end());
    if (!BoundedDisplayName(name) ||
        DisplayNameNonce(certificate.statement, opening) != certificate.statement["nonce"].get_str()) return {};
    return name;
}
} // namespace pgn::social::display
