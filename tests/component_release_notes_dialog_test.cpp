#include "ui/component_versions_dialog.h"
#include "update/update_paths.h"
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <iostream>
#include <iterator>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc==1&&QFileInfo(QString::fromLocal8Bit(argv[0])).completeBaseName()=="horizon-updater") {
        const std::string input{std::istreambuf_iterator<char>(std::cin),{}};
        const auto request=QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
        if(request.value("action")!="release_notes"||request.value("release_sequence")!=166)return 3;
        QThread::msleep(700);
        std::cout<<R"({"schema":"PGN_RELEASE_NOTES_VIEW_V1","publisher_authenticated":false,"release_version":"148","sequence":166,"release_notes":[]})";
        return 0;
    }
    QApplication app(argc, argv);
    if (argc < 2 || app.platformName() != "offscreen") return 2;
    int checks = 0;
    const auto require = [&](bool pass, const char* message) {
        ++checks;
        if (!pass) throw std::runtime_error(message);
    };
    const auto wait = [](int milliseconds) {
        QEventLoop loop;
        QTimer::singleShot(milliseconds,&loop,&QEventLoop::quit);
        loop.exec();
    };
    const auto key = [](QWidget* widget, int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                        const QString& text = {}) {
        QKeyEvent press(QEvent::KeyPress,code,modifiers,text);
        QApplication::sendEvent(widget,&press);
        QKeyEvent release(QEvent::KeyRelease,code,modifiers,text);
        QApplication::sendEvent(widget,&release);
    };
    const auto capture = [&](QWidget& window, const QString& name) {
        if (argc < 3) return;
        app.processEvents();
        const auto image = window.grab();
        const QString path = QString::fromLocal8Bit(argv[2]);
        require(QDir().mkpath(path)&&image.save(QDir(path).filePath(name + ".png")),"Save capture");
        std::cout << name.toStdString() << " " << image.width() << "x" << image.height() << '\n';
    };

    QFile notesFile(QString::fromLocal8Bit(argv[1]));
    require(notesFile.open(QIODevice::ReadOnly),"Read publication fixture");
    const auto history = QJsonDocument::fromJson(notesFile.readAll()).array();
    require(history.size() >= 7,"Expected the publication releases");
    const QJsonObject notes{{"schema","PGN_RELEASE_NOTES_VIEW_V1"},{"publisher_authenticated",true},
                            {"release_version","148"},{"sequence",166},{"release_notes",history}};
    QJsonArray local, remote;
    for (const QString id : {"ui","core","gpu","cpu"}) {
        local.append(QJsonObject{{"id",id},{"version","1.0"},{"state","matched_local_manifest"}});
        remote.append(QJsonObject{{"id",id},{"version",id=="ui"?"1.1":"1.0"},{"compressed_bytes",12300000},
                                  {"state","matched_local_manifest"}});
    }
    const QJsonObject catalog{{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
                              {"release_version","148"},{"sequence",166},{"components",remote},
                              {"bundle_download_bytes",80400000}};
    QTemporaryDir fixture;
    require(fixture.isValid(),"Create isolated helper fixture");
    qputenv("PGN_HORIZON_HOME",fixture.path().toUtf8());
    pgn::ui::ComponentVersionsContext context;
    context.testnet = true;
    context.fetchOnOpen = false;
    context.genesisHash = QString(64,'7');
    context.manifestPath = fixture.filePath("components.json");
    const auto helperName=QStringLiteral("UpdateRuntime/horizon-updater")
#ifdef Q_OS_WIN
        +".exe"
#endif
        ;
    require(QDir().mkpath(fixture.filePath("UpdateRuntime"))&&
            QFile::copy(app.applicationFilePath(),fixture.filePath(helperName)),"Copy inert updater for the loading state");
    QFile helper(fixture.filePath(helperName));
    require(helper.open(QIODevice::ReadOnly),"Read inert updater fingerprint");
    const auto helperHash=QString::fromLatin1(QCryptographicHash::hash(helper.readAll(),QCryptographicHash::Sha256).toHex());
    helper.close();
    QFile deployment(fixture.filePath("UpdateRuntime/deployment.json"));
    require(deployment.open(QIODevice::WriteOnly),"Create inert updater deployment");
    const auto descriptor=QJsonDocument(QJsonObject{{"schema","PGN_UPDATE_DEPLOYMENT_V1"},{"network","testnet"},
        {"genesis_hash",context.genesisHash},{"helper",helperName},{"sha256",helperHash}}).toJson();
    require(deployment.write(descriptor)==descriptor.size(),"Write inert updater deployment");
    deployment.close();
    pgn::ui::ComponentVersionsDialog dialog(context);
    dialog.show();
    wait(100);
    dialog.presentLocal({{"manifest_state","valid"},{"release_version","144"},{"sequence",162},{"components",local}});
    dialog.presentPublished(catalog);
    auto* whatsNew = dialog.findChild<QPushButton*>("pgn-components-whats-new");
    auto* installed = dialog.findChild<QPushButton*>("pgn-components-installed-notes");
    auto* download = dialog.findChild<QPushButton*>("pgn-components-prepare");
    auto* search = dialog.findChild<QLineEdit*>("pgn-components-notes-search");
    auto* text = dialog.findChild<QTextBrowser*>("pgn-components-notes-text");
    auto* retry = dialog.findChild<QPushButton*>("pgn-components-notes-retry");
    require(whatsNew&&installed&&download&&search&&text&&retry,"Find stable controls");
    require(installed->isVisible()&&whatsNew->text()=="What's new in 148","The changelog button is always there, beside the offer");
    require(whatsNew->isVisible()&&download->isEnabled(),"Update actions visible before notes load");
    auto wrong = notes;
    wrong["publisher_authenticated"] = false;
    dialog.presentReleaseNotes(wrong);
    whatsNew->setFocus();
    key(whatsNew,Qt::Key_Space);
    QElapsedTimer loading;
    loading.start();
    const auto* outline=retry->findChild<QWidget*>("pgn-loading-outline");
    while(outline&&!outline->isVisible()&&loading.elapsed()<2000)wait(20);
    require(outline&&outline->isVisible(),"Release notes display the loading outline");
    capture(dialog,"notes-loading");
    while(!retry->isEnabled()&&loading.elapsed()<5000)wait(20);
    require(retry->isEnabled(),"Unavailable notes can be retried");
    while(outline->isVisible()&&loading.elapsed()<5000)wait(20);
    require(!outline->isVisible(),"Release-note loading outline settles when the helper answers");
    require(text->isVisible()&&!text->toPlainText().contains("PGN Horizon Beta"),"Unavailable notes do not show unauthenticated text");
    capture(dialog,"notes-unavailable");
    key(search,Qt::Key_Escape);
    require(download->isVisible()&&download->isEnabled(),"Unavailable notes leave download actionable");

    dialog.presentReleaseNotes(notes);
    capture(dialog,"offer-with-notes");
    key(whatsNew,Qt::Key_Space);
    const auto before = text->toPlainText();
    require(text->isVisible()&&text->window()==&dialog&&!download->isVisible(),"Notes are inside the update window");
    qsizetype previous = -1;
    for (const QString release : {"148","147","146","145"}) {
        const auto heading = before.indexOf("PGN Horizon Beta "+release+" · Gold Testnet");
        require(heading>previous,"Display each intervening release newest first");
        previous = heading;
    }
    require(!before.contains("PGN Horizon Beta 144 · Gold Testnet"),"Installed release is excluded from pending notes");
    const auto mb = [](double size) {return QLocale().toString(size,'f',2)+" MB";};
    require(before.contains("Before installing")&&before.contains(mb(80.4))&&before.contains(mb(12.3)),
            "Restart and bundle/component sizes are shown");
    require(!text->openExternalLinks()&&!text->openLinks(),"Release notes do not navigate away");
    capture(dialog,"whats-new");
    text->setFocus();
    key(text,Qt::Key_F,Qt::ControlModifier);
    require(search->hasFocus(),"Ctrl+F focuses release-note search");
    for (QChar letter : QStringLiteral("public name"))
        key(search,letter.toUpper().unicode(),Qt::NoModifier,QString(letter));
    require(text->toPlainText().contains("PGN Horizon Beta 148")&&!text->extraSelections().isEmpty(),"Search filters and highlights matching notes");
    capture(dialog,"notes-search");
    search->setText("zz-no-publication-matches");
    require(text->toPlainText().contains("No release notes match"),"Empty search result is explained");
    search->clear();
    text->setFocus();
    key(text,Qt::Key_A,Qt::ControlModifier);
    key(text,Qt::Key_C,Qt::ControlModifier);
    require(app.clipboard()->text().contains("PGN Horizon Beta 148"),"Keyboard copies note text");
    key(text,Qt::Key_Escape);
    require(whatsNew->hasFocus()&&download->isVisible(),"Escape returns focus to What's new");

    // No update server, no recognised installation (a private build): the notes of the running version are still there.
    const auto running = history.at(0).toObject().value("version").toString();
    pgn::ui::ComponentVersionsDialog portable(context);
    portable.show();
    auto* changelog = portable.findChild<QPushButton*>("pgn-components-installed-notes");
    require(changelog->isVisible(),"The changelog waits for nothing");
    portable.presentLocal({{"manifest_state","invalid"},{"components",local}});
    require(changelog->isVisible()&&!portable.findChild<QPushButton*>("pgn-components-whats-new")->isVisible(),"No offer, and the changelog stays");
    capture(portable,"overview-without-offer");
    changelog->click();
    const auto portableText=portable.findChild<QTextBrowser*>("pgn-components-notes-text")->toPlainText();
    require(portableText.indexOf("PGN Horizon Beta "+running)>=0&&portableText.indexOf("PGN Horizon Beta "+running)<portableText.indexOf("PGN Horizon Beta 145")
            &&!portable.findChild<QPushButton*>("pgn-components-notes-retry")->isVisible(),"The running version comes first, then the ones before it");
    capture(portable,"changelog");
    portable.close();

    const auto store = pgn::update::updateStateDirectory(context.genesisHash)+"/installation";
    const auto active = store+"/cohorts/"+QString(20,'b');
    const auto previousCohort = store+"/cohorts/"+QString(20,'a');
    require(QDir().mkpath(active)&&QDir().mkpath(previousCohort),"Create managed cohort fixture");
    const auto write = [&](const QString& name, const QJsonObject& value) {
        QFile file(name);
        const auto bytes = QJsonDocument(value).toJson();
        require(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size(),"Write managed cohort fixture");
        return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    };
    const auto makeManifest = [](const QString& version) {
        return QJsonObject{{"schema","PGN_COMPONENT_MANIFEST_V1"},{"release_version",version},
                           {"network","testnet"},{"published",true},{"components",QJsonArray{}}};
    };
    context.manifestPath = active+"/components.json";
    const auto activeHash = write(context.manifestPath,makeManifest("148"));
    const auto previousHash = write(previousCohort+"/components.json",makeManifest("144"));
    const auto selection = [&](const QString& cohort, const QString& hash, int sequence) {
        return QJsonObject{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},
                           {"genesis_hash",context.genesisHash},{"cohort",cohort},
                           {"inventory_sha256",hash},{"sequence",sequence}};
    };
    auto activeSelection = selection(active,activeHash,166);
    activeSelection.insert("previous",selection(previousCohort,previousHash,162));
    write(store+"/current.json",activeSelection);
    pgn::ui::ComponentVersionsDialog reopened(context);
    reopened.show();
    reopened.presentLocal(pgn::ui::inspectLocalComponentVersions(context,pgn::ui::ComponentInventory::Manifest));
    reopened.presentReleaseNotes(notes);
    auto* installedAfter = reopened.findChild<QPushButton*>("pgn-components-installed-notes");
    require(installedAfter&&installedAfter->isVisible(),"Installed notes appear after reopening without a fresh catalogue");
    installedAfter->click();
    const auto after = reopened.findChild<QTextBrowser*>("pgn-components-notes-text")->toPlainText();
    require(after.contains("PGN Horizon Beta "+running)&&!after.contains("Before installing"),"The changelog of what is installed");
    capture(reopened,"installed-notes");
    std::cout << "PASS " << checks << " release note checks; four releases, keyboard, copy, unavailable and installed history\n";
}
