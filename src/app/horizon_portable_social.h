#pragma once

#include "social/social_data.h"
#include "social/social_signing_contract.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QTimer>
#include <QUuid>

namespace pgn::app {

// Renew records that the new profile it created may take over this miner's
// activity from the profile the chain names now. The wallet still signs that
// step; the record only stands for the person's click.
inline QString activityRotationKey(const QString& genesis, const QString& subject)
{
    return "social/activity-rotation/" + genesis + '/' + subject;
}

class PortableSocialProfile final : public QObject {
public:
    using Reply = std::function<void(QByteArray, QString)>;
    using IdentityReply = std::function<void(QJsonObject, QString)>;

    PortableSocialProfile(QString genesis, const QString& bundle, const QString& storage, QObject* parent)
        : QObject(parent), genesis_(std::move(genesis)), storage_(QDir(storage).filePath("social/" + genesis_ + "/profiles")),
          signer_(QDir(bundle).filePath(QStringLiteral("EngineRuntime/light/pgn-light-key-provider"
#ifdef Q_OS_WIN
              ".exe"
#endif
          )))
    {
        QSettings settings(selectionFile(),QSettings::IniFormat);
        const auto saved = settings.value("selected",QSettings().value(legacySelectionKey())).toString();
        if (validSlot(saved) && QFileInfo(vault(saved)).isFile()) {
            selected_ = saved;
            active_ = settings.value("active",false).toBool();
        }
    }

    bool available() const { return social::hexField(genesis_,64) && QFileInfo(signer_).isExecutable(); }
    bool configured() const { return !selected_.isEmpty(); }
    QString binding() const { return active_?selected_:QString{}; }
    std::function<void()> changed;

    void prepareExisting()
    {
        if (configured() || changing_) return;
        const QFileInfo directory(storage_.absolutePath());
        if (directory.isSymLink() || (directory.exists() &&
                (!directory.isDir() || !directory.isReadable()))) return;
        const auto suffix = QFileInfo(vault(QString(32,'0'))).suffix();
        const auto candidates = storage_.entryInfoList({QStringLiteral("*.") + suffix},
                                                        QDir::Files | QDir::Hidden | QDir::System);
        if (candidates.isEmpty()) {
            createOrImport({},[](QByteArray,QString){},false);
            return;
        }
        // An older installation can retain the vault while losing its selector.
        // Recover only an unambiguous vault and verify it through the signer.
        if (candidates.size()!=1 || !candidates.first().isFile() || candidates.first().isSymLink()) return;
        const auto slot = candidates.first().completeBaseName();
        if (!validSlot(slot)) return;
        changing_ = true;
        run("--profile-script",slot,{},[this,slot](QByteArray script,QString error) {
            changing_ = false;
            if (!error.isEmpty() || !script.startsWith("0014") ||
                !social::hexField(QString::fromLatin1(script),44)) return;
            QSettings settings(selectionFile(),QSettings::IniFormat);
            const auto prior = settings.value("selected").toString();
            settings.setValue("selected",slot);
            if (prior!=slot) settings.setValue("active",false);
            settings.sync();
            if (settings.status()!=QSettings::NoError) return;
            selected_ = slot;
            active_ = settings.value("active",false).toBool();
            if (changed) changed();
        });
    }

    void readIdentity(IdentityReply done)
    {
        const auto slot = selected_;
        if (slot.isEmpty()) { done({}, QStringLiteral("No portable Social profile is selected.")); return; }
        run("--profile-script", slot, {}, [this,slot,done](QByteArray value, QString error) {
            const auto script = QString::fromLatin1(value);
            if (!error.isEmpty() || !social::hexField(script,44) || !script.startsWith("0014")) {
                done({}, QStringLiteral("Could not verify the portable profile key.")); return;
            }
            run("--profile-address",slot,{},[this,slot,script,done](QByteArray value,QString error) {
                const auto address = QString::fromLatin1(value);
                if (!error.isEmpty() || slot!=selected_ || !address.startsWith("tpgn") || address.size()>90) {
                    done({},QStringLiteral("Could not verify the portable profile address.")); return;
                }
                done({{"genesis",genesis_},{"script",script},{"address",address}},{});
            });
        });
    }

    void createOrImport(const QByteArray& code, Reply done, bool activate=true)
    {
        if (changing_) { done({},QStringLiteral("A profile change is already in progress.")); return; }
        if (!code.isEmpty() && !QRegularExpression("^PGN-PROFILE-1-[1-9A-HJ-NP-Za-km-z]{1,100}$")
                                    .match(QString::fromLatin1(code)).hasMatch()) {
            done({},QStringLiteral("Enter a valid private profile code.")); return;
        }
        if (!available() || !QDir().mkpath(storage_.path())) {
            done({},QStringLiteral("The protected profile store is unavailable.")); return;
        }
        const auto slot = QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex());
        changing_ = true;
        run(code.isEmpty()?"--profile-create":"--profile-import",slot,
            code.isEmpty()?QByteArray{}:genesis_.toLatin1()+'\n'+code+'\n',
            [this,slot,done,activate](QByteArray script,QString error) {
                changing_ = false;
                if (!error.isEmpty() || !script.startsWith("0014") || !social::hexField(QString::fromLatin1(script),44)) {
                    done({},QStringLiteral("Could not create or import this profile on the current network.")); return;
                }
                QSettings settings(selectionFile(),QSettings::IniFormat);
                settings.setValue("selected",slot);
                settings.setValue("active",activate);
                settings.sync();
                if (settings.status()!=QSettings::NoError) {
                    done({},QStringLiteral("The profile was created, but the selected profile could not be saved.")); return;
                }
                selected_ = slot;
                active_ = activate;
                if(changed)changed();
                done(std::move(script),{});
            });
    }

    // A new code for the same person: a fresh profile that this miner's wallet
    // links in place of the old one, so the old code no longer speaks for it.
    void renew(Reply done)
    {
        createOrImport({}, [genesis=genesis_,done](QByteArray script,QString error) {
            if (error.isEmpty()) {
                QSettings settings;
                settings.setValue(activityRotationKey(genesis,QString::fromLatin1(script)),true);
                settings.sync();
                if (settings.status()!=QSettings::NoError)
                    error = QStringLiteral("The new code was created, but Horizon could not record it for your miner.");
            }
            done(std::move(script),std::move(error));
        }, true);
    }

    void copyCode(Reply done, bool share=false)
    {
        if (!configured()) { done({},QStringLiteral("Create or import a portable profile first.")); return; }
        const auto slot = selected_;
        run("--profile-export",slot,genesis_.toLatin1()+'\n',[this,slot,share,done](QByteArray code,QString error) {
            if (slot!=selected_) { done({},QStringLiteral("The portable profile changed.")); return; }
            if (share && !active_ && error.isEmpty() && code.startsWith("PGN-PROFILE-1-")) {
                QSettings settings(selectionFile(),QSettings::IniFormat);
                settings.setValue("active",true);
                settings.sync();
                if (settings.status()!=QSettings::NoError) {
                    done({},QStringLiteral("Could not activate this portable profile."));
                    return;
                }
                active_=true;
                if(changed)changed();
            }
            done(std::move(code),std::move(error));
        });
    }

    void sign(const social::Identity& identity, const QString& address, QByteArray message, Reply done)
    {
        const auto invalid = social::signingRequestError({genesis_,identity.subject,address},message);
        if (!configured() || identity.genesis!=genesis_ || !invalid.isEmpty()) {
            done({},QStringLiteral("The Social signing request does not match the selected profile.")); return;
        }
        run("--profile-sign-social",selected_,identity.subject.toLatin1()+'\n'+genesis_.toLatin1()+'\n'+message.toHex()+'\n',
            std::move(done));
    }

    void signName(const social::Identity& identity, const QByteArray& certificate, Reply done)
    {
        if (!configured() || identity.genesis!=genesis_ || certificate.isEmpty() || certificate.size()>24576 ||
            certificate.contains('\n') || certificate.contains('\r')) {
            done({},QStringLiteral("The name consent does not match the selected profile.")); return;
        }
        run("--profile-sign-name",selected_,genesis_.toLatin1()+"\nsocial\n"+certificate+'\n',std::move(done));
    }

    void signBinding(const social::Identity& identity, const QByteArray& certificate, Reply done)
    {
        if (binding().isEmpty() || identity.genesis!=genesis_ || certificate.isEmpty() || certificate.size()>24576 ||
            certificate.contains('\n') || certificate.contains('\r')) {
            done({},QStringLiteral("The activity consent does not match the selected profile."));
            return;
        }
        run("--profile-sign-binding",selected_,genesis_.toLatin1()+"\nsocial\n"+certificate+'\n',std::move(done));
    }

private:
    QString genesis_;
    QDir storage_;
    QString signer_;
    QString selected_;
    bool changing_{};
    bool active_{};

    static bool validSlot(const QString& slot) { return social::hexField(slot,32); }
    QString legacySelectionKey() const { return "social/portable-profile/" + genesis_; }
    QString selectionFile() const { return storage_.filePath("selection.ini"); }
    QString vault(const QString& slot) const
    {
#ifdef Q_OS_WIN
        return storage_.filePath(slot + ".dpapi");
#else
        return storage_.filePath(slot + ".secret-ref");
#endif
    }

    void run(QString command, const QString& slot, QByteArray input, Reply done)
    {
        if (!available() || !validSlot(slot)) { done({},QStringLiteral("Protected profile provider unavailable.")); return; }
        auto* process = new QProcess(this);
        process->setStandardErrorFile(QProcess::nullDevice());
        const auto finish = [process,done](QByteArray output,QString error) {
            if (process->property("pgn_finished").toBool()) return;
            process->setProperty("pgn_finished",true);
            process->deleteLater();
            done(std::move(output),std::move(error));
        };
        connect(process,&QProcess::started,process,[process,input=std::move(input)]() mutable {
            process->write(input);
            input.fill('\0');
            process->closeWriteChannel();
        });
        connect(process,&QProcess::errorOccurred,process,[finish](QProcess::ProcessError error) {
            if (error==QProcess::FailedToStart) finish({},QStringLiteral("Protected profile provider could not start."));
        });
        connect(process,&QProcess::finished,process,[process,finish](int code,QProcess::ExitStatus exit) {
            auto output = process->readAllStandardOutput();
            if (exit!=QProcess::NormalExit || code!=0 || output.size()>2048) {
                finish({},QStringLiteral("The protected profile operation did not succeed.")); return;
            }
            while (output.endsWith('\n')||output.endsWith('\r')) output.chop(1);
            finish(std::move(output),{});
        });
        QTimer::singleShot(15000,process,[process] { if (process->state()!=QProcess::NotRunning) process->kill(); });
        process->start(signer_,{std::move(command),vault(slot)});
    }
};

} // namespace pgn::app
