#include "app/horizon_local_worker_profile.h"

#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}
}

int main()
{
    using namespace pgn::app;
    QTemporaryDir directory;
    require(directory.isValid(), "Temporary installation required");
    const auto oldInstallation = directory.filePath("Beta144");
    const auto installation = directory.filePath("current");
    const auto data = directory.filePath("data");
    const auto state = directory.filePath("saved-ticket");
    const auto genesis = QString(64, 'a');
    const auto gpu = QStringLiteral("GPU-12345678-4321-4321-4321-123456789012");
    const QJsonArray network{"--network", "--bundle", oldInstallation + "/EngineRuntime",
        "--genesis", genesis, "--state-root", state, "--gpu", gpu, "--architecture", "86",
        "--rpc-port", "18443", "--cookie", data + "/core/.cookie", "--wallet", "mining",
        "--miner", "mining-address", "--reward", "mining-address", "--pilot-coordination",
        "--bootstrap-height", "1", "--bootstrap-hash", QString(64, 'b'), "--wait-for-network-sync"};
    const QJsonObject old{{"local", true}, {"program", localEngineHost(oldInstallation)},
        {"gpu_uuid", gpu}, {"network_arguments", network},
        {"arguments", QJsonArray{"--observe", "--state-root", state}}};

    require(QDir().mkpath(data + "/testnet/ui-runtime"), "Legacy profile directory");
    QFile file(data + "/testnet/ui-runtime/worker-stream.json");
    const auto bytes = QJsonDocument(old).toJson();
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Legacy profile fixture");
    file.close();
    const auto exported = legacyLocalWorkerExport(data);
    require(exported && exported->stateRoot == state && exported->genesis == genesis,
            "Retained archive must keep the original ticket directory and chain");
    const auto profile = localWorkerLaunchProfile(legacyWorkerMetadata(data), installation, genesis);
    auto expected = network;
    expected.replace(2, installation + "/EngineRuntime");
    require(profile.value("program") == localEngineHost(installation)
            && profile.value("network_arguments") == expected && profile.value("arguments") == old.value("arguments"),
            "Migrated local profile must use the installed program and preserve ticket and flags");
    require(file.open(QIODevice::ReadOnly) && file.readAll() == bytes, "Compatibility path must leave rollback data intact");

    auto retired = old;
    retired["local"] = false;
    require(localWorkerLaunchProfile(retired, installation, genesis).isEmpty(), "Nonlocal profile cannot launch");
    retired["local"] = true;
    retired["program"] = directory.filePath("ssh.exe");
    require(!localWorkerExport(retired, localEngineHost(installation)), "Unrelated executable cannot provide archive scope");
    require(localWorkerLaunchProfile(old, installation, QString(64, 'b')).isEmpty(), "Wrong chain cannot resume");
    retired = old;
    retired["arguments"] = QJsonArray{"--observe", "--state-root", directory.filePath("other")};
    require(localWorkerLaunchProfile(retired, installation, genesis).value("arguments") == old.value("arguments"),
            "Saved observer arguments cannot read a different ticket directory");
    retired = old;
    auto ambiguous = network;
    ambiguous.append("--state-root");
    ambiguous.append(directory.filePath("other"));
    retired["network_arguments"] = ambiguous;
    require(!localWorkerExport(retired, localEngineHost(installation)), "Ambiguous scope cannot be used");
    auto otherProgram = network;
    otherProgram.append("--proof-builder");
    otherProgram.append(directory.filePath("custom.exe"));
    retired["network_arguments"] = otherProgram;
    require(localWorkerLaunchProfile(retired, installation, genesis).isEmpty(),
            "Saved worker cannot supply another executable");
    retired = old;
    const auto installedBundle = installation + "/EngineRuntime";
    retired["network_arguments"] = QJsonArray{"--network", "--bundle=" + oldInstallation + "/EngineRuntime",
        "--genesis=" + genesis, "--state-root=" + state};
    const auto joinedWorker = localWorkerLaunchProfile(retired, installation, genesis);
    require(joinedWorker.value("network_arguments").toArray().at(1) == "--bundle=" + installedBundle
            && joinedWorker.value("arguments") == old.value("arguments"),
            "Saved GPU arguments with equals signs keep their local workspace and chain");

    const QJsonObject cpu{{"program", localCpuControllerProgram(oldInstallation)},
        {"arguments", QJsonArray{"--workspace", state, "--piece-positions", "100000000",
            "--inventory", localCpuInventoryProgram(oldInstallation)}}};
    require(localCpuControllerArguments(cpu, installation) == QStringList{"--workspace", state,
            "--piece-positions", "100000000", "--inventory", localCpuInventoryProgram(installation)},
            "Local CPU settings keep their workspace and use the bundled probe");
    auto inlineCpu = cpu;
    inlineCpu["arguments"] = QJsonArray{"--workspace=" + state, "--large-pages=required",
            "--inventory=" + localCpuInventoryProgram(oldInstallation)};
    require(localCpuControllerArguments(inlineCpu, installation) == QStringList{"--workspace=" + state,
            "--large-pages=required", "--inventory=" + localCpuInventoryProgram(installation)},
            "Legacy CPU options with equals signs retain their spelling and workspace");
    auto retiredCpu = cpu;
    retiredCpu["arguments"] = QJsonArray{"--workspace", state, "--inventory", directory.filePath("ssh.exe")};
    require(localCpuControllerArguments(retiredCpu, installation).isEmpty(), "CPU profile cannot choose another probe");
}
