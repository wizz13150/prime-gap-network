#pragma once
#include <addresstype.h>
#include <key.h>
#include <key_io.h>
#include <script/descriptor.h>
#include <util/strencodings.h>
#include <QJsonObject>
#include <stdexcept>

namespace pgn {
// The current PGN Core uses its native prv codec. Do not advertise a Bitcoin
// WIF or invent another secret format that the destination wallet cannot read.
inline pgn::core::NativeAddressPolicy VanityAddressPolicy(const QString& network)
{
    if(network=="main")return pgn::core::BasePgnAddressPolicy();
    if(network=="test")return pgn::core::PgnTestnetAddressPolicy();
    throw std::invalid_argument("Explicit PGN main or test network required");
}
inline QJsonObject VanityPrivateKeyPacket(const CKey& key,const QString& network="main",bool legacy_testnet_witness=false)
{
    if (!key.IsValid() || !key.IsCompressed())
        throw std::invalid_argument("A valid compressed PGN private key is required");
    auto address_policy=VanityAddressPolicy(network);
    if(legacy_testnet_witness){
        if(network!="test")throw std::invalid_argument("Legacy witness session must be testnet");
        address_policy.keyhash_alias.reset();
    }
    const auto secret = EncodeSecret(key);
    const auto descriptor = "wpkh(" + secret + ")";
    const auto checksum = GetDescriptorChecksum(descriptor);
    if (checksum.size() != 8)
        throw std::runtime_error("Core could not checksum the private descriptor");
    return {{"schema", "PGN_PRIVATE_KEY_V1"},
            {"network",network},{"private_key", QString::fromStdString(secret)},
            {"private_key_format", "PGN prv"},
            {"address", QString::fromStdString(EncodeDestination(
                WitnessV0KeyHash(key.GetPubKey()), address_policy))},
            {"public_key", QString::fromStdString(HexStr(key.GetPubKey()))},
            {"descriptor", QString::fromStdString(descriptor + "#" + checksum)}};
}
inline QJsonObject InspectVanityPrivateKey(const QString& secret,const QString& network="main")
{
    if (secret.size() != 67 || !secret.startsWith("prv"))
        throw std::invalid_argument("Use a native PGN private key");
    const auto key = DecodeSecret(secret.toStdString());
    if (!key.IsValid() || QString::fromStdString(EncodeSecret(key)) != secret)
        throw std::invalid_argument("PGN private key is invalid or noncanonical");
    return VanityPrivateKeyPacket(key,network);
}
}
