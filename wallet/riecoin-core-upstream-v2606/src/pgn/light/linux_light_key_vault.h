#pragma once

#include <key.h>
#include <random.h>
#include <support/cleanse.h>
#include <util/strencodings.h>

#include <libsecret/secret.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pgn::light {
inline const SecretSchema WorkKeySchema{"org.pgn.horizon.WorkKey.v1", SECRET_SCHEMA_NONE,
    {{"reference", SECRET_SCHEMA_ATTRIBUTE_STRING}}};
inline const SecretSchema PortableProfileSchema{"org.pgn.horizon.PortableProfile.v1", SECRET_SCHEMA_NONE,
    {{"reference", SECRET_SCHEMA_ATTRIBUTE_STRING}}};

enum class KeyPurpose { Work, PortableProfile };

inline const SecretSchema& KeySchema(KeyPurpose purpose)
{
    return purpose == KeyPurpose::PortableProfile ? PortableProfileSchema : WorkKeySchema;
}

// The file of a key names an entry of the keyring of this session: 64 characters. A computer without a desktop has no
// keyring, or one that nobody can unlock; Horizon opened there without a window asks for the key itself to be kept in
// that file, which only this account can read, as the wallet of the node is. The file says which of the two it is.
inline constexpr std::string_view KeyInFile{"PGN-KEY-1:"};
inline constexpr std::string_view KeyDigits{"0123456789abcdef"};

// A keyring that keeps a key without asking anything.
inline bool KeyringOpen()
{
    auto* service = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, nullptr);
    if (!service) return false;
    auto* collection = secret_collection_for_alias_sync(service, SECRET_COLLECTION_DEFAULT, SECRET_COLLECTION_NONE, nullptr, nullptr);
    const bool open = collection && !secret_collection_get_locked(collection);
    if (collection) g_object_unref(collection);
    g_object_unref(service);
    return open;
}

inline bool KeepKeyInFile()
{
    const char* asked = std::getenv("PGN_HORIZON_KEY_WITHOUT_KEYRING");
    return asked && std::string_view{asked} == "1" && !KeyringOpen();
}

inline std::optional<CKey> OpenWorkVault(const std::filesystem::path& path, KeyPurpose purpose = KeyPurpose::Work)
{
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat metadata{};
    std::array<char, KeyInFile.size() + 65> kept{};
    const bool valid_file = fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
        metadata.st_uid == geteuid() && (metadata.st_mode & 077) == 0 &&
        (metadata.st_size == 64 || metadata.st_size == off_t(KeyInFile.size() + 64));
    const auto size = valid_file ? read(fd, kept.data(), kept.size() - 1) : -1;
    close(fd);
    std::string_view reference{kept.data(), size > 0 ? size_t(size) : 0};
    const bool whole = reference.size() == KeyInFile.size() + 64 && reference.starts_with(KeyInFile);
    if (whole) reference.remove_prefix(KeyInFile.size());
    if (reference.size() != 64 || reference.find_first_not_of(KeyDigits) != std::string_view::npos) {
        memory_cleanse(kept.data(), kept.size());
        return {};
    }
    if (whole) {
        auto bytes = ParseHex(reference);
        CKey key;
        key.Set(bytes.begin(), bytes.end(), true);
        memory_cleanse(bytes.data(), bytes.size());
        memory_cleanse(kept.data(), kept.size());
        return key.IsValid() ? std::optional<CKey>{key} : std::nullopt;
    }

    auto* value = secret_password_lookup_binary_sync(&KeySchema(purpose), nullptr, nullptr,
        "reference", reference.data(), nullptr);
    if (!value) return {};
    gsize length{};
    const auto* raw = reinterpret_cast<const unsigned char*>(secret_value_get(value, &length));
    CKey key;
    if (raw && length == 32) key.Set(raw, raw + length, true);
    secret_value_unref(value);
    return key.IsValid() ? std::optional<CKey>{key} : std::nullopt;
}

inline bool CreateWorkVault(const std::filesystem::path& path, const CKey& key,
                     KeyPurpose purpose = KeyPurpose::Work)
{
    if (!key.IsValid() || key.size() != 32) return false;
    std::array<unsigned char, 32> nonce{};
    GetStrongRandBytes(nonce);
    const auto reference = HexStr(nonce);
    const bool in_file = KeepKeyInFile();
    std::string text = reference;
    if (in_file) {
        std::array<unsigned char, 32> secret{};
        std::memcpy(secret.data(), key.begin(), secret.size());
        auto digits = HexStr(secret);
        text = std::string{KeyInFile} + digits;
        memory_cleanse(digits.data(), digits.size());
        memory_cleanse(secret.data(), secret.size());
    }
    const auto staged = path.parent_path() / (".horizon-work-key-" + reference);
    const int fd = open(staged.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const bool written = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) &&
        fsync(fd) == 0;
    close(fd);
    memory_cleanse(text.data(), text.size());
    bool created = false;
    if (written && in_file) {
        created = link(staged.c_str(), path.c_str()) == 0;
    } else if (written) {
        auto* value = secret_value_new(reinterpret_cast<const char*>(key.begin()), key.size(),
            "application/octet-stream");
        const bool stored = secret_password_store_binary_sync(&KeySchema(purpose), SECRET_COLLECTION_DEFAULT,
            purpose == KeyPurpose::PortableProfile ? "PGN Horizon portable profile"
                                                  : "PGN Horizon testnet wallet", value, nullptr, nullptr, "reference", reference.c_str(), nullptr);
        secret_value_unref(value);
        if (stored) {
            created = link(staged.c_str(), path.c_str()) == 0;
            if (!created) secret_password_clear_sync(&KeySchema(purpose), nullptr, nullptr,
                "reference", reference.c_str(), nullptr);
        }
    }
    unlink(staged.c_str());
    return created;
}
}
