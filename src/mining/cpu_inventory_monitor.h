#pragma once
#include "engine/reading_process.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <functional>
#include <memory>

namespace pgn::mining {
struct CpuInventoryEndpoint { QString program; QStringList arguments; QString expectedHost; };
// Hardware discovery is a one-shot, bounded native query. It cannot open work.
inline void probeCpuInventory(const CpuInventoryEndpoint& endpoint, QObject* owner,
                             std::function<void(QJsonObject)> accept,
                             std::function<void(QString)> reject) {
    // Read away from the window's thread: this program is started again every five minutes while Horizon is open.
    engine::readProgram(owner, endpoint.program, endpoint.arguments, 30000, 32768,
        [endpoint, accept = std::move(accept), reject = std::move(reject)](const engine::ReadingAnswer& read) {
            using End = engine::ReadingAnswer::End;
            if (read.end == End::NotStarted) { reject("CPU discovery could not start"); return; }
            if (read.end == End::TimedOut) { reject("CPU discovery timed out"); return; }
            if (read.end == End::TooLong) { reject("CPU discovery response exceeds 32 KiB"); return; }
            QJsonParseError error; const auto document = QJsonDocument::fromJson(read.output, &error);
            if (read.code != 0 || !read.normalExit || error.error != QJsonParseError::NoError || !document.isObject()) {
                reject("CPU discovery returned an invalid response"); return;
            }
            const auto value = document.object(); const auto host = value.value("host").toString();
            const auto topology = value.value("topology").toArray();
            QSet<int> cpus; bool valid = !topology.isEmpty() && topology.size() <= 256;
            for (const auto& core : topology) for (const auto& cpu : core.toObject().value("cpus").toArray()) {
                const int id = cpu.toInt(-1);
                if (!cpu.isDouble() || cpu.toDouble() != id || id < 0 || id > 4095 || cpus.contains(id)) valid = false;
                cpus.insert(id);
            }
            const auto maximum = value.value("maximum_workers").toInt();
            if (value.value("schema") != "PGN_CPU_INVENTORY_ONLY_V1" || value.value("compute_started").toBool(true) || value.value("work_supported").toBool(true) ||
                value.value("prime_arithmetic").toBool(true) || host.isEmpty() || host.size() > 64 ||
                (!endpoint.expectedHost.isEmpty() && host.compare(endpoint.expectedHost, Qt::CaseInsensitive) != 0) ||
                !valid || cpus.isEmpty() || cpus.size() > 256 || maximum < 1 || maximum > cpus.size()) {
                reject("CPU discovery identity or capabilities were refused"); return;
            }
            accept(value);
        });
}
}
