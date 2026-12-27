#pragma once
#include "update/component_update_service.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <functional>
#include <optional>
#include <vector>
class QCloseEvent;class QResizeEvent;class QScrollArea;class QLabel;class QPushButton;class QTableWidget;class QTimer;class QProgressBar;class QLineEdit;class QTextBrowser;class QVBoxLayout;
namespace pgn::ui {
struct ComponentVersionsContext {
 QMap<QString,QString> codeRoots;
 QMap<QString,QString> primaryPrograms;
 QString manifestPath,applicationRoot,mutableDataRoot,genesisHash,coreProfilePath;
 bool testnet{},fetchOnOpen{true};
 QByteArray profileIdentity;
};
ComponentVersionsContext walletComponentVersionsContext(const QString& productRoot,const QString& runtimeDirectory,bool testnet);
ComponentVersionsContext refreshComponentVersionsContext(ComponentVersionsContext);
QByteArray componentProfileIdentity(const ComponentVersionsContext&);
enum class ComponentInventory { Files, Manifest };
QJsonObject inspectLocalComponentVersions(const ComponentVersionsContext&,ComponentInventory mode=ComponentInventory::Files);
QJsonObject inspectInstalledPackageComponentVersions(const ComponentVersionsContext&,ComponentInventory mode=ComponentInventory::Files);
class ComponentVersionsDialog final:public QDialog {
public:
 explicit ComponentVersionsDialog(ComponentVersionsContext,QWidget* parent=nullptr);
 ~ComponentVersionsDialog()override;
 void reject()override;
 void refreshLocal();
 void refreshPublished();
 // Every step of the buttons in their order, without a click: check, download, verify, restart and install.
 void installAll();
 bool installing()const{return installStep_!=InstallStep::None||busy_||localBusy_||installStarted_;}
 QString statusText()const;
 void presentLocal(const QJsonObject&);
 void presentPublished(const QJsonObject&,const QString& status={});
 void presentReleaseNotes(const QJsonObject&);
 void presentProgress(const QJsonObject&);
 void presentUpdateFailure(const QString&);
 std::function<void(const QJsonObject&)> onLocalSnapshot;
 std::function<void(const QJsonObject&)> onPublishedCatalog;
 std::function<void(const QString&)> onPublishedFailure;
 // Questions to the user; tests replace them. Empty: a message box asks.
 std::function<bool(const QString&)> confirmRestore;
 std::function<bool()> confirmKeepDownloading;
protected:
 void closeEvent(QCloseEvent*)override;
 void resizeEvent(QResizeEvent*)override;
private:
 friend struct ComponentVersionsDialogTest;
 void setStatus(const QString&);
 void updateStatusExtent();
 void arrangeColumns();
 void fitContentHeight();
 void followDetachedInstall(pgn::update::DetachedComponentInstall,bool recovering);
 void followInstallAll();
 void updateRows();void prepareSelected();void installPrepared();void setBusy(bool);void updateRecovery();
 bool selectable()const;
 QStringList selected()const;QJsonObject request(const QString&,const QStringList&)const;
 // Runs next once the update service exists. The first time, the update
 // helper (up to 64 MiB) is verified on a worker thread while the dialog
 // stays responsive; next is not run if that verification fails.
 void withUpdateService(std::function<void()> next);
 void createService(pgn::update::ComponentUpdateDeployment);
 void buildNotesPage(QVBoxLayout*);
 void updateNotesControls();
 void openNotes(bool installed);
 void closeNotes();
 void fetchNotes();
 void prefetchOfferedNotes();
 void startNotesRequest(const QString&,qint64);
 void renderNotes();
 void presentNotesFailure();
 void updateProgressSteps(const QString& stage={});
 struct PreparedDeployment {pgn::update::ComponentUpdateDeployment deployment;QString error;};
 QPointer<QFutureWatcher<PreparedDeployment>> serviceWatcher_;
 std::vector<std::function<void()>> serviceWaiters_;
 ComponentVersionsContext context_;QLabel* localSummary_{};QLabel* status_{};QScrollArea* statusViewport_{};QTableWidget* components_{};
 QProgressBar* progress_{};
 QLabel* progressSteps_{};
 QPushButton *refresh_{},*selectAll_{},*prepare_{},*install_{},*cancel_{},*restore_{};
 std::optional<QString> previousVersion_;
 bool downloading_{};
 enum class InstallStep { None, Asked, Checking, Preparing } installStep_{};
 bool keepDownloadInBackground();
 void restorePrevious();
 pgn::update::ComponentUpdateService* service_{};pgn::update::ComponentUpdateDeployment deployment_;
 QJsonObject localSnapshot_,published_,preparedRequest_;QTimer* resultPoll_{};
 QWidget *overviewPage_{},*notesPage_{};
 QLabel *versionHeading_{},*notesHeading_{},*notesState_{},*downloadTotal_{};
 QPushButton *whatsNew_{},*installedNotes_{},*notesBack_{},*notesRetry_{};
 QLineEdit* notesSearch_{};
 QTextBrowser* notesText_{};
 pgn::update::ComponentUpdateService* notesService_{};
 pgn::update::ComponentUpdateDeployment notesDeployment_;
 QPointer<QFutureWatcher<PreparedDeployment>> notesDeploymentWatcher_;
 QMap<QString,QJsonArray> notesByRelease_;
 QJsonObject notesOffer_;
 QString notesRelease_,notesFrom_,notesInFlight_,notesError_;
 qint64 notesSequence_{};
 bool notesInstalled_{};
 int overviewHeight_{};
 QByteArray inventoryProfileIdentity_,preparedProfileIdentity_;
 pgn::update::DetachedComponentInstall detachedInstall_;
 QElapsedTimer installerExitObserved_;
 // Backstop for an installer whose exit cannot be observed: after this long
 // without a final result the dialog stops waiting. An installation restarts
 // Horizon well before it; tests shorten it.
 QElapsedTimer installerStarted_;
 qint64 installerResultDeadlineMs_{2*60*60*1000};
 bool localBusy_{},busy_{},closing_{},installStarted_{},publishedFresh_{},recoveryNeeded_{};
 QPointer<QFutureWatcher<QJsonObject>> preparationInventory_;
 void startPreparation(const QStringList& selected);
 bool offerCoreRepair(const QString& error);
 bool coreRepairOffered_{};
 void invalidatePreparedUpdate();
};
}
