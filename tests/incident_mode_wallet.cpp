// AZM1. Only a text fixture stands in for the bundle. No executable can be launched.
#include "wallet/core_runtime.h"
#include <QApplication>
#include <QJsonDocument>
#include <QThreadPool>
#include <QTemporaryDir>
#include <QWizard>
#include <QElapsedTimer>
#include <QThread>
#include <QSettings>
#include <QFile>
#include <QUuid>
#include <iostream>

namespace {
int calls=0;
QJsonObject published;
void observeLaunch(pgn::wallet::CoreRuntime* runtime){
    ++calls;
    QFile profile(runtime->runtimeDirectory()+"/wallet-core.json");
    if(!profile.open(QIODevice::ReadOnly))return;
    published=QJsonDocument::fromJson(profile.readAll()).object();
    if(published.value("genesis_hash")!=QString(64,'b')||published.value("wallet")!="PGN")return;
    using State=pgn::wallet::CoreLinkState;
    runtime->onLinkState(State::WarmingUp,"Synthetic startup");
    runtime->onLinkState(State::Ready,"Synthetic verification");
    runtime->onStatus("Synthetic verification");
}
}

/* VIEW */

int main(int argc,char** argv){
 if(argc!=2||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 20;
 QThreadPool::globalInstance()->setMaxThreadCount(1);
 QSettings::setDefaultFormat(QSettings::IniFormat);
 QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
 /* SETUP */
 if(app.platformName()!="offscreen")return 21;
 const auto mode=QString::fromLatin1(argv[1]);
 const auto path=suggested+"/testnet";
 if(mode!="new"){
    if(!QDir().mkpath(path+"/blocks")||!QDir().mkpath(path+"/chainstate")||!QDir().mkpath(path+"/wallets"))return 22;
    QFile keep(path+"/blocks/retain.bin");
    if(!keep.open(QIODevice::WriteOnly)||keep.write("untouched")!=9)return 23;
    keep.close();
 }
 if(mode=="occupied"&&!QDir().mkpath(path+"/wallets/Older"))return 24;
 auto* view=pgn::ui::createWalletCoreView(root,{},true);
 view->show();
 auto* status=view->findChild<QLabel*>("pgn-wallet-management-status");
 auto* button=view->findChild<QPushButton*>("pgn-wallet-create-initial");
 QElapsedTimer clock;
 clock.start();
 while(!calls&&clock.elapsed()<8000){
     app.processEvents();
     if(status&&button&&button->isEnabled()&&status->text().contains("existing",Qt::CaseInsensitive))break;
     QThread::msleep(5);
 }
 app.processEvents();
 QFile keep(path+"/blocks/retain.bin");
 const bool retained=keep.open(QIODevice::ReadOnly)&&keep.readAll()=="untouched";
 const QJsonObject result{{"launch",calls},{"state",view->property("pgn_core_link_state").toString()},
    {"ready",view->property("pgn_core_first_ready").toBool()},
    {"published",QFileInfo::exists(configuration+"/wallet-core.json")},
    {"suggested",published.value("data_directory")==suggested},
    {"wallet",published.value("wallet")},{"create",published.value("create_wallet")},
    {"setup",view->property("pgn_wallet_setup_required").toBool()},
    {"wizard",view->findChildren<QWizard*>().size()},
    {"reason",status?status->text():QString{}},{"retained",retained},
    {"older",QFileInfo::exists(path+"/wallets/Older")}};
 delete view;
 QThreadPool::globalInstance()->waitForDone();
 std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<'\n';
}
