#pragma once

#include <key.h>
#include <support/cleanse.h>

#include <windows.h>
#include <dpapi.h>

#include <filesystem>
#include <optional>

namespace pgn::light {

inline DATA_BLOB VaultEntropy()
{
    static BYTE name[] = "PGN/Horizon/LightWorkKey/1";
    return {sizeof(name) - 1, name};
}

inline std::optional<CKey> OpenWorkVault(const std::filesystem::path& path)
{
    const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER length{};
    std::array<BYTE, 4096> encrypted{};
    DWORD read{};
    const bool valid = GetFileSizeEx(file, &length) && length.QuadPart > 0 &&
        length.QuadPart <= encrypted.size() &&
        ReadFile(file, encrypted.data(), static_cast<DWORD>(length.QuadPart), &read, nullptr) &&
        read == length.QuadPart;
    CloseHandle(file);
    if (!valid) return {};

    DATA_BLOB input{read, encrypted.data()}, decoded{};
    auto entropy = VaultEntropy();
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &decoded))
        return {};
    CKey key;
    if (decoded.cbData == 32) key.Set(decoded.pbData, decoded.pbData + decoded.cbData, true);
    memory_cleanse(decoded.pbData, decoded.cbData);
    LocalFree(decoded.pbData);
    if (!key.IsValid()) return {};
    return key;
}

inline bool CreateWorkVault(const std::filesystem::path& path, const CKey& key)
{
    auto pending = path;
    pending += L".pending-" + std::to_wstring(GetCurrentProcessId());
    DATA_BLOB input{key.size(), const_cast<BYTE*>(reinterpret_cast<const BYTE*>(key.data()))}, encoded{};
    auto entropy = VaultEntropy();
    if (!CryptProtectData(&input, L"PGN Horizon Light work key", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &encoded))
        return false;

    const auto file = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written{};
    const bool stored = file != INVALID_HANDLE_VALUE &&
        WriteFile(file, encoded.pbData, encoded.cbData, &written, nullptr) &&
        written == encoded.cbData && FlushFileBuffers(file);
    LocalFree(encoded.pbData);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    if (stored && MoveFileExW(pending.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(pending.c_str());
    return false;
}

} // namespace pgn::light
