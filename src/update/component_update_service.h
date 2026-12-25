#pragma once
#include <QObject>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <functional>
#include <optional>
class QProcess;
class QTimer;

namespace pgn::update {
struct ComponentUpdateDeployment {
    QString helper;
    QJsonObject context;
};
ComponentUpdateDeployment componentUpdateDeployment(const QString& applicationDirectory,bool testnet);
QJsonObject componentUpdateRequest(const ComponentUpdateDeployment&,const QJsonObject& installedSnapshot,
    const QString& applicationDirectory,const QString& mutableDataRoot,const QString& action,const QStringList& selected);
std::optional<int> componentVersionComparison(QString installed,QString available);
bool componentUpdateNeedsRecovery(const QString& genesis);
QString componentUpdateRollbackFingerprint(const QString& genesis);
// Release sequence of the running managed cohort, when retained by its selector.
std::optional<qint64> componentUpdateInstalledSequence(const QString& genesis,const QString& runningDirectory);
// The kept previous version that "Restore previous version" can switch back to:
// its release version (possibly empty), or nothing when no restore is possible.
// The updater verifies the complete kept inventory again before anything stops.
std::optional<QString> componentUpdatePreviousVersion(const QString& genesis,const QString& runningDirectory);
bool validComponentUpdateProgress(const QJsonObject&);
QString componentUpdateFailureMessage(const QString& detail);
// The two failures worth a quiet background retry begin with these words. The status strip
// reads them from here, so rewording a message can never silently stop the retries.
inline constexpr char ComponentUpdateGithubUnavailable[]="GitHub update service is temporarily unavailable";
inline constexpr char ComponentUpdateServerUnreachable[]="Cannot reach the update server";
inline bool componentUpdateGithubUnavailable(const QString& message){return message.startsWith(QLatin1String(ComponentUpdateGithubUnavailable));}
inline bool componentUpdateServerUnreachable(const QString& message){return message.startsWith(QLatin1String(ComponentUpdateServerUnreachable));}
QJsonArray componentUpdateDiagnosticHistory(const QString& genesis={});
QJsonObject currentUpdateActivation(const QString& applicationRoot,const QString& mutableDataRoot);
class DetachedComponentInstall {
public:
    DetachedComponentInstall()=default;
    ~DetachedComponentInstall();
    DetachedComponentInstall(const DetachedComponentInstall&)=delete;
    DetachedComponentInstall& operator=(const DetachedComponentInstall&)=delete;
    DetachedComponentInstall(DetachedComponentInstall&&)noexcept;
    DetachedComponentInstall& operator=(DetachedComponentInstall&&)noexcept;
    QString resultPath;
    // True once the helper process is known to have ended. False while it may
    // still run, and for an install that was never started.
    bool hasExited() const;
private:
    void closeProcess() noexcept;
    void* process_{};             // Windows: the helper's process handle.
    qint64 processId_{};          // Other systems: the helper's PID from startDetached.
    QByteArray processStartTime_; // Linux: its start time, so a reused PID is not taken for it.
    friend DetachedComponentInstall startDetachedComponentInstall(const ComponentUpdateDeployment&,const QJsonObject&);
};
DetachedComponentInstall startDetachedComponentInstall(const ComponentUpdateDeployment&,const QJsonObject& request);
QJsonObject readDetachedComponentInstallResult(const QString& resultPath);

// The first start of a program holds the thread that asks for it while the antivirus reads it: 0.1 to 0.2 s on a calm
// computer, seconds on a busy one; the next ones take 5 ms. Called away from the window's thread before the first check:
// the helper is started once with nothing to do, says so and ends. Once per program and per Horizon.
void warmComponentUpdateHelper(const ComponentUpdateDeployment&);

// One bounded helper at a time. This class never controls a mining process or
// interprets downloaded data as a command. Installed helper identity is checked
// before launch; the helper performs TUF verification itself.
class ComponentUpdateService final : public QObject {
public:
    explicit ComponentUpdateService(ComponentUpdateDeployment,QObject* parent=nullptr);
    ~ComponentUpdateService() override;
    bool start(const QJsonObject& request);
    void cancel();
    bool busy() const;
    std::function<void(const QString&)> onStatus;
    std::function<void(const QJsonObject&)> onResult;
    std::function<void(const QString&)> onError;
    std::function<void(const QJsonObject&)> onProgress;
private:
    void complete();
    void releaseSchedulingSlot();
    ComponentUpdateDeployment deployment_;
    QProcess* process_{};
    QTimer* timer_{};
    QByteArray output_,errors_,progressBuffer_;
    QString action_;
    QString diagnosticOperation_;
    QHash<QString, QPair<qint64, qint64>> downloadHighWater_;
    QMetaObject::Connection startedConnection_;
    bool settled_{true},cancelled_{},oversized_{},timedOut_{};
};
}
