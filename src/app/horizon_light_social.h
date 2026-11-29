#pragma once

#include "app/horizon_light_status.h"
#include "social/social_core_service.h"
#include "social/social_display_resolver.h"
#include "social/social_leaderboard.h"
#include "social/social_signing_contract.h"
#include "ui/social_view.h"
#include "ui/wallet_core_view.h"
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUuid>

namespace pgn::app {

inline void verifyLightSocial(QObject* owner, const QString& signer, const QString& genesis,
                              QString script, QByteArray message, QString signature,
                              social::CoreSocialCrypto::Verified done) {
    const auto separator = message.indexOf('\n');
    const auto address = QJsonDocument::fromJson(message.mid(separator + 1)).object().value("signing_address").toString();
    const auto invalid = social::signingRequestError({genesis, script, address}, message,
        QDateTime::currentMSecsSinceEpoch(), social::EnvelopeUse::StoredVerification);
    if (!invalid.isEmpty() || signature.isEmpty() || signature.size() > 512) {
        done(false, invalid.isEmpty() ? QStringLiteral("Bounded Social proof required") : invalid);
        return;
    }
    auto* process = new QProcess(owner);
    const auto input = script.toLatin1() + '\n' + genesis.toLatin1() + '\n' + message.toHex() + '\n' + signature.toLatin1() + '\n';
    QObject::connect(process, &QProcess::started, process, [process, input] {
        process->write(input);
        process->closeWriteChannel();
    });
    QObject::connect(process, &QProcess::finished, process, [process, done](int code, QProcess::ExitStatus status) {
        const bool valid = status == QProcess::NormalExit && code == 0;
        done(valid, valid ? QString{} : QStringLiteral("Invalid native Social proof"));
        process->deleteLater();
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [process, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        done(false, QStringLiteral("The local Social verifier is unavailable"));
        process->deleteLater();
    });
    process->start(signer, {"--verify-social"});
    QTimer::singleShot(5000, process, [process] { if (process->state() != QProcess::NotRunning) process->kill(); });
}

inline void bindLightSocial(ui::SocialView* view, HorizonLightStatus* gateway,
                            ui::WalletAccountRequest wallet,
                            const QString& programRoot, const QString& state, const QString& storage,
                            const QString& genesis, const std::shared_ptr<QPointer<social::CoreSocialService>>& connection,
                            const std::shared_ptr<QPointer<social::NativeDisplayResolver>>& display) {
    if (!gateway || !wallet) return;
    const auto signer = QDir(programRoot).filePath(QStringLiteral("EngineRuntime/light/pgn-light-key-provider"
#ifdef Q_OS_WIN
        ".exe"
#endif
    ));
    const auto vault = QDir(state).filePath(QStringLiteral(
#ifdef Q_OS_WIN
        "work-key.dpapi"
#else
        "work-key.secret-ref"
#endif
    ));
    const QPointer<ui::SocialView> owned(view);
    const QPointer<HorizonLightStatus> endpoint(gateway);
    auto* timer = new QTimer(view);
    timer->setInterval(3000);
    QObject::connect(timer, &QTimer::timeout, timer, [owned, endpoint, connection, display, wallet, storage, genesis, signer, vault, timer] {
        if (!owned || !endpoint || *connection || !QFileInfo(vault).isFile()) return;
        wallet("socialIdentity", {}, [owned, endpoint, connection, display, wallet, storage, genesis, signer, timer](QJsonValue response, QString error) {
            if (!owned || !endpoint || *connection || !error.isEmpty()) return;
            const auto identity = response.toObject();
            const auto address = identity.value("address").toString(), script = identity.value("script").toString();
            if (!address.startsWith("tpgn") || !script.startsWith("0014") || !social::hexField(script, 44)) return;
            social::CoreSocialContext context{{genesis, script}, address,
                QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()), "global", "PGN Testnet"};
            social::CoreSocialCrypto crypto;
            crypto.sign = [wallet, genesis, script, address](QByteArray message, auto done) {
                const auto invalid = social::signingRequestError({genesis, script, address}, message);
                if (!invalid.isEmpty()) { done({}, invalid); return; }
                wallet("signSocial", {script, QString::fromLatin1(message.toHex())}, [done](QJsonValue value, QString error) {
                    done(value.toObject().value("signature").toString(), error);
                });
            };
            crypto.verify = [owned, signer, genesis](QString script, QByteArray message, QString signature, auto done) {
                if (!owned) return;
                verifyLightSocial(owned, signer, genesis, std::move(script), std::move(message), std::move(signature), std::move(done));
            };
            social::CoreSocialRpc rpc = [endpoint](social::CoreSocialCall call, QJsonArray args, auto done) {
                if (!endpoint) { done({}, QStringLiteral("Gold Social connection is unavailable")); return; }
                const auto method = call == social::CoreSocialCall::SubmitEvent ? "submitsocialevent" :
                    call == social::CoreSocialCall::ReadEvents ? "getsocialevents" : "getsocialpeers";
                endpoint->readSocial(method, args, std::move(done));
            };
            auto* service = new social::CoreSocialService(std::move(context), std::move(crypto), std::move(rpc),
                QDir(storage).filePath("social/" + genesis + '/' + script + "/outbox.json"), owned);
            *connection = service;
            social::PublicDisplayRpc names = [endpoint](QString method, QJsonArray args, auto done) {
                if (!endpoint) { done({}, QStringLiteral("Verified Social names are unavailable")); return; }
                endpoint->readSocial(method, args, std::move(done));
            };
            *display = new social::NativeDisplayResolver(std::move(names), service->identity(), service);
            service->leaderboard = [endpoint](social::ReadRequest request, social::Services::Reply done) {
                QJsonArray args;
                if (!endpoint || !social::leaderboardArguments(request, args)) {
                    done({}, QStringLiteral("Choose a valid leaderboard page"));
                    return;
                }
                endpoint->readSocial("getpgnleaderboard", args, [request, done](QJsonValue value, QString error) {
                    social::Snapshot view;
                    if (error.isEmpty()) error = social::decodeLeaderboard(request, value.toObject(), view);
                    done(std::move(view), error);
                });
            };
            service->changed = [owned] { if (owned) owned->refresh(); };
            service->diagnostic = [owned](QString error) { if (owned) owned->setProperty("pgn_social_service_error", error); };
            owned->setProperty("pgn_social_identity", QJsonObject{{"genesis", genesis}, {"script", script}});
            owned->setIdentity(service->identity());
            timer->stop();
            service->start();
        });
    });
    timer->start();
}

} // namespace pgn::app
