// Offline signing bridge. The parent supplies a local key and a verified PGN challenge on stdin.
#include <addresstype.h>
#include <base58.h>
#include <common/signmessage.h>
#include <consensus/amount.h>
#include <core_io.h>
#include <key.h>
#include <key_io.h>
#include <pgn/social_identity_certificate.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <streams.h>
#include <support/cleanse.h>
#include <univalue.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <string_view>

#ifdef _WIN32
#include "windows_light_key_vault.h"
#elif defined(PGN_LINUX_WORK_VAULT)
#include "linux_light_key_vault.h"
#endif

const TranslateFn G_TRANSLATION_FUN = [](const char* message) { return std::string{message}; };

namespace {
constexpr std::string_view Prefix{"PGN/UNAPPROVED/SCRIPT-WORK/1:"};

template <size_t N>
bool ReadLine(std::array<char, N>& bytes)
{
    return static_cast<bool>(std::cin.getline(bytes.data(), bytes.size()));
}

bool LowerHex(std::string_view bytes)
{
    return bytes.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

int VerifyBoundProof(std::string_view encoded_script, std::string_view challenge, std::string_view signature)
{
    if (encoded_script.size() != 44 || !encoded_script.starts_with("0014") || !LowerHex(encoded_script)) return 2;
    const auto bytes = ParseHex(encoded_script);
    const CScript output{bytes.begin(), bytes.end()};
    CTxDestination destination;
    if (!ExtractDestination(output, destination)) return 2;
    auto decoded = DecodeBase64(signature);
    if (!decoded || decoded->empty() || EncodeBase64(*decoded) != signature) return 2;
    auto result = MessageVerificationResult::ERR_INVALID;
    return MessageVerifyBIP322(destination, *decoded, std::string{challenge}, result) == MessageVerificationResult::OK
        ? 0 : 2;
}

int VerifyWork()
{
    std::array<char, 46> script{};
    std::array<char, 128> message{};
    std::array<char, 642> proof{};
    if (!ReadLine(script) || !ReadLine(message) || !ReadLine(proof)) return 2;
    const std::string_view challenge{message.data()};
    if (!challenge.starts_with(Prefix) || challenge.size() != Prefix.size() + 64 ||
        !LowerHex(challenge.substr(Prefix.size()))) return 2;
    return VerifyBoundProof(script.data(), challenge, proof.data());
}

bool ReadSocialEnvelope(std::string& script, std::string& message)
{
    std::array<char, 46> expected_script{};
    std::array<char, 66> genesis{};
    std::array<char, 49154> encoded{};
    if (!ReadLine(expected_script) || !ReadLine(genesis) || !ReadLine(encoded)) return false;
    script = expected_script.data();
    const std::string_view chain{genesis.data()}, hex{encoded.data()};
    if (chain.size() != 64 || !LowerHex(chain) || script.size() != 44 || !script.starts_with("0014") ||
        !LowerHex(script) || hex.size() < 128 || hex.size() % 2 || !LowerHex(hex)) return false;
    const auto raw = ParseHex(hex);
    message.assign(raw.begin(), raw.end());
    const auto newline = message.find('\n');
    if (newline == std::string::npos) return false;
    const std::string_view domain(message.data(), newline);
    if (domain != "PGN/SOCIAL/EVENT/1" && domain != "PGN/SOCIAL/PEER/1" &&
        domain != "PGN/SOCIAL/RECEIPT/1" && domain != "PGN/SOCIAL/ROSTER-KEY/1") return false;
    UniValue value;
    if (!value.read(message.substr(newline + 1)) || !value.isObject() ||
        !value["genesis"].isStr() || value["genesis"].get_str() != chain ||
        !value["sender_script"].isStr() || value["sender_script"].get_str() != script ||
        !value["signing_address"].isStr()) return false;
    const auto bytes = ParseHex(script);
    CTxDestination target;
    return ExtractDestination(CScript(bytes.begin(), bytes.end()), target) &&
        EncodeDestination(target, pgn::core::PgnTestnetAddressPolicy()) == value["signing_address"].get_str();
}

int VerifySocial()
{
    std::string script, message;
    std::array<char, 514> proof{};
    if (!ReadSocialEnvelope(script, message) || !ReadLine(proof)) return 2;
    return VerifyBoundProof(script, message, proof.data());
}

template <typename T>
bool ReadUnsigned(T& value)
{
    std::array<char, 24> buffer{};
    if (!ReadLine(buffer)) return false;
    const std::string_view input{buffer.data()};
    if (input.empty() || (input.size() > 1 && input.front() == '0') ||
        input.find_first_not_of("0123456789") != std::string_view::npos) return false;
    const auto [end, error] = std::from_chars(input.begin(), input.end(), value);
    return error == std::errc{} && end == input.end();
}

int SignPayment(const CKey& key, bool receipt, bool batch)
{
    unsigned int input_count{1};
    if (batch && (!ReadUnsigned(input_count) || input_count == 0 || input_count > 8)) return 2;
    CMutableTransaction transaction;
    std::vector<CAmount> amounts;
    CAmount total{0};
    for (unsigned int input = 0; input < input_count; ++input) {
        std::array<char, 66> previous_tx{};
        uint32_t index{};
        CAmount previous{};
        if (!ReadLine(previous_tx) || !ReadUnsigned(index) || !ReadUnsigned(previous)) return 2;
        const std::string_view id{previous_tx.data()};
        const auto txid = uint256::FromHex(id);
        if (!txid || txid->IsNull() || id != txid->GetHex() || previous <= 0 ||
            previous > MAX_MONEY - total) return 2;
        const COutPoint outpoint{Txid::FromUint256(*txid), index};
        for (const auto& existing : transaction.vin)
            if (existing.prevout == outpoint) return 2;
        transaction.vin.emplace_back(outpoint);
        amounts.push_back(previous);
        total += previous;
    }
    std::array<char, 70> output_script{};
    CAmount payment{}, fee{};
    if (!ReadLine(output_script) || !ReadUnsigned(payment) || !ReadUnsigned(fee)) return 2;
    const std::string_view destination{output_script.data()};
    if (!LowerHex(destination) ||
        (destination.size() != 44 && destination.size() != 68) ||
        payment <= 0 || payment > total || fee > total - payment)
        return 2;
    const auto script_bytes = ParseHex(destination);
    const CScript script{script_bytes.begin(), script_bytes.end()};
    CTxDestination receiver;
    if (!ExtractDestination(script, receiver) ||
        (!std::holds_alternative<WitnessV0KeyHash>(receiver) && !std::holds_alternative<WitnessV1Taproot>(receiver)))
        return 2;

    const auto own = GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()));
    transaction.vout.emplace_back(payment, script);
    if (const auto change = total - payment - fee; change > 0)
        transaction.vout.emplace_back(change, own);

    FillableSigningProvider keys;
    if (!keys.AddKey(key)) return 2;
    for (unsigned int input = 0; input < input_count; ++input) {
        SignatureData signature;
        const MutableTransactionSignatureCreator creator{transaction, input, amounts[input], SignOptions{SIGHASH_ALL}};
        if (!ProduceSignature(keys, creator, own, signature)) return 2;
        UpdateInput(transaction.vin[input], signature);
        if (transaction.vin[input].scriptWitness.IsNull()) return 2;
    }
    const CTransaction result{std::move(transaction)};
    if (receipt)
        std::cout << "{\"txid\":\"" << result.GetHash().GetHex() << "\",\"raw\":\""
                  << EncodeHexTx(result) << "\"}\n";
    else
        std::cout << EncodeHexTx(result) << '\n';
    return 0;
}

int SignBoundMessage(const CKey& key, std::string_view script, const std::string& challenge)
{
    const auto destination = WitnessV0KeyHash(key.GetPubKey());
    const auto flags = SignOptions{SIGHASH_ALL};
    if (HexStr(GetScriptForDestination(destination)) != script) return 2;

    FillableSigningProvider keys;
    if (!keys.AddKey(key)) return 2;
    CTxDestination address{destination};
    auto result = MessageVerificationResult::ERR_INVALID;
    const auto pair = BIP322Txs::Create(address, challenge, result);
    if (!pair) return 2;
    CMutableTransaction transaction{pair->m_to_sign};
    const auto& output = pair->m_to_spend.vout[0];
    SignatureData signature;
    const MutableTransactionSignatureCreator creator{transaction, 0, output.nValue, flags};
    if (!ProduceSignature(keys, creator, output.scriptPubKey, signature)) return 2;
    UpdateInput(transaction.vin[0], signature);
    DataStream encoded;
    encoded << transaction.vin[0].scriptWitness.stack;
    std::vector<unsigned char> witness(UCharCast(encoded.data()), UCharCast(encoded.data()) + encoded.size());
    if (MessageVerifyBIP322(address, witness, challenge, result) != MessageVerificationResult::OK) return 2;
    std::cout << EncodeBase64(witness) << '\n';
    return 0;
}

int SignWork(const CKey& key)
{
    std::array<char, 46> script{};
    std::array<char, 128> message{};
    if (!ReadLine(script) || !ReadLine(message)) return 2;
    const std::string challenge{message.data()};
    if (!challenge.starts_with(Prefix) || challenge.size() != Prefix.size() + 64 ||
        !LowerHex(std::string_view{challenge}.substr(Prefix.size()))) return 2;
    return SignBoundMessage(key, script.data(), challenge);
}

int SignSocial(const CKey& key)
{
    std::string script, message;
    return ReadSocialEnvelope(script, message) ? SignBoundMessage(key, script, message) : 2;
}

int SignPublicName(const CKey& key, bool allow_operator = true, bool allow_social = true,
                   const std::string& scope = pgn::social::identity::Scope)
{
    namespace consent = pgn::social::identity::committed;
    std::array<char, 66> genesis{};
    std::array<char, 10> side{};
    std::array<char, pgn::social::identity::MaxFrame + 2> source{};
    if (!ReadLine(genesis) || !ReadLine(side) || !ReadLine(source) ||
        !pgn::social::identity::Hex(genesis.data(), 64)) return 2;
    try {
        const auto packet = consent::DecodeConsentCertificate(source.data(), genesis.data(), scope);
        if (packet.action != "bind") return 2;
        const std::string_view role{side.data()};
        if (allow_operator && role == "operator" && packet.operator_proof.empty())
            return SignBoundMessage(key, packet.operator_script, consent::Message(packet.statement, "OPERATOR-CONSENT"));
        if (allow_social && role == "social" && packet.social_proof.empty() && consent::CheckConsentProofs(packet, false).operator_key)
            return SignBoundMessage(key, packet.social_script, consent::Message(packet.statement, "SOCIAL-CONSENT"));
        return 2;
    } catch (const consent::InvalidAssociation&) {
        return 2;
    }
}

#if defined(_WIN32) || defined(PGN_LINUX_WORK_VAULT)
int PrintRecipientScript(const std::string& address, const pgn::core::NativeAddressPolicy& witness_policy)
{
    std::string error;
    const auto canonical = pgn::core::PgnTestnetAddressPolicy();
    const auto target = DecodeDestination(address, canonical, error);
    if (!IsValidDestination(target) ||
        (EncodeDestination(target, canonical) != address && EncodeDestination(target, witness_policy) != address)) return 2;
    std::cout << HexStr(GetScriptForDestination(target)) << '\n';
    return 0;
}
#endif

#if defined(_WIN32) || defined(PGN_LINUX_WORK_VAULT)
// The portable profile authenticates Social activity and name consent.
// Mining and payment keys stay in the wallet's separate storage domain.
int PortableProfile(std::string_view command, const std::filesystem::path& path)
{
    using namespace pgn::light;
    constexpr auto purpose = KeyPurpose::PortableProfile;
    constexpr std::string_view prefix = "PGN-PROFILE-1-";
    if (command == "--profile-create") {
        CKey key;
        key.MakeNewKey(true);
        if (!CreateWorkVault(path, key, purpose)) return 2;
        std::cout << HexStr(GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()))) << '\n';
        return 0;
    }
    if (command == "--profile-import" || command == "--profile-export") {
        std::array<char, 66> genesis{};
        if (!ReadLine(genesis)) return 2;
        const std::string_view chain{genesis.data()};
        if (chain.size() != 64 || !LowerHex(chain)) return 2;
        const auto network = ParseHex(chain);
        if (command == "--profile-import") {
            std::array<char, 128> code{};
            const bool read = ReadLine(code);
            const std::string_view text{code.data()};
            std::vector<unsigned char> decoded;
            CKey key;
            if (read && text.starts_with(prefix)) {
                std::string encoded{text.substr(prefix.size())};
                if (DecodeBase58Check(encoded, decoded, 64) && decoded.size() == 64 &&
                    std::equal(network.begin(), network.end(), decoded.begin())) {
                    key.Set(decoded.data() + network.size(), decoded.data() + decoded.size(), true);
                }
                memory_cleanse(encoded.data(), encoded.size());
            }
            if (!decoded.empty()) memory_cleanse(decoded.data(), decoded.size());
            memory_cleanse(code.data(), code.size());
            if (!key.IsValid() || !CreateWorkVault(path, key, purpose)) return 2;
            std::cout << HexStr(GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()))) << '\n';
            return 0;
        }
        const auto key = OpenWorkVault(path, purpose);
        if (!key) return 2;
        std::array<unsigned char, 64> payload{};
        std::copy(network.begin(), network.end(), payload.begin());
        std::transform(key->begin(), key->end(), payload.begin() + network.size(),
                       [](std::byte value) { return std::to_integer<unsigned char>(value); });
        auto code = EncodeBase58Check(payload);
        memory_cleanse(payload.data(), payload.size());
        std::cout << prefix << code << '\n';
        memory_cleanse(code.data(), code.size());
        return 0;
    }
    if (command != "--profile-script" && command != "--profile-address" &&
        command != "--profile-sign-social" &&
        command != "--profile-sign-name" && command != "--profile-sign-binding") return 2;
    const auto key = OpenWorkVault(path, purpose);
    if (!key) return 2;
    if (command == "--profile-sign-social") return SignSocial(*key);
    if (command == "--profile-sign-name") return SignPublicName(*key, false);
    if (command == "--profile-sign-binding")
        return SignPublicName(*key, false, true, pgn::social::identity::committed::ProfileActivityScope);
    const auto destination = WitnessV0KeyHash(key->GetPubKey());
    if (command == "--profile-address")
        std::cout << EncodeDestination(destination, pgn::core::PgnTestnetAddressPolicy()) << '\n';
    else std::cout << HexStr(GetScriptForDestination(destination)) << '\n';
    return 0;
}
#endif
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
{
    ECC_Context ecc;
    if (argc == 2 && std::wstring_view{argv[1]} == L"--verify-work") return VerifyWork();
    if (argc == 2 && std::wstring_view{argv[1]} == L"--verify-social") return VerifySocial();
    if (argc != 3) return 2;
    const std::wstring_view command{argv[1]};
    const pgn::core::NativeAddressPolicy testnet{"tpgn", pgn::core::NativeWitnessChecksum::Bip173And350,
        pgn::core::NativeWitnessCase::Lower, 90};
    if (command == L"--recipient-script") {
        const std::wstring_view input{argv[2]};
        if (input.empty() || input.size() > 90) return 2;
        std::string address;
        for (const auto character : input) {
            if (character < 33 || character > 126) return 2;
            address.push_back(static_cast<char>(character));
        }
        return PrintRecipientScript(address, testnet);
    }
    const std::filesystem::path path{argv[2]};
    if (command.starts_with(L"--profile-")) {
        if (command.find_first_not_of(L"-abcdefghijklmnopqrstuvwxyz") != std::wstring_view::npos) return 2;
        return PortableProfile(std::string(command.begin(), command.end()), path);
    }
    if (command == L"--create-key") {
        CKey key;
        key.MakeNewKey(true);
        if (!pgn::light::CreateWorkVault(path, key)) return 2;
        std::cout << HexStr(GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()))) << '\n';
        return 0;
    }
    if (command != L"--public-script" && command != L"--public-address" && command != L"--social-address" &&
        command != L"--sign" && command != L"--sign-social" && command != L"--sign-public-name"
        && command != L"--sign-profile-binding" && command != L"--sign-payment" && command != L"--sign-wallet-payment"
        && command != L"--sign-wallet-payment-batch") return 2;
    const auto key = pgn::light::OpenWorkVault(path);
    if (!key) return 2;
    if (command == L"--sign") return SignWork(*key);
    if (command == L"--sign-social") return SignSocial(*key);
    if (command == L"--sign-public-name") return SignPublicName(*key);
    if (command == L"--sign-profile-binding")
        return SignPublicName(*key, true, false, pgn::social::identity::committed::ProfileActivityScope);
    if (command == L"--sign-payment" || command == L"--sign-wallet-payment" ||
        command == L"--sign-wallet-payment-batch")
        return SignPayment(*key, command != L"--sign-payment", command == L"--sign-wallet-payment-batch");
    if (command == L"--public-address" || command == L"--social-address") {
        const auto policy = command == L"--social-address" ? pgn::core::PgnTestnetAddressPolicy() : testnet;
        std::cout << EncodeDestination(WitnessV0KeyHash(key->GetPubKey()), policy) << '\n';
        return 0;
    }
    std::cout << HexStr(GetScriptForDestination(WitnessV0KeyHash(key->GetPubKey()))) << '\n';
    return 0;
}
#elif defined(PGN_LINUX_WORK_VAULT)
int main(int argc, char** argv)
{
    ECC_Context ecc;
    if (argc == 2 && std::string_view{argv[1]} == "--verify-work") return VerifyWork();
    if (argc == 2 && std::string_view{argv[1]} == "--verify-social") return VerifySocial();
#ifdef PGN_LINUX_WORK_VAULT
    // Whether this session has a keyring that asks nothing: 0 yes, 3 no.
    if (argc == 2 && std::string_view{argv[1]} == "--keyring") return pgn::light::KeyringOpen() ? 0 : 3;
#endif
    if (argc != 3) return 2;
    const std::string_view command{argv[1]};
    const pgn::core::NativeAddressPolicy testnet{"tpgn", pgn::core::NativeWitnessChecksum::Bip173And350,
        pgn::core::NativeWitnessCase::Lower, 90};
    if (command == "--recipient-script") {
        const std::string_view address{argv[2]};
        if (address.empty() || address.size() > 90) return 2;
        return PrintRecipientScript(std::string(address), testnet);
    }
    const std::filesystem::path path{argv[2]};
    if (command.starts_with("--profile-")) return PortableProfile(command, path);
    if (command == "--create-key") {
        CKey key;
        key.MakeNewKey(true);
        if (!pgn::light::CreateWorkVault(path, key)) return 2;
        std::cout << HexStr(GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()))) << '\n';
        return 0;
    }
    if (command != "--public-script" && command != "--public-address" && command != "--social-address" &&
        command != "--sign" && command != "--sign-social" && command != "--sign-public-name"
        && command != "--sign-profile-binding" && command != "--sign-payment" && command != "--sign-wallet-payment"
        && command != "--sign-wallet-payment-batch") return 2;
    const auto key = pgn::light::OpenWorkVault(path);
    if (!key) return 2;
    if (command == "--sign") return SignWork(*key);
    if (command == "--sign-social") return SignSocial(*key);
    if (command == "--sign-public-name") return SignPublicName(*key);
    if (command == "--sign-profile-binding")
        return SignPublicName(*key, true, false, pgn::social::identity::committed::ProfileActivityScope);
    if (command == "--sign-payment" || command == "--sign-wallet-payment" ||
        command == "--sign-wallet-payment-batch")
        return SignPayment(*key, command != "--sign-payment", command == "--sign-wallet-payment-batch");
    const auto target = WitnessV0KeyHash(key->GetPubKey());
    if (command == "--public-address") std::cout << EncodeDestination(target, testnet) << '\n';
    else if (command == "--social-address") std::cout << EncodeDestination(target, pgn::core::PgnTestnetAddressPolicy()) << '\n';
    else std::cout << HexStr(GetScriptForDestination(target)) << '\n';
    return 0;
}
#else
int main(int argc, char** argv)
{
    ECC_Context ecc;
    if (argc == 2 && std::string_view{argv[1]} == "--verify-work") return VerifyWork();
    if (argc != 1) return 2;
    // The Unix private qualification harness supplies an ephemeral fixture key.
    std::array<char, 66> secret_hex{};
    const bool read = ReadLine(secret_hex);
    const std::string_view input{secret_hex.data()};
    CKey key;
    if (read && input.size() == 64 && LowerHex(input)) {
        auto bytes = ParseHex(input);
        key.Set(bytes.begin(), bytes.end(), true);
        memory_cleanse(bytes.data(), bytes.size());
    }
    memory_cleanse(secret_hex.data(), secret_hex.size());
    return key.IsValid() ? SignWork(key) : 2;
}
#endif
