#pragma once

#include "engine/runtime_host/mining_card_identity.h"
#include "engine/local_runtime_client.h"

#include <QJsonObject>
#include <optional>

namespace pgn::app {

inline std::optional<int> miningHardwareArchitecture(const QJsonObject& adapter)
{
    const auto identity = adapter.value("id").toString().toStdString();
    const int architecture = adapter.value("implementation_architecture").toInt(-1);
    if (!isMiningCardSelection(identity, architecture)) return std::nullopt;
    if (architecture == 0 && (adapter.value("backend") != "opencl" || !adapter.value("engine_qualified").toBool()))
        return std::nullopt;
    if (architecture == 75 && (adapter.value("compute_capability") != "7.5" || !adapter.value("engine_qualified").toBool()))
        return std::nullopt;
    return architecture;
}

inline std::optional<FrontierResourceTelemetrySnapshot> miningHardwareSnapshot(QJsonObject packet)
{
    if (!packet.value("devices").isArray()) return std::nullopt;
    const auto inventory = packet.value("devices").toArray();
    if (inventory.size() > 32) return std::nullopt;
    QSet<QString> identities;
    QJsonArray cudaInventory;
    for (const auto& row : inventory) {
        const auto id = row.toObject().value("id").toString();
        if (!isMiningCardIdentity(id.toStdString()) || identities.contains(id)) return std::nullopt;
        identities.insert(id);
        if (isCudaMiningCardIdentity(id.toStdString())) cudaInventory.append(row);
    }
    packet.insert("devices", cudaInventory);
    auto snapshot = engine::localHardwareSnapshot(packet);
    if (!snapshot || cudaInventory.size() == inventory.size()) return snapshot;

    auto cudaDevices = std::move(snapshot->devices);
    auto cuda = cudaDevices.cbegin();
    for (const auto& row : inventory) {
        const auto adapter = row.toObject();
        const auto id = adapter.value("id").toString();
        if (isCudaMiningCardIdentity(id.toStdString())) {
            snapshot->devices.append(*cuda++);
            continue;
        }
        FrontierResourceDevice card;
        card.kind = "GPU";
        card.deviceId = id;
        card.name = adapter.value("name").toString().left(128);
        const auto memory = adapter.value("memory_total_bytes").toInteger();
        if (memory > 0) card.memoryTotalBytes = QString::number(memory);
        snapshot->devices.append(card);
    }
    return snapshot;
}

} // namespace pgn::app
