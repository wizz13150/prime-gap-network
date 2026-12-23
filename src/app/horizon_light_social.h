#pragma once

#include "app/horizon_light_public_name.h"
#include "app/horizon_light_status.h"
#include "app/horizon_portable_social.h"
#include "app/horizon_profile_activity.h"
#include "app/horizon_public_name_log.h"
#include "social/social_core_service.h"
#include "social/social_display_resolver.h"
#include "social/social_leaderboard.h"
#include "social/social_name_availability.h"
#include "social/social_signing_contract.h"
#include "ui/public_profile_store.h"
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
                            const std::shared_ptr<QPointer<social::NativeDisplayResolver>>& display,
                            PortableSocialProfile* portable) {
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
    auto activeSlot=std::make_shared<QString>();
    auto loading=std::make_shared<bool>(false);
    auto* timer = new QTimer(view);
    timer->setInterval(3000);
    QObject::connect(timer, &QTimer::timeout, timer, [owned,endpoint,connection,display,wallet,storage,genesis,signer,vault,activeSlot,loading,portable] {
        const auto slot=portable?portable->binding():QString{};
        if (!owned || !endpoint || *loading || (*connection&&*activeSlot==slot) ||
            (slot.isEmpty()&&!QFileInfo(vault).isFile())) return;
        *loading=true;
        const auto attach=[owned,endpoint,connection,display,wallet,storage,genesis,signer,activeSlot,loading,portable,slot](QJsonValue response,QString error) {
            *loading=false;
            if (!owned || !endpoint || (portable&&portable->binding()!=slot) || !error.isEmpty()) return;
            const auto identity = response.toObject();
            const auto address = identity.value("address").toString(), script = identity.value("script").toString();
            if (!address.startsWith("tpgn") || !script.startsWith("0014") || !social::hexField(script, 44)) return;
            social::CoreSocialContext context{{genesis, script}, address,
                QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()), "global", "PGN Testnet"};
            context.decisionsFile = QDir(storage).filePath("social/" + genesis + "/chat-decisions.json");
            social::CoreSocialCrypto crypto;
            crypto.sign = [wallet,genesis,script,address,portable,slot](QByteArray message, auto done) {
                if (!slot.isEmpty()) {
                    if (portable->binding()!=slot) { done({},"The portable profile changed."); return; }
                    portable->sign({genesis,script},address,std::move(message),[done](QByteArray proof,QString error) {
                        done(QString::fromLatin1(proof),std::move(error));
                    });
                    return;
                }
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
            if (*connection) {
                (*connection)->stop();
                (*connection)->deleteLater();
            }
            auto* service = new social::CoreSocialService(std::move(context), std::move(crypto), std::move(rpc),
                QDir(storage).filePath("social/" + genesis + '/' + script + "/outbox.json"), owned);
            *connection = service;
            *activeSlot=slot;
            social::PublicDisplayRpc names = [endpoint](QString method, QJsonArray args, auto done) {
                if (!endpoint) { done({}, QStringLiteral("Verified Social names are unavailable")); return; }
                endpoint->readSocial(method, args, std::move(done));
            };
            *display = new social::NativeDisplayResolver(names, service->identity(), service);
            if (!slot.isEmpty()) {
                auto* binding = new ProfileActivityBinding(portable,service->identity(),names,
                    [wallet](QString actor,QByteArray consent,auto done) {
                        wallet("signProfileBinding",{actor,"operator",QString::fromUtf8(consent)},
                               [done](QJsonValue value,QString error) {
                            done(value.toObject()["signature"].toString(),std::move(error));
                        });
                    },service);
                binding->diagnostic = [](QString state, QString detail) {
                    recordPublicNameStatus(QStringLiteral("profile_binding"), state, detail);
                };
                const QPointer<ProfileActivityBinding> weak(binding);
                auto* refresh = new QTimer(binding);
                refresh->setInterval(5000);
                QObject::connect(refresh,&QTimer::timeout,binding,[weak,wallet] {
                    if(!weak)return;
                    const auto address=weak->property("pgn_activity_address").toString();
                    if(!address.isEmpty()){weak->ensure(address,weak->property("pgn_activity_script").toString());return;}
                    wallet("socialIdentity",{},[weak](QJsonValue value,QString error) {
                        if(!weak||!error.isEmpty())return;
                        const auto native=value.toObject();
                        const auto address=native["address"].toString(), actor=native["script"].toString();
                        if(!social::displayAddress(QJsonValue(address))||!social::displayScript(actor))return;
                        weak->setProperty("pgn_activity_address",address);
                        weak->setProperty("pgn_activity_script",actor);
                        weak->ensure(address,actor);
                    });
                });
                refresh->start();
            }
            (*display)->restoreChatNames();
            LightPublicName::SignProfile signProfile;
            if (!slot.isEmpty()) signProfile = [portable,slot,identity=service->identity()](QByteArray consent, auto done) {
                if (portable->binding()!=slot) { done({},"The portable profile changed."); return; }
                portable->signName(identity,consent,[done](QByteArray proof,QString error) {
                    done(QString::fromLatin1(proof),std::move(error));
                });
            };
            auto* publicName = new LightPublicName(names,wallet,std::move(signProfile),service->identity(),
                QDir(storage).filePath("social/" + genesis + '/' + script + "/public-consent.json.automatic"),service);
            publicName->changed = [owned](QString state,QString error) {
                recordPublicNameStatus(QStringLiteral("public_name"), state, error);
                if (!owned) return;
                owned->setProperty("pgn_social_name_state",state);
                owned->setProperty("pgn_social_name_error",error);
                if (state=="active") owned->refreshPublicNames();
            };
            publicName->shown = [](QString label) {
                QSettings settings;
                ui::observePublicNameOnNetwork(settings,label);
            };
            auto* publicNameTimer = new QTimer(publicName);
            publicNameTimer->setInterval(5000);
            QObject::connect(publicNameTimer,&QTimer::timeout,publicName,[publicName] {
                publicName->ensure(ui::confirmedSocialProfileName(QSettings()));
            });
            publicNameTimer->start();
            service->leaderboard = [endpoint](social::ReadRequest request, social::Services::Reply done) {
                QJsonArray profileArgs, legacyArgs;
                const bool validProfile = social::leaderboardArguments(request, profileArgs, true);
                const bool validLegacy = social::leaderboardArguments(request, legacyArgs);
                if (!endpoint || (!validProfile && !validLegacy)) {
                    done({}, QStringLiteral("Choose a valid leaderboard page"));
                    return;
                }
                const auto readLegacy = [endpoint, request, legacyArgs, done] {
                    if (!endpoint) { done({}, QStringLiteral("Verified Gold Social connection is unavailable")); return; }
                    endpoint->readSocial("getpgnleaderboard", legacyArgs, [request, done](QJsonValue value, QString error) {
                        social::Snapshot view;
                        if (error.isEmpty()) error = social::decodeLeaderboard(request, value.toObject(), view);
                        done(std::move(view), error);
                    });
                };
                if (!validProfile) { readLegacy(); return; }
                endpoint->readSocial("getpgnprofileleaderboard", profileArgs,
                        [request, done, readLegacy, validLegacy](QJsonValue value, QString error) {
                    if (validLegacy && error == HorizonLightStatus::profileLeaderboardUnavailable) {
                        readLegacy();
                        return;
                    }
                    social::Snapshot view;
                    if (error.isEmpty()) error = social::decodeLeaderboard(request, value.toObject(), view, true);
                    done(std::move(view), error);
                });
            };
            // Just before a first name is sent: no ranked miner may already show it.
            auto* availability = new social::PublicNameAvailability(service->identity(), service->leaderboard,
                [resolver = QPointer<social::NativeDisplayResolver>(*display)](social::LeaderboardPeriod period,
                        QStringList operators, social::LeaderboardNamesReply done) {
                    if (resolver) resolver->readOperatorNames(std::move(period), std::move(operators), std::move(done));
                    else done({}, QStringLiteral("Current operator names are unavailable"));
                }, publicName);
            publicName->nameAvailability = [availability](QString name, QSet<QString> own,
                                                         std::function<void(social::NameVerdict)> done) {
                availability->check(name, own, std::move(done));
            };
            publicName->nameTaken = [](QString name) {
                QSettings settings;
                ui::refusePublicNameAsTaken(settings, name);
                recordPublicNameStatus(QStringLiteral("public_name"), QStringLiteral("name_taken"), name);
            };
            service->changed = [owned] { if (owned) owned->refresh(); };
            service->diagnostic = [owned](QString error) { if (owned) owned->setProperty("pgn_social_service_error", error); };
            owned->setProperty("pgn_social_identity", QJsonObject{{"genesis", genesis}, {"script", script}});
            owned->setIdentity(service->identity());
            service->start();
        };
        if (!slot.isEmpty())portable->readIdentity([attach](QJsonObject identity,QString error) {
            attach(std::move(identity),std::move(error));
        });
        else wallet("socialIdentity",{},attach);
    });
    timer->start();
}

} // namespace pgn::app
