#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <optional>

namespace pgn::app {

inline QString localEngineProgram(const QString& installation, const QString& relativeProgram)
{
    return QDir(installation).filePath("EngineRuntime/" + relativeProgram
#ifdef Q_OS_WIN
                                       + ".exe"
#endif
    );
}

inline QString localEngineHost(const QString& installation)
{
    return localEngineProgram(installation, "network/horizon-engine-host");
}

inline bool namesLocalEngineProgram(const QString& saved, const QString& installed)
{
    const auto name = QFileInfo(QDir::fromNativeSeparators(saved)).fileName();
#ifdef Q_OS_WIN
    return name.compare(QFileInfo(installed).fileName(), Qt::CaseInsensitive) == 0;
#else
    return name == QFileInfo(installed).fileName();
#endif
}

inline QJsonObject readLocalProfileMetadata(const QString& path, qint64 limit)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit)
        return {};
    const auto bytes = file.read(limit + 1);
    return bytes.size() <= limit ? QJsonDocument::fromJson(bytes).object() : QJsonObject{};
}

inline QStringList localProfileArguments(const QJsonArray& values, qsizetype limit)
{
    if (values.size() > limit)
        return {};
    QStringList arguments;
    for (const auto& value : values) {
        const auto text = value.toString();
        if (!value.isString() || text.size() > 4096 || text.contains(QChar::Null))
            return {};
        arguments.append(text);
    }
    return arguments;
}

inline QString localProfileOption(const QStringList& arguments, const QString& flag)
{
    QString result;
    const auto joined = flag + '=';
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const auto& argument = arguments.at(i);
        QString value;
        if (argument == flag) {
            value = arguments.value(i + 1);
            if (value.startsWith("--"))
                return {};
        } else if (argument.startsWith(joined)) {
            value = argument.mid(joined.size());
        } else {
            continue;
        }
        if (value.isEmpty() || !result.isEmpty())
            return {};
        result = value;
    }
    return result;
}

inline bool isLocalProfilePath(const QString& path)
{
    const auto normalized = QDir::fromNativeSeparators(path);
    return QFileInfo(normalized).isAbsolute() && !normalized.startsWith("//")
        && !normalized.startsWith(":/");
}

struct LocalWorkerExport {
    QString stateRoot;
    QString genesis;
};

inline std::optional<LocalWorkerExport> localWorkerExport(
    const QJsonObject& profile, const QString& program)
{
    if (profile.value("local") != true ||
        !namesLocalEngineProgram(profile.value("program").toString(), program))
        return std::nullopt;
    const auto arguments = localProfileArguments(profile.value("network_arguments").toArray(), 128);
    const auto stateRoot = localProfileOption(arguments, "--state-root");
    const auto genesis = localProfileOption(arguments, "--genesis");
    static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    if (arguments.value(0) != "--network" || !isLocalProfilePath(stateRoot)
        || !hash.match(genesis).hasMatch())
        return std::nullopt;
    return LocalWorkerExport{stateRoot, genesis};
}

inline QJsonObject legacyWorkerMetadata(const QString& data)
{
    // Installation and rollback still carry this filename. Only local data is used.
    return readLocalProfileMetadata(QDir(data).filePath("testnet/ui-runtime/worker-stream.json"), 65536);
}

inline std::optional<LocalWorkerExport> legacyLocalWorkerExport(const QString& data)
{
    return localWorkerExport(legacyWorkerMetadata(data), localEngineHost({}));
}

inline QJsonObject localWorkerLaunchProfile(QJsonObject profile, const QString& installation,
                                           const QString& genesis)
{
    const auto program = localEngineHost(installation);
    const auto scope = localWorkerExport(profile, program);
    if (!scope || scope->genesis != genesis || profile.value("gpu_uuid").toString().isEmpty())
        return {};
    auto network = profile.value("network_arguments").toArray();
    const auto arguments = localProfileArguments(network, 128);
    if (!isLocalProfilePath(localProfileOption(arguments, "--bundle")))
        return {};
    for (qsizetype i = 1; i < arguments.size(); ++i) {
        const auto& argument = arguments.at(i);
        if (argument == "--pilot-coordination" || argument == "--wait-for-network-sync"
            || argument == "--require-scientific-source")
            continue;
        const auto flag = argument.section('=', 0, 0);
        const bool joined = flag != argument;
        const auto value = localProfileOption(arguments, flag);
        if (value.isEmpty())
            return {};
        if (flag == "--bundle") {
            const auto installedBundle = QDir(installation).filePath("EngineRuntime");
            network.replace(joined ? i : i + 1, joined ? flag + '=' + installedBundle : installedBundle);
        } else if (flag == "--cookie" || flag == "--legacy-lease" || flag == "--import-work") {
            if (!isLocalProfilePath(value))
                return {};
        } else if (flag != "--state-root" && flag != "--genesis"
                   && flag != "--gpu" && flag != "--architecture" && flag != "--rpc-port"
                   && flag != "--wallet" && flag != "--miner" && flag != "--reward"
                   && flag != "--piece-limit" && flag != "--bootstrap-height" && flag != "--bootstrap-hash") {
            return {};
        }
        if (!joined)
            ++i;
    }
    profile.insert("program", program);
    profile.insert("arguments", QJsonArray{"--observe", "--state-root", scope->stateRoot});
    profile.insert("network_arguments", network);
    return profile;
}

inline QString localCpuInventoryProgram(const QString& installation)
{
    return localEngineProgram(installation, "cpu/_internal/native/horizon-cpu-inventory");
}

inline QString localCpuControllerProgram(const QString& installation)
{
    return localEngineProgram(installation, "cpu/horizon-cpu-controller");
}

inline QStringList localCpuControllerArguments(const QJsonObject& entry, const QString& installation)
{
    if (!namesLocalEngineProgram(entry.value("program").toString(), localCpuControllerProgram(installation)))
        return {};
    auto args = localProfileArguments(entry.value("arguments").toArray(), 32);
    if (!isLocalProfilePath(localProfileOption(args, "--workspace")))
        return {};
    const auto inventory = localCpuInventoryProgram(installation);
    const auto engine = localEngineProgram(installation, "cpu/_internal/native/horizon-cpu-shared68-worker");
    for (qsizetype i = 0; i < args.size(); ++i) {
        const auto argument = args.at(i);
        if (argument == "--scalar")
            continue;
        const auto flag = argument.section('=', 0, 0);
        const bool joined = flag != argument;
        const auto value = localProfileOption(args, flag);
        if (value.isEmpty())
            return {};
        if (flag == "--inventory" || flag == "--engine") {
            const auto& program = flag == "--inventory" ? inventory : engine;
            if (!namesLocalEngineProgram(value, program))
                return {};
            args[joined ? i : i + 1] = joined ? flag + '=' + program : program;
        } else if (flag != "--workspace" && flag != "--piece-positions"
                   && flag != "--large-pages" && flag != "--initial-threads") {
            return {};
        }
        if (!joined)
            ++i;
    }
    return args;
}

}
