#pragma once

#include "social/social_automatic_name.h"
#include "social/social_display_resolver.h"
#include "social/social_display_rpc_contract.h"
#include "social/social_name_availability.h"

#include <QPointer>
#include <functional>

namespace pgn::app {

// Publishes the saved public name of a Light Miner. Its gateway exposes neither
// address nor signature calls: the protected keys sign on this computer and the
// Core behind the gateway verifies both proofs before admitting the name.
class LightPublicName final : public QObject {
public:
    using Signed = std::function<void(QString, QString)>;
    using Wallet = std::function<void(const QString&, const QJsonArray&, std::function<void(QJsonValue, QString)>)>;
    // Empty while the mining key is also the Social key of this Light Miner.
    using SignProfile = std::function<void(QByteArray, Signed)>;

    LightPublicName(social::PublicDisplayRpc rpc, Wallet wallet, SignProfile profile,
                    social::Identity identity, QString recovery, QObject* parent)
        : QObject(parent), rpc_(std::move(rpc)), wallet_(std::move(wallet)), profile_(std::move(profile)),
          identity_(std::move(identity)), recovery_(std::move(recovery)), resolver_(rpc_, identity_, this) {}

    std::function<void(QString, QString)> changed;
    // The name the network shows for this profile, empty when it shows none.
    std::function<void(QString)> shown;
    // How long a name the network shows is trusted before it is read again.
    qint64 recheckAfterMs{600000};
    // A failed publication is tried again after this wait, doubled each time up to the cap.
    qint64 retryAfterMs{60000}, retryCapMs{3600000};
    static constexpr auto noneConfirmed = "public name: none confirmed, nothing published";
    // Asked just before a first name is sent: is it free among the ranked miners?
    // Absent, nothing is compared (social_name_availability.h).
    social::NameAvailabilityCheck nameAvailability;
    // The name was found on another miner: nothing was sent.
    std::function<void(QString)> nameTaken;
    // Failures in a row of the current publication, for the retry wait.
    int failures() const { return automatic_ ? automatic_->failures() : 0; }
    qint64 retryDelayMs() const { return automatic_ ? automatic_->retryDelayMs() : retryAfterMs; }

    void ensure(const QString& name)
    {
        // Without a confirmed name nothing is published. Say it once, not at every call.
        if (name.isEmpty()) {
            if (!unnamed_ && changed) changed(QStringLiteral("unnamed"), QString::fromLatin1(noneConfirmed));
            unnamed_ = true;
            return;
        }
        unnamed_ = false;
        if (reading_) return;
        if (automatic_) {
            automatic_->setPublicProfileName(name);
            automatic_->ensure(address_);
            return;
        }
        reading_ = true;
        const QPointer<LightPublicName> weak(this);
        wallet_("socialIdentity", {}, [weak, name](QJsonValue value, QString error) {
            if (!weak) return;
            weak->reading_ = false;
            const auto native = value.toObject();
            const auto address = native["address"].toString(), script = native["script"].toString();
            if (!error.isEmpty() || !social::displayAddress(QJsonValue(address)) || !social::displayScript(script) ||
                (!weak->profile_ && script != weak->identity_.subject)) {
                if (weak->changed)
                    weak->changed(QStringLiteral("unavailable"), error.isEmpty()
                        ? QStringLiteral("The protected mining identity does not match this Social profile.") : error);
                return;
            }
            weak->start(address, script);
            weak->ensure(name);
        });
    }

private:
    // Core accepts any block of its active chain as anchor, but stops showing the
    // name if that block is ever replaced. The newest ones are the likeliest to be.
    static constexpr qint64 anchorDepth = 6;

    social::PublicDisplayRpc rpc_;
    Wallet wallet_;
    SignProfile profile_;
    social::Identity identity_;
    QString recovery_, address_, script_;
    social::NativeDisplayResolver resolver_;
    social::AutomaticPublicName* automatic_{};
    social::NameLinkPacket current_;
    bool reading_{}, unnamed_{};

    void start(const QString& address, const QString& script)
    {
        address_ = address;
        script_ = script;
        const QPointer<LightPublicName> weak(this);
        const auto rpc = [weak](QString method, QJsonArray args, std::function<void(QJsonValue, QString)> done) {
            if (!weak) return;
            // The protected wallet already bound this address to its own script.
            if (method == "validateaddress")
                done(QJsonObject{{"isvalid", args.at(0) == QJsonValue(weak->address_)},
                                 {"scriptPubKey", weak->script_}}, {});
            else weak->rpc_(method, args, std::move(done));
        };
        social::NameLinkServices services;
        services.currentDisplayOnly = true;
        services.prepare = [weak](social::NameLinkIntent intent, QByteArray source, social::NameLinkPreparedReply done) {
            if (weak) weak->prepare(std::move(intent), std::move(source), std::move(done));
        };
        services.sign = [weak](social::NameLinkIntent, social::NameLinkSide side, QString, QByteArray challenge, Signed done) {
            if (weak) weak->sign(side, challenge, std::move(done));
        };
        services.submit = [weak](social::NameLinkIntent intent, QByteArray source,
                                 std::function<void(QJsonObject, QString)> done) {
            if (!weak) return;
            social::NameLinkPacket packet;
            const auto invalid = social::decodeNameLinkPacket(source, weak->identity_.genesis, packet);
            if (!invalid.isEmpty()) { done({}, invalid); return; }
            weak->whenFree(packet.id, intent.previousHead, [weak, source, opening = intent.nameOpening, done](QString refusal) {
                if (!refusal.isEmpty()) { done({}, refusal); return; }
                weak->resolver_.submit(source, [done](QJsonObject answer, QString error) {
                    if (error.isEmpty()) answer.insert("state", "verified_local");
                    done(std::move(answer), std::move(error));
                }, opening);
            });
        };
        services = social::guardNameSubmission(std::move(services),
            [weak](QString name, QSet<QString> own, std::function<void(social::NameVerdict)> done) {
                if (weak && weak->nameAvailability) weak->nameAvailability(std::move(name), std::move(own), std::move(done));
                else done({social::NameAvailability::Free, {}, 0, false});
            },
            [weak](QString name) { if (weak && weak->nameTaken) weak->nameTaken(std::move(name)); });
        automatic_ = new social::AutomaticPublicName(rpc, std::move(services), identity_, recovery_, this);
        automatic_->recheckAfterMs = recheckAfterMs;
        automatic_->retryAfterMs = retryAfterMs;
        automatic_->retryCapMs = retryCapMs;
        automatic_->changed = [weak](QString state, QString detail) {
            if (weak && weak->changed) weak->changed(std::move(state), std::move(detail));
        };
        automatic_->shown = [weak](QString label) {
            if (weak && weak->shown) weak->shown(std::move(label));
        };
    }

    // Calls back without a reason when the network holds no name for this profile, the one that this consent follows,
    // or only this very certificate. A second first certificate would be a conflict
    // that Core never resolves.
    void whenFree(const QString& certificate, const QString& previous, std::function<void(QString)> done, int attempts = 20)
    {
        const QPointer<LightPublicName> weak(this);
        rpc_("getsocialdisplaylinks", {QJsonValue(QJsonArray{identity_.subject})},
             [weak, certificate, previous, done, attempts](QJsonValue value, QString error) {
            if (!weak) return;
            const auto root = value.toObject();
            if (error.isEmpty() && root["state"] == "loading" && attempts > 0) {
                QTimer::singleShot(250, weak.data(), [weak, certificate, previous, done, attempts] {
                    if (weak) weak->whenFree(certificate, previous, done, attempts - 1);
                });
                return;
            }
            const auto rows = root["results"].toArray();
            const auto row = rows.isEmpty() ? QJsonObject{} : rows[0].toObject();
            if (!error.isEmpty() || root["schema"] != "PGN_SOCIAL_CURRENT_DISPLAY_1" || root["genesis"] != weak->identity_.genesis ||
                rows.size() != 1 || row["social_script"] != weak->identity_.subject || row["complete"] != true)
                done(QStringLiteral("The Work service could not check this name."));
            else if (row["state"] != "unlinked" && (certificate.isEmpty() || row["certificate_id"] != certificate) &&
                     (row["state"] != "linked" || row["certificate_id"] != previous))
                done(QStringLiteral("This profile already has a name on the network."));
            else done({});
        });
    }

    void present(const social::NameLinkIntent& intent, const QByteArray& source, social::NameLinkPreparedReply done)
    {
        social::NameLinkPacket packet;
        const auto invalid = social::decodeNameLinkPacket(source, identity_.genesis, packet);
        const auto label = social::nameOpeningLabel(packet.statement, intent.nameOpening);
        if (!invalid.isEmpty() || label.isEmpty()) {
            done({}, invalid.isEmpty() ? QStringLiteral("The name differs from the signed consent.") : invalid);
            return;
        }
        current_ = packet;
        const auto has = [&](const char* proof) { return !packet.certificate[QLatin1String(proof)].toString().isEmpty(); };
        social::NameLinkPrepared prepared;
        prepared.displayName = label;
        prepared.anchor = packet.statement["anchor_hash"].toString();
        prepared.height = packet.statement["anchor_height"].toInt(-1);
        prepared.socialVerified = has("social_proof");
        prepared.nativeVerified = has("operator_proof");
        prepared.packet = std::move(packet);
        done(std::move(prepared), {});
    }

    void prepare(social::NameLinkIntent intent, QByteArray source, social::NameLinkPreparedReply done)
    {
        if (intent.session != identity_ || intent.nativeScript != script_ || intent.nameOpening.isEmpty()) {
            done({}, QStringLiteral("The Light Miner identity changed."));
            return;
        }
        if (source.isEmpty()) { create(std::move(intent), std::move(done)); return; }
        social::NameLinkPacket packet;
        const auto invalid = social::decodeNameLinkPacket(source, identity_.genesis, packet);
        if (!invalid.isEmpty()) { done({}, invalid); return; }
        const QPointer<LightPublicName> weak(this);
        rpc_("getblockhash", {packet.statement["anchor_height"]},
             [weak, intent, source, done, anchor = packet.statement["anchor_hash"].toString()](QJsonValue value, QString error) {
            if (!weak) return;
            if (!error.isEmpty() || !social::hexField(value.toString(), 64)) {
                done({}, QStringLiteral("The Work service could not check this name."));
                return;
            }
            // Replace a saved consent only after its block left the active branch.
            if (value.toString() == anchor) { weak->present(intent, source, done); return; }
            weak->whenFree({}, intent.previousHead, [weak, intent, done](QString refusal) {
                if (refusal.isEmpty()) weak->create(intent, done);
                else done({}, refusal);
            });
        });
    }

    void create(social::NameLinkIntent intent, social::NameLinkPreparedReply done)
    {
        const QPointer<LightPublicName> weak(this);
        rpc_("getpgnparticipants", {0, 1, address_}, [weak, intent, done](QJsonValue value, QString error) {
            if (!weak) return;
            const auto root = value.toObject();
            const auto rows = root["participants"].toArray();
            const auto row = rows.isEmpty() ? QJsonObject{} : rows[0].toObject();
            const auto operatorId = rows.isEmpty() ? social::linkHash(QByteArray::fromHex(weak->script_.toLatin1()))
                                                   : row["operator_id"].toString();
            const auto height = root["height"].toInteger(-1);
            if (!error.isEmpty() || root["genesis"] != weak->identity_.genesis || !root["participants"].isArray() ||
                rows.size() > 1 || (!rows.isEmpty() && row["signing_script"] != weak->script_) ||
                !social::hexField(operatorId, 64) || !social::hexField(root["bestblockhash"].toString(), 64) ||
                height < 0 || height > 2147483647) {
                done({}, QStringLiteral("The Work service cannot publish names yet."));
                return;
            }
            // On a chain that short, the first block is the one that cannot change.
            if (height <= anchorDepth) { weak->compose(intent, operatorId, 0, weak->identity_.genesis, done); return; }
            weak->rpc_("getblockhash", {height - anchorDepth},
                       [weak, intent, operatorId, done, anchored = height - anchorDepth](QJsonValue hash, QString error) {
                if (!weak) return;
                if (!error.isEmpty() || !social::hexField(hash.toString(), 64))
                    done({}, QStringLiteral("The Work service could not check this name."));
                else weak->compose(intent, operatorId, anchored, hash.toString(), done);
            });
        });
    }

    void compose(const social::NameLinkIntent& intent, const QString& operatorId, qint64 height, const QString& anchor,
                 const social::NameLinkPreparedReply& done)
    {
        QJsonObject statement{{"v", 2}, {"genesis", identity_.genesis},
            {"origin", "pgn-social://" + identity_.genesis}, {"scope", "display_link_for_script_history"},
            {"action", intent.action}, {"social_script", identity_.subject},
            {"operator_script", script_}, {"operator_id", operatorId},
            {"anchor_hash", anchor}, {"anchor_height", height},
            {"previous_link", intent.previousHead}, {"nonce", QString(64, '0')}};
        statement.insert("nonce", social::nameOpeningNonce(statement, intent.nameOpening));
        present(intent, social::canonical(QJsonObject{{"statement", statement}, {"social_proof", ""},
            {"operator_proof", ""}, {"authorizer_script", ""}, {"authorization_proof", ""}}), done);
    }

    void sign(social::NameLinkSide side, const QByteArray& challenge, Signed done)
    {
        const bool native = side == social::NameLinkSide::Native;
        if ((!native && side != social::NameLinkSide::Social) ||
            challenge != (native ? current_.nativeChallenge : current_.socialChallenge)) {
            done({}, QStringLiteral("The name consent changed."));
            return;
        }
        if (!native && profile_) { profile_(current_.source, std::move(done)); return; }
        wallet_("signPublicName", {script_, native ? "operator" : "social", QString::fromUtf8(current_.source)},
                [done](QJsonValue value, QString error) {
            done(value.toObject()["signature"].toString(), std::move(error));
        });
    }
};

} // namespace pgn::app
