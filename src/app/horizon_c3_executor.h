#pragma once

#include "update/code_file_digest.h"
#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <optional>

namespace pgn::app {

struct HorizonC3Command {
    QString program;
    QStringList arguments;
};

// A local pairing grants access to one explicitly enrolled compute host.
// The default installation always discovers and runs its own devices.
struct HorizonC3Executor {
    QString ssh;
    QString destination;
    QString knownHosts;
    QString hostKeyAlias;
    QString identity;
    QString computer;
    QString bundle;
    QString engineHash;
    QString gpu;
    QString workspace;
    QString workerHash;

    HorizonC3Command hardware() const
    {
        return command(QStringLiteral(
            "$engine='%1/network/horizon-engine-host.exe';"
            "if((Get-FileHash -LiteralPath $engine).Hash.ToLowerInvariant() -ne '%2')"
            "{throw 'C3 engine identity mismatch'};"
            "& $engine --hardware;exit $LASTEXITCODE").arg(bundle, engineHash));
    }

    std::optional<HorizonC3Command> mining(const QString& genesis) const
    {
        return worker(genesis, {});
    }

    std::optional<HorizonC3Command> wallet(const QString& genesis) const
    {
        return worker(genesis, QStringLiteral("--wallet "));
    }

    std::optional<HorizonC3Command> report(const QString& nativeTicket) const
    {
        static const QRegularExpression ticketPattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (workspace.isEmpty() || !ticketPattern.match(nativeTicket).hasMatch()) return {};
        return command(QStringLiteral(
            "$file=Get-Item -LiteralPath '%1/tickets/%2/network-report.json';"
            "if($file.Length -gt 250000){throw 'C3 report exceeds its response size'};"
            "Get-Content -LiteralPath $file.FullName -Raw").arg(workspace, nativeTicket));
    }

private:
    std::optional<HorizonC3Command> worker(const QString& genesis, const QString& mode) const
    {
        if (workspace.isEmpty() || workerHash.isEmpty()) return {};
        return command(QStringLiteral(
            "$bundle='%1';$state='%2';$genesis='%3';"
            "$worker=$bundle+'/light/pgn-light-worker.exe';"
            "if((Get-FileHash -LiteralPath $worker).Hash.ToLowerInvariant() -ne '%4')"
            "{throw 'C3 worker identity mismatch'};"
            "$profile=$state+'/light-profile.json';"
            "$profileObject=Get-Content -LiteralPath $profile -Raw | ConvertFrom-Json;"
            "if($profileObject.schema -ne 'PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1' -or $profileObject.gpu -ne '%5')"
            "{throw 'The C3 work profile does not belong to the paired GPU'};"
            "$pair=Get-Content -LiteralPath ($bundle+'/light/gateway.json') -Raw | ConvertFrom-Json;"
            "if($pair.schema -ne 'PGN_HORIZON_LIGHT_GATEWAY_V1' -or $pair.genesis -ne $genesis -or $pair.pin -notmatch '^[0-9a-f]{64}$')"
            "{throw 'C3 gateway pairing mismatch'};"
            "$env:PGN_HORIZON_LIGHT_ORIGIN=[string]$pair.origin;"
            "$env:PGN_HORIZON_LIGHT_PIN=[string]$pair.pin;"
            "$env:PGN_HORIZON_LIGHT_PROFILE=$profile;"
            "$ca=$bundle+'/light/gateway-ca.pem';"
            "if(Test-Path -LiteralPath $ca -PathType Leaf){$env:PGN_HORIZON_LIGHT_CA=$ca}"
            "else{Remove-Item Env:PGN_HORIZON_LIGHT_CA -ErrorAction SilentlyContinue};"
            "& $worker %6--state-root $state --genesis $genesis --bundle $bundle;"
            "exit $LASTEXITCODE").arg(bundle, workspace, genesis, workerHash, gpu, mode));
    }

    HorizonC3Command command(const QString& body) const
    {
        auto arguments = QStringList{
            "-T", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
            "-o", "ConnectTimeout=6", "-o", "ConnectionAttempts=1",
            "-o", "UserKnownHostsFile=" + knownHosts};
        if (!identity.isEmpty()) arguments.append({"-i", identity});
        if (!hostKeyAlias.isEmpty()) arguments.append({"-o", "HostKeyAlias=" + hostKeyAlias});
        const auto script = QStringLiteral("$ProgressPreference='SilentlyContinue';") + body;
        arguments.append({destination, "powershell.exe", "-NoProfile", "-NonInteractive",
                          "-EncodedCommand", encodedCommand(script)});
        return {ssh, arguments};
    }

    QString encodedCommand(const QString& body) const
    {
        const QString script = QStringLiteral(
            "$ErrorActionPreference='Stop';"
            "$ProgressPreference='SilentlyContinue';"
            "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
            "if($env:COMPUTERNAME -ne '%1'){throw 'Unexpected compute host'};"
            "%2").arg(computer, body);
        QByteArray utf16;
        utf16.reserve(script.size() * 2);
        for (const auto unit : script) {
            utf16.append(char(unit.unicode() & 255));
            utf16.append(char(unit.unicode() >> 8));
        }
        return QString::fromLatin1(utf16.toBase64());
    }
};

inline std::optional<HorizonC3Executor> horizonC3Executor(const QString& lightState, const QString& genesis)
{
    const QFileInfo descriptor(QDir(lightState).filePath("execution-host.json"));
    QFile file(descriptor.absoluteFilePath());
    if (!descriptor.isFile() || descriptor.isSymLink() || descriptor.isJunction() ||
        descriptor.size() > 4096 || !file.open(QIODevice::ReadOnly))
        return {};
    const auto raw = file.read(4097);
    if (raw.size() > 4096) return {};
    const auto value = QJsonDocument::fromJson(raw).object();
#ifdef Q_OS_WIN
    auto ssh = qEnvironmentVariable("PGN_HORIZON_C3_TRANSPORT");
    if (ssh.isEmpty()) {
        ssh = QStandardPaths::findExecutable("ssh");
    } else {
        const QFileInfo program(ssh);
        const auto expected = qEnvironmentVariable("PGN_HORIZON_C3_TRANSPORT_SHA256");
        // The transport runs: hash every byte (streamed, at most 64 MiB in 1 MiB reads).
        if (!program.isAbsolute() || !program.isFile() || !program.isExecutable() ||
            program.isSymLink() || program.size() <= 0 ||
            !QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(expected).hasMatch() ||
            !pgn::update::codeFileMatches(program.absoluteFilePath(), expected, 64*1024*1024, program.size()))
            return {};
        ssh = program.absoluteFilePath();
    }
#else
    const auto ssh = QStandardPaths::findExecutable("ssh");
#endif
    const auto destination = value.value("destination").toString();
    const auto computer = value.value("computer").toString();
    const auto hostKeyAlias = value.value("host_key_alias").toString();
    const auto bundle = value.value("bundle").toString();
    const auto hash = value.value("engine_sha256").toString();
    const auto gpu = value.value("gpu").toString();
    const auto workspace = value.value("workspace").toString();
    const auto workerHash = value.value("worker_sha256").toString();
    const QFileInfo knownHosts(value.value("known_hosts").toString());
    const QFileInfo identity(value.value("identity").toString());
    const auto matches = [](const char* pattern, const QString& input) {
        return QRegularExpression(QString::fromLatin1(pattern)).match(input).hasMatch();
    };
    if (value.value("schema") != "PGN_C3_EXECUTION_HOST_V1" || value.value("genesis") != genesis ||
        ssh.isEmpty() || !matches("\\A[a-zA-Z0-9_.-]+@[a-zA-Z0-9][a-zA-Z0-9.-]+\\z", destination) ||
        !matches("\\A[a-zA-Z0-9-]{1,63}\\z", computer) ||
        (!hostKeyAlias.isEmpty() && !matches("\\A[a-zA-Z0-9][a-zA-Z0-9.-]+\\z", hostKeyAlias)) ||
        !matches("\\A[a-zA-Z]:/[a-zA-Z0-9. _/-]+\\z", bundle) || QDir::cleanPath(bundle) != bundle ||
        !matches("\\A[0-9a-f]{64}\\z", hash) ||
        (!workspace.isEmpty() && (!matches("\\A[a-zA-Z]:/[a-zA-Z0-9. _/-]+\\z", workspace) || QDir::cleanPath(workspace) != workspace)) ||
        (!workerHash.isEmpty() && !matches("\\A[0-9a-f]{64}\\z", workerHash)) ||
        workspace.isEmpty()!=workerHash.isEmpty() ||
        !matches("\\AGPU-[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z", gpu) ||
        !knownHosts.isAbsolute() || !knownHosts.isFile() ||
        (!identity.filePath().isEmpty() && (!identity.isAbsolute() || !identity.isFile())))
        return {};
    return HorizonC3Executor{ssh, destination, knownHosts.absoluteFilePath(), hostKeyAlias,
        identity.filePath().isEmpty() ? QString{} : identity.absoluteFilePath(), computer, bundle, hash, gpu,
        workspace, workerHash};
}

} // namespace pgn::app
