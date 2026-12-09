// The startup mode switch (app/horizon_startup_role.h): Light Miner or Full Node is saved in
// startup-role.v1 and read at the next launch. A switch is staged for one ordered shutdown
// and written only when that shutdown allows exit, so a cancelled close never changes the
// mode. An unreadable file falls back to the default with a warning, never to a guess.
// (Code audit, interface I10: the mode switch had no test.)
#include "app/horizon_startup_role.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
#include <string>

using pgn::app::HorizonRole;

namespace {

int checks = 0;
void need(bool condition, const std::string& why)
{
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

void write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    need(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size(), "write fixture");
}

QByteArray content(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
}

void reading(const QTemporaryDir& dir)
{
    const auto path = pgn::app::horizonRoleFile(dir.path());
    need(path == QDir(dir.path()).filePath("startup-role.v1"), "file name");

    auto chosen = pgn::app::readHorizonRole(false, path);
    need(chosen.role == HorizonRole::FullNode && chosen.warning.isEmpty(), "without the switch, always Full Node");

    chosen = pgn::app::readHorizonRole(true, path);
    need(chosen.role == HorizonRole::LightMiner && chosen.warning.isEmpty(), "first launch: the default, quietly");
    chosen = pgn::app::readHorizonRole(true, path, HorizonRole::FullNode);
    need(chosen.role == HorizonRole::FullNode && chosen.warning.isEmpty(), "first launch: the given default");

    write(path, "full-node\n");
    need(pgn::app::readHorizonRole(true, path).role == HorizonRole::FullNode, "saved Full Node");
    write(path, "light-miner\n");
    need(pgn::app::readHorizonRole(true, path, HorizonRole::FullNode).role == HorizonRole::LightMiner,
         "saved Light Miner");

    for (const QByteArray& bad : {QByteArray("full-node"), QByteArray("full-node\r\n"), QByteArray("Full-Node\n"),
                                  QByteArray("full-node\n\n"), QByteArray(""), QByteArray("light-miner\nxxxxx"),
                                  QByteArray(17, 'x'), QByteArray("\xef\xbb\xbf" "full-node\n")}) {
        write(path, bad);
        const auto read = pgn::app::readHorizonRole(true, path, HorizonRole::FullNode);
        need(read.role == HorizonRole::FullNode, "an unreadable file gives the default");
        need(read.warning == "The saved startup mode could not be read. Full Node is selected.",
             "an unreadable file is announced: " + bad.toStdString());
    }
    QFile::remove(path);
    need(QDir().mkpath(path), "a folder in place of the file");
    const auto folder = pgn::app::readHorizonRole(true, path);
    need(folder.role == HorizonRole::LightMiner && !folder.warning.isEmpty(), "a folder is not a saved mode");
    need(!pgn::app::saveHorizonRole(path, HorizonRole::FullNode), "nothing is saved over a folder");
    QDir(path).removeRecursively();
}

void saving(const QTemporaryDir& dir)
{
    const auto nested = QDir(dir.path()).filePath("new/folder/startup-role.v1");
    need(pgn::app::saveHorizonRole(nested, HorizonRole::FullNode), "save creates its folder");
    need(content(nested) == "full-node\n", "exact Full Node bytes");
    need(pgn::app::saveHorizonRole(nested, HorizonRole::LightMiner), "save replaces");
    need(content(nested) == "light-miner\n", "exact Light Miner bytes");
    need(pgn::app::readHorizonRole(true, nested, HorizonRole::FullNode).role == HorizonRole::LightMiner, "round trip");
    need(pgn::app::horizonRoleUsesLocalCore(HorizonRole::FullNode) &&
         !pgn::app::horizonRoleUsesLocalCore(HorizonRole::LightMiner), "only a Full Node runs its own Core");
    need(pgn::app::horizonRoleLabel(HorizonRole::LightMiner) == "Light Miner" &&
         pgn::app::horizonRoleLabel(HorizonRole::FullNode) == "Full Node", "labels");
}

void transition(const QTemporaryDir& dir)
{
    const auto path = QDir(dir.path()).filePath("switch/startup-role.v1");
    pgn::app::HorizonRoleTransition change(HorizonRole::LightMiner, path);

    need(!change.stage(HorizonRole::LightMiner, 1), "switching to the active mode is not a switch");
    need(!change.pending(1), "nothing staged");
    need(change.stage(HorizonRole::FullNode, 1), "a switch is staged for one shutdown");
    need(change.pending(1) && !change.pending(2), "staged for that shutdown only");
    need(!change.stage(HorizonRole::FullNode, 1), "the same shutdown is not staged twice");
    need(!QFileInfo::exists(path), "staging writes nothing");

    // The user cancelled that close; a later close stages again and the old one cannot commit.
    need(change.stage(HorizonRole::FullNode, 2), "a later shutdown takes over");
    need(!change.pending(1) && change.pending(2), "only the later shutdown is pending");
    need(!change.commit(1), "the cancelled shutdown cannot commit");
    need(!QFileInfo::exists(path), "and wrote nothing");

    need(change.commit(2), "the allowed shutdown commits");
    need(content(path) == "full-node\n", "the new mode is saved");
    need(!change.pending(2) && !change.commit(2), "a commit happens once");

    // A failed write keeps the switch pending, so the shutdown can retry or report it.
    const auto blocked = QDir(dir.path()).filePath("blocked/startup-role.v1");
    need(QDir().mkpath(blocked), "a folder where the file should go");
    pgn::app::HorizonRoleTransition failing(HorizonRole::FullNode, blocked);
    need(failing.stage(HorizonRole::LightMiner, 7), "stage");
    need(!failing.commit(7), "the write fails");
    need(failing.pending(7), "the switch stays pending after a failed write");
}

void issuerFree(const QTemporaryDir& dir)
{
    using pgn::app::HorizonRole;
    const auto path = QDir(dir.path()).filePath("issuer-free/startup-role.v1");
    need(QDir().mkpath(QFileInfo(path).absolutePath()), "folder");
    // A fresh Horizon on the issuer-free chain starts as a Full Node, without a warning.
    auto fresh = pgn::app::readStartupRole(true, true, path);
    need(fresh.role == HorizonRole::FullNode && fresh.warning.isEmpty(), "issuer-free default is Full Node");
    // A Light Miner choice saved earlier is not kept there, and the user is told why.
    need(pgn::app::saveHorizonRole(path, HorizonRole::LightMiner), "save light");
    auto saved = pgn::app::readStartupRole(true, true, path);
    need(saved.role == HorizonRole::FullNode && !saved.warning.isEmpty(), "saved Light Miner runs as Full Node");
    // Chains with an issuer keep their behaviour exactly.
    need(pgn::app::readStartupRole(true, false, path).role == HorizonRole::LightMiner, "issuer chain keeps the saved mode");
    QFile::remove(path);
    need(pgn::app::readStartupRole(true, false, path).role == HorizonRole::LightMiner, "issuer chain default unchanged");
    need(pgn::app::readStartupRole(false, false, path).role == HorizonRole::FullNode, "outside the Gold testnet: Full Node");

    // Plan 81 (I1): with a door named for this chain, a saved Light Miner choice is kept, without a warning;
    // a fresh installation still starts as a Full Node.
    need(pgn::app::readStartupRole(true, true, path, true).role == HorizonRole::FullNode, "door: fresh default is Full Node");
    need(pgn::app::saveHorizonRole(path, HorizonRole::LightMiner), "save light again");
    const auto withDoor = pgn::app::readStartupRole(true, true, path, true);
    need(withDoor.role == HorizonRole::LightMiner && withDoor.warning.isEmpty(), "door: the saved Light Miner is kept");
    const auto withoutDoor = pgn::app::readStartupRole(true, true, path, false);
    need(withoutDoor.role == HorizonRole::FullNode && !withoutDoor.warning.isEmpty(), "no door: still a Full Node, and told why");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir dir;
        need(dir.isValid(), "temporary folder");
        reading(dir);
        saving(dir);
        transition(dir);
        issuerFree(dir);
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "startup role: " << checks << " checks passed\n";
    return 0;
}
