#pragma once

#include <key.h>
#include <random.h>
#include <util/strencodings.h>

#include <libsecret/secret.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <filesystem>
#include <optional>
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

inline std::optional<CKey> OpenWorkVault(const std::filesystem::path& path, KeyPurpose purpose = KeyPurpose::Work)
{
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat metadata{};
    std::array<char, 65> reference{};
    const bool valid_file = fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
        metadata.st_uid == geteuid() && (metadata.st_mode & 077) == 0 && metadata.st_size == 64;
    const auto size = valid_file ? read(fd, reference.data(), 64) : -1;
    close(fd);
    if (size != 64 || std::string_view(reference.data(), 64).find_first_not_of("0123456789abcdef") !=
        std::string_view::npos) return {};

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
    const auto staged = path.parent_path() / (".horizon-work-key-" + reference);
    const int fd = open(staged.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const bool written = write(fd, reference.data(), reference.size()) == static_cast<ssize_t>(reference.size()) &&
        fsync(fd) == 0;
    close(fd);
    bool created = false;
    if (written) {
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
