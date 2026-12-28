#pragma once

#include <QString>
#ifdef Q_OS_WIN
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QVariant>
#include <qt_windows.h>
#include <algorithm>
#include <array>
#include <optional>
#endif

// `pgn-headless service`: start with the session.
namespace pgn::cli {

#ifdef Q_OS_WIN
struct WindowsRunLocation {
    explicit WindowsRunLocation(const wchar_t* subkey) : subkey(subkey) {}
    WindowsRunLocation(QSettings& ini) : ini(&ini) {}
    const wchar_t* subkey{};
    QSettings* ini{};
};

inline WindowsRunLocation windowsRunSettings()
{
    return WindowsRunLocation(L"Software\\Microsoft\\Windows\\CurrentVersion\\Run");
}

inline WindowsRunLocation windowsStartupApprovedSettings()
{
    return WindowsRunLocation(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run");
}

inline constexpr int WindowsRunLimit = 260;
enum class WindowsRunOperation { Install, Refresh, Remove };
enum class WindowsRunResult { Written, Missing, Unchanged, Foreign, InvalidCommand, TooLong, RegistryError };

namespace windows_run_detail {
inline constexpr wchar_t Name[] = L"PGN Horizon";
inline constexpr int ApprovalBytes = 12;

inline QString arguments() { return QStringLiteral("\" --start-hidden"); }
}

inline QString windowsRunName() { return QString::fromWCharArray(windows_run_detail::Name); }

inline QString windowsRunCommand(const QString& horizonProgram)
{
    const auto path = QDir::fromNativeSeparators(horizonProgram);
    const QFileInfo program(path);
    if (!program.isAbsolute() || (path.startsWith(u'/') && !path.startsWith(QStringLiteral("//")))
        || program.fileName().compare(QStringLiteral("PGN-Horizon.exe"), Qt::CaseInsensitive) != 0
        || std::any_of(path.cbegin(), path.cend(), [](QChar one) { return one == u'"' || one.unicode() < 32; }))
        return {};
    return u'"' + QDir::toNativeSeparators(QDir::cleanPath(path)) + windows_run_detail::arguments();
}

namespace windows_run_detail {
inline QString program(const QVariant& value)
{
    if (value.metaType().id() != QMetaType::QString) return {};
    const auto command = value.toString();
    // The Beta 153, one package for all, also wrote --no-window.
    for (const auto& tail : {QStringLiteral("\" --no-window --start-hidden"), arguments()}) {
        if (!command.startsWith(u'"') || !command.endsWith(tail)) continue;
        const auto path = command.mid(1, command.size() - tail.size() - 1);
        return windowsRunCommand(path) == u'"' + path + arguments() ? QDir::fromNativeSeparators(path) : QString{};
    }
    return {};
}

// An invalid value means absent. An empty optional means the read failed.
inline std::optional<QVariant> read(WindowsRunLocation location, bool binary)
{
    if (location.ini) {
        location.ini->sync();
        const auto value = location.ini->value(windowsRunName());
        if (location.ini->status() != QSettings::NoError) return std::nullopt;
        return value;
    }

    std::array<wchar_t, WindowsRunLimit + 1> data{};
    DWORD size = binary ? ApprovalBytes : sizeof(data);
    // QSettings' native reader treats raw registry bytes as UTF-16.
    const auto result = RegGetValueW(HKEY_CURRENT_USER, location.subkey, Name,
                                     (binary ? RRF_RT_REG_BINARY : RRF_RT_REG_SZ) | RRF_NOEXPAND,
                                     nullptr, data.data(), &size);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return QVariant{};
    if (result == ERROR_UNSUPPORTED_TYPE || result == ERROR_MORE_DATA) return QVariant{QString{}};
    if (result != ERROR_SUCCESS) return std::nullopt;
    if (binary) return QVariant{QByteArray(reinterpret_cast<const char*>(data.data()), size)};
    if (size < sizeof(wchar_t) || size % sizeof(wchar_t) != 0) return QVariant{QString{}};
    return QVariant{QString::fromWCharArray(data.data(), size / sizeof(wchar_t) - 1)};
}

inline bool write(WindowsRunLocation location, WindowsRunOperation operation, const QString& command)
{
    if (location.ini) {
        if (operation == WindowsRunOperation::Remove) location.ini->remove(windowsRunName());
        else location.ini->setValue(windowsRunName(), command);
        location.ini->sync();
        return location.ini->status() == QSettings::NoError;
    }

    HKEY key{};
    const auto opened = operation == WindowsRunOperation::Install
        ? RegCreateKeyExW(HKEY_CURRENT_USER, location.subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        : RegOpenKeyExW(HKEY_CURRENT_USER, location.subkey, 0, KEY_SET_VALUE, &key);
    if (opened != ERROR_SUCCESS) return false;
    const auto result = operation == WindowsRunOperation::Remove
        ? RegDeleteValueW(key, Name)
        : RegSetValueExW(key, Name, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.utf16()),
                         DWORD((command.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}
}

inline WindowsRunResult updateWindowsRun(WindowsRunLocation run, WindowsRunOperation operation, const QString& horizonProgram)
{
    using enum WindowsRunResult;
    const auto current = windows_run_detail::read(run, false);
    if (!current) return RegistryError;
    if (current->isValid() && windows_run_detail::program(*current).isEmpty()) return Foreign;
    if (!current->isValid() && operation != WindowsRunOperation::Install) return Missing;

    QString command;
    if (operation != WindowsRunOperation::Remove) {
        command = windowsRunCommand(horizonProgram);
        if (command.isEmpty()) return InvalidCommand;
        if (command.size() > WindowsRunLimit) return TooLong;
        if (current->toString() == command) return Unchanged;
    }
    return windows_run_detail::write(run, operation, command) ? Written : RegistryError;
}

inline bool windowsRunDisabled(WindowsRunLocation approved = windowsStartupApprovedSettings())
{
    const auto value = windows_run_detail::read(approved, true);
    if (!value) return true;
    if (!value->isValid()) return false;
    if (value->metaType().id() != QMetaType::QByteArray) return true;
    const auto bytes = value->toByteArray();
    // Explorer stores a state DWORD followed by a FILETIME.
    return bytes.size() != windows_run_detail::ApprovalBytes || (bytes[0] != 2 && bytes[0] != 6)
        || bytes[1] != 0 || bytes[2] != 0 || bytes[3] != 0;
}

inline bool windowsRunEnabled(WindowsRunLocation run, WindowsRunLocation approved)
{
    const auto current = windows_run_detail::read(run, false);
    if (!current || current->toString().size() > WindowsRunLimit) return false;
    const QFileInfo target(windows_run_detail::program(*current));
    return target.isFile() && target.isExecutable() && !windowsRunDisabled(approved);
}
#endif

inline QString serviceName() { return QStringLiteral("pgn-horizon.service"); }

// A path in a unit file: quoted, and % is systemd's own sign.
inline QString unitPath(QString path)
{
    return u'"' + path.replace('\\', QStringLiteral("\\\\")).replace('"', QStringLiteral("\\\"")).replace('%', QStringLiteral("%%")) + u'"';
}

// Horizon replaces its own process when it updates or changes mode: systemd follows the group, not the first process.
// Stopping asks for a proper close, so the ticket and the node are kept; only a Horizon that never closes is ended.
inline QString serviceUnit(const QString& program)
{
    const auto pgn = unitPath(program);
    return QStringLiteral("[Unit]\n"
                          "Description=PGN Horizon, without a window\n\n"
                          "[Service]\n"
                          "Type=oneshot\n"
                          "RemainAfterExit=yes\n"
                          "ExecStart=%1 open\n"
                          "ExecStop=%1 quit\n"
                          "TimeoutStartSec=300\n"
                          "TimeoutStopSec=240\n\n"
                          "[Install]\n"
                          "WantedBy=default.target\n").arg(pgn);
}

}
