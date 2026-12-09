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

// Plan 81: on an issuer-free chain a node reserves tickets only for its own miner. A Light Miner without
// its own full node signs its reservation and hands it to a door: a full node named in the package
// (EngineRuntime/light/gateway.json) that keeps and relays it. With no door named for this chain, such a
// chain runs as a Full Node and a saved Light Miner choice (from an older chain) is not kept. With a door,
// the saved choice is kept; a fresh installation still starts as a Full Node.
inline constexpr const char* issuerFreeLightUnavailable =
    "A Light Miner alone cannot receive tickets on this testnet yet: Horizon runs as a Full Node.";

inline HorizonRoleSelection readStartupRole(bool goldOnlyTestnet, bool issuerFree, const QString& path,
                                            bool lightDoors = false) {
    const auto selection = readHorizonRole(goldOnlyTestnet, path,
        issuerFree || !goldOnlyTestnet ? HorizonRole::FullNode : HorizonRole::LightMiner);
    if (!issuerFree || lightDoors || selection.role == HorizonRole::FullNode) return selection;
    return {HorizonRole::FullNode, QString::fromLatin1(issuerFreeLightUnavailable)};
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
