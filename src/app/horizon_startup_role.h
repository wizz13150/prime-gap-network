#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <utility>

namespace pgn::app {
enum class HorizonRole { LightMiner, FullNode };

struct HorizonRoleSelection {
    HorizonRole role;
    QString warning;
};

inline constexpr bool horizonRoleUsesLocalCore(HorizonRole role) {
    return role == HorizonRole::FullNode;
}

inline QString horizonRoleLabel(HorizonRole role) {
    return role == HorizonRole::LightMiner ? QStringLiteral("Light Miner") : QStringLiteral("Full Node");
}

inline QString horizonRoleFile(const QString& dataRoot) {
    return QDir(dataRoot).filePath("startup-role.v1");
}

inline HorizonRoleSelection readHorizonRole(bool enabled, const QString& path,
        HorizonRole defaultWhenEnabled = HorizonRole::LightMiner) {
    if (!enabled) return {HorizonRole::FullNode, {}};
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) return {defaultWhenEnabled, {}};

    QFile file(path);
    if (info.isFile() && !info.isSymLink() && file.open(QIODevice::ReadOnly) && file.size() <= 16) {
        const auto mode = file.read(17);
        if (file.error() == QFile::NoError) {
            if (mode == "light-miner\n") return {HorizonRole::LightMiner, {}};
            if (mode == "full-node\n") return {HorizonRole::FullNode, {}};
        }
    }
    return {defaultWhenEnabled, QStringLiteral("The saved startup mode could not be read. %1 is selected.")
        .arg(horizonRoleLabel(defaultWhenEnabled))};
}

inline bool saveHorizonRole(const QString& path, HorizonRole role) {
    const QFileInfo info(path);
    if (info.isSymLink() || !QDir().mkpath(info.absolutePath())) return false;
    const QByteArray mode = role == HorizonRole::LightMiner ? "light-miner\n" : "full-node\n";
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(mode) == mode.size() && file.commit();
}

class HorizonRoleTransition {
public:
    HorizonRoleTransition(HorizonRole active, QString rolePath)
        : active_(active), next_(active), path_(std::move(rolePath)) {}

    bool stage(HorizonRole role) {
        // A regular Horizon close leaves detached Core alive. Leave the old
        // persisted mode available until its owned Core has closed cleanly.
        if (!(active_ == HorizonRole::FullNode && role == HorizonRole::LightMiner)
                && !saveHorizonRole(path_, role)) return false;
        next_ = role;
        return true;
    }

    bool needsOwnedCoreStop() const {
        return active_ == HorizonRole::FullNode && next_ == HorizonRole::LightMiner;
    }

    bool finishAfterOwnedCoreStop() const {
        return !needsOwnedCoreStop() || saveHorizonRole(path_, next_);
    }

private:
    const HorizonRole active_;
    HorizonRole next_;
    const QString path_;
};
}
