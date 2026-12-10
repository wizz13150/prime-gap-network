#pragma once

#include "app/horizon_portable_social.h"
#include "social/social_display_resolver.h"
#include "social/social_display_rpc_contract.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QRandomGenerator>
#include <QSettings>

namespace pgn::app {

// This association labels verified activity. Both keys authorize the public
// statement; neither the profile code nor a spend authorization leaves its vault.
class ProfileActivityBinding final : public QObject {
public:
    using Result = std::function<void(QString, QString)>;
    using SignNative = std::function<void(QString, QByteArray, Result)>;
    // The Social side signed by the Full Node's wallet, when there is no portable profile.
    using SignSocial = std::function<void(QByteArray, Result)>;

    ProfileActivityBinding(PortableSocialProfile* profile, social::Identity identity,
                           social::PublicDisplayRpc rpc, SignNative signer, QObject* parent)
        : QObject(parent), profile_(profile), identity_(std::move(identity)),
          rpc_(std::move(rpc)), signer_(std::move(signer)), slot_(profile->binding()) { clock_.start(); }

    // A Full Node without a portable profile: its wallet holds the Social key.
    ProfileActivityBinding(social::Identity identity, social::PublicDisplayRpc rpc, SignNative signer,
                           SignSocial social, QObject* parent)
        : QObject(parent), identity_(std::move(identity)), rpc_(std::move(rpc)), signer_(std::move(signer)),
          social_(std::move(social)) { clock_.start(); }

    // Receives each new outcome once ("failed", "submitted", "linked"), never a
    // repetition of the previous one, so a log stays readable.
    std::function<void(QString, QString)> diagnostic;
    // How long a binding the network shows is trusted before it is read again:
    // a rebuilt chain forgets it, and it is then signed again.
    qint64 recheckAfterMs{600000};

    void ensure(const QString& address, const QString& script)
    {
        if (busy_ || (complete_ == script && clock_.elapsed() < completeUntil_) || !current() ||
            !social::displayAddress(QJsonValue(address)) || !social::displayScript(script)) return;
        busy_ = true;
        const QPointer<ProfileActivityBinding> weak(this);
        rpc_("getpgnparticipants", {0, 1, address}, [weak, script](QJsonValue value, QString error) {
            if (!weak || !weak->current()) return;
            const auto response = value.toObject();
            const auto participants = response["participants"].toArray();
            if (!error.isEmpty() || response["genesis"] != weak->identity_.genesis ||
                !response["participants"].isArray() || participants.size() > 1) {
                weak->fail(error.isEmpty() ? QStringLiteral("The mining identity could not be read.") : error);
                return;
            }
            const auto row = participants.isEmpty() ? QJsonObject{} : participants[0].toObject();
            const auto operatorId = participants.isEmpty()
                ? social::linkHash(QByteArray::fromHex(script.toLatin1()))
                : row["operator_id"].toString();
            if (!social::hexField(operatorId, 64) ||
                (!participants.isEmpty() && row["signing_script"] != script)) {
                weak->fail(QStringLiteral("The mining identity belongs to another signing key."));
                return;
            }
            weak->readBinding(script, operatorId);
        });
    }

private:
    QPointer<PortableSocialProfile> profile_;
    social::Identity identity_;
    social::PublicDisplayRpc rpc_;
    SignNative signer_;
    SignSocial social_;
    QString slot_, complete_, reported_;
    QElapsedTimer clock_;
    qint64 completeUntil_{};
    bool busy_{};

    bool current() const
    {
        if (social_) return true;
        return profile_ && !slot_.isEmpty() && profile_->binding() == slot_;
    }

    void report(const QString& state, const QString& detail)
    {
        const auto outcome = state + '\n' + detail;
        if (outcome == reported_) return;
        reported_ = outcome;
        if (diagnostic) diagnostic(state, detail);
    }

    void fail(const QString& reason)
    {
        busy_ = false;
        report(QStringLiteral("failed"), reason);
    }

    void readBinding(const QString& script, const QString& operatorId)
    {
        const QPointer<ProfileActivityBinding> weak(this);
        rpc_("getpgnprofilebinding", {operatorId}, [weak, script, operatorId](QJsonValue value, QString error) {
            if (!weak || !weak->current()) return;
            const auto row = value.toObject();
            const auto anchor = row["bestblockhash"].toString();
            const auto height = row["height"].toInteger(-1);
            if (!error.isEmpty() || row["schema"] != "PGN_SOCIAL_PROFILE_BINDING_1" ||
                row["genesis"] != weak->identity_.genesis || row["operator_id"] != operatorId ||
                row["permissions_granted"] != false || !social::hexField(anchor, 64) ||
                height < 0 || height > 2147483647 || row["height"].toDouble() != double(height)) {
                weak->fail(error.isEmpty() ? QStringLiteral("The network did not answer the profile binding question.") : error);
                return;
            }
            const auto state = row["state"].toString();
            const auto key = "social/activity-consents/" + weak->identity_.genesis +
                             '/' + weak->identity_.subject + '/' + operatorId;
            const auto rotation = activityRotationKey(weak->identity_.genesis, weak->identity_.subject);
            QSettings storage;
            if (state == "linked" && row["profile_script"] == weak->identity_.subject) {
                storage.remove(key);
                storage.remove(rotation);
                weak->complete_ = script;
                weak->completeUntil_ = weak->clock_.elapsed() + weak->recheckAfterMs;
                weak->busy_ = false;
                weak->report(QStringLiteral("linked"), {});
                return;
            }
            // A saved local profile can resume its first binding. A withdrawal
            // or an association to another profile needs fresh consent: Renew
            // gives it, once, to the profile it created. The new link then
            // follows the miner's current head, so nothing before it is undone.
            const auto head = row["certificate_id"].toString();
            const bool renewing = (state == "linked" || state == "withdrawn") &&
                storage.value(rotation).toBool() && social::hexField(head, 64) &&
                row["profile_script"] != weak->identity_.subject;
            if (state != "unlinked" && !renewing) {
                weak->fail("The miner keeps its current association (" + state + ").");
                return;
            }
            const auto previous = renewing ? head : QString(64, '0');
            const auto saved = storage.value(key).toByteArray();
            social::NameLinkPacket packet;
            if (!saved.isEmpty() && social::decodeNameLinkPacket(saved, weak->identity_.genesis, packet,
                                                                 social::activityProfileScope).isEmpty() &&
                packet.action == "bind" && packet.previous == previous && packet.operatorId == operatorId &&
                packet.nativeScript == script && packet.socialScript == weak->identity_.subject &&
                !packet.certificate["operator_proof"].toString().isEmpty() &&
                !packet.certificate["social_proof"].toString().isEmpty()) {
                const auto savedAnchor = packet.statement["anchor_hash"].toString();
                const auto savedHeight = packet.statement["anchor_height"].toInteger(-1);
                if (savedHeight > height) {
                    weak->prepare(script,key,operatorId,previous,anchor,height);
                    return;
                }
                if (savedAnchor == anchor && savedHeight == height) {
                    weak->submit(saved);
                    return;
                }
                // Retry the same signed consent after a lost response. Replace
                // it only after this branch proves that its old anchor changed.
                weak->rpc_("getblockhash", {savedHeight},
                    [weak,saved,savedAnchor,script,key,operatorId,previous,anchor,height](QJsonValue current,QString error) {
                        if (!weak || !weak->current()) return;
                        const auto canonicalAnchor = current.toString();
                        if (!error.isEmpty() || !social::hexField(canonicalAnchor,64)) {
                            weak->fail(error.isEmpty() ? QStringLiteral("The saved binding could not be checked.") : error);
                            return;
                        }
                        if (canonicalAnchor == savedAnchor) weak->submit(saved);
                        else weak->prepare(script,key,operatorId,previous,anchor,height);
                    });
                return;
            }
            weak->prepare(script,key,operatorId,previous,anchor,height);
        });
    }

    void prepare(const QString& script,const QString& key,const QString& operatorId,
                 const QString& previous,const QString& anchor,qint64 height)
    {
        QString nonce;
        for (int i = 0; i < 4; ++i)
            nonce += QString("%1").arg(QRandomGenerator::system()->generate64(),16,16,QLatin1Char('0'));
        const QJsonObject statement{{"v",2},{"genesis",identity_.genesis},
            {"origin","pgn-social://"+identity_.genesis},{"scope",social::activityProfileScope},
            {"action","bind"},{"social_script",identity_.subject},{"operator_script",script},
            {"operator_id",operatorId},{"anchor_hash",anchor},{"anchor_height",height},
            {"previous_link",previous},{"nonce",nonce}};
        const QJsonObject certificate{{"statement",statement},{"social_proof",""},{"operator_proof",""},
            {"authorizer_script",""},{"authorization_proof",""}};
        sign(script,key,certificate);
    }

    void sign(const QString& script, const QString& key, const QJsonObject& certificate)
    {
        const QPointer<ProfileActivityBinding> weak(this);
        signer_(script, social::canonical(certificate), [weak, key, certificate](QString signature, QString error) {
            if (!weak || !weak->current()) return;
            if (!error.isEmpty() || signature.isEmpty()) {
                weak->fail(error.isEmpty() ? QStringLiteral("The mining key did not sign the binding.") : error);
                return;
            }
            auto consent = certificate;
            consent["operator_proof"] = signature;
            const auto signed_ = [weak, key, consent](QByteArray proof, QString failure) {
                if (!weak || !weak->current()) return;
                if (!failure.isEmpty() || proof.isEmpty()) {
                    weak->fail(failure.isEmpty() ? QStringLiteral("The profile did not sign the binding.") : failure);
                    return;
                }
                auto finished = consent;
                finished["social_proof"] = QString::fromLatin1(proof);
                const auto source = social::canonical(finished);
                QSettings storage;
                storage.setValue(key, source);
                storage.sync();
                if (storage.status() != QSettings::NoError) {
                    weak->fail(QStringLiteral("The signed binding could not be saved on this computer."));
                    return;
                }
                weak->submit(source);
            };
            if (weak->social_)
                weak->social_(social::canonical(consent), [signed_](QString proof, QString failure) {
                    signed_(proof.toLatin1(), std::move(failure));
                });
            else weak->profile_->signBinding(weak->identity_, social::canonical(consent), signed_);
        });
    }

    void submit(QByteArray source)
    {
        const QPointer<ProfileActivityBinding> weak(this);
        // Core answers "queued" first; the next ensure() reads the binding again.
        rpc_("submitsocialdisplaylink", {QString::fromUtf8(source)}, [weak](QJsonValue value, QString error) {
            if (!weak) return;
            const auto answer = value.toObject();
            const auto state = answer["state"].toString();
            if (!error.isEmpty()) weak->fail(error);
            else if (state == "rejected" || state == "uncertain" || state == "conflict")
                weak->fail("The network refused the binding (" + state + "): " + answer["reason"].toString());
            else {
                weak->busy_ = false;
                weak->report(QStringLiteral("submitted"), state);
            }
        });
    }
};

} // namespace pgn::app
