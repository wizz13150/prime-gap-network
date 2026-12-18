#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <optional>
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

// On an issuer-free chain a Light Miner signs its own reservation and hands it to full nodes, which it
// finds by itself on the peer-to-peer network (engine: light_peer_client). The saved choice is kept; a
// fresh installation starts as a Full Node there.
inline HorizonRoleSelection readStartupRole(bool goldOnlyTestnet, bool issuerFree, const QString& path) {
    return readHorizonRole(goldOnlyTestnet, path,
        issuerFree || !goldOnlyTestnet ? HorizonRole::FullNode : HorizonRole::LightMiner);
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
        : active_(active), path_(std::move(rolePath)) {}

    bool stage(HorizonRole role, qulonglong closeEpoch) {
        if (role == active_ || pending(closeEpoch)) return false;
        // Both directions persist only after the ordered shutdown allows exit.
        next_ = Pending{role, closeEpoch};
        return true;
    }

    bool pending(qulonglong closeEpoch) const {
        return next_ && next_->closeEpoch == closeEpoch;
    }

    bool commit(qulonglong closeEpoch) {
        if (!pending(closeEpoch) || !saveHorizonRole(path_, next_->role)) return false;
        next_.reset();
        return true;
    }

private:
    struct Pending { HorizonRole role; qulonglong closeEpoch; };
    const HorizonRole active_;
    std::optional<Pending> next_;
    const QString path_;
};
}
