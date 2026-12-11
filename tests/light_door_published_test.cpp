// Plan 81 (I1): Horizon offers the Light Miner alone on an issuer-free chain only when its package names a
// door for that chain, read exactly as the Light Miner's launch reads it.

#include "app/horizon_light_configuration.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
const QString genesis = QStringLiteral("61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c");
const QString pin = QString(64, QLatin1Char('a'));

void write(const QTemporaryDir& dir, const QByteArray& json)
{
    const QDir light(QDir(dir.path()).filePath("EngineRuntime/light"));
    need(QDir().mkpath(light.path()), "folder");
    QFile file(light.filePath("gateway.json"));
    need(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(json) == json.size(), "write gateway.json");
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir dir;
        need(dir.isValid(), "temporary folder");
        need(!pgn::app::lightDoorPublished(dir.path(), genesis), "no gateway.json: no door");

        // The Beta 73 package: the chain, and no door yet.
        write(dir, "{\"schema\":\"PGN_HORIZON_LIGHT_GATEWAY_V1\",\"genesis\":\"" + genesis.toLatin1() + "\"}");
        need(!pgn::app::lightDoorPublished(dir.path(), genesis), "the chain without a door is not a door");

        const QByteArray door = "{\"schema\":\"PGN_HORIZON_LIGHT_GATEWAY_V1\",\"genesis\":\"" + genesis.toLatin1() +
                                "\",\"origin\":\"https://door.example.net:8444\",\"pin\":\"" + pin.toLatin1() + "\"}";
        write(dir, door);
        need(pgn::app::lightDoorPublished(dir.path(), genesis), "a door named for this chain");
        need(!pgn::app::lightDoorPublished(dir.path(), QString(64, QLatin1Char('b'))), "a door of another chain does not count");

        write(dir, "{\"schema\":\"PGN_HORIZON_LIGHT_GATEWAY_V1\",\"genesis\":\"" + genesis.toLatin1() +
                       "\",\"origin\":\"http://door.example.net:8444\",\"pin\":\"" + pin.toLatin1() + "\"}");
        need(!pgn::app::lightDoorPublished(dir.path(), genesis), "a plain http door does not count");

        write(dir, "{\"schema\":\"PGN_HORIZON_LIGHT_GATEWAY_V1\",\"genesis\":\"" + genesis.toLatin1() +
                       "\",\"origin\":\"https://door.example.net:8444\",\"pin\":\"short\"}");
        need(!pgn::app::lightDoorPublished(dir.path(), genesis), "a door without a full pin does not count");
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS light door published: " << checks << " checks\n";
    return 0;
}
