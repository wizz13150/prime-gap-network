// AZM2/AZM3. Two synthetic identities, two GPU intents and a real role selector.
// The restart request and the mining command both terminate in inert counters.
#include "app/horizon_user_paths.h"
#include "app/horizon_corpus.h"
#include "app/horizon_local_worker_profile.h"
#include "social/social_configured_mining_identity.h"
#include "ui/horizon_role_selector.h"
#include "ui/horizon_tray.h"
#include "ui/mining_worker_close_attempt.h"
#include "ui/mining_update_abort_resume.h"
#include "ui/public_profile_button.h"
#include "ui/wallet_core_view.h"
#include "update/mining_update_resume.h"
#include "update/mining_requested_marker.h"
#include <QApplication>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QSettings>
#include <QElapsedTimer>
#include <iostream>
#include <stdexcept>

namespace pgn::diagnostics { void recordEvent(QString,QJsonObject){} }
namespace pgn::ui {
struct NetworkWorkView : QObject {
    QString last;
    void setMiningIdentity(QString,QString address){last=address;}
};
void readWalletPublicNameIdentity(QWidget*,std::function<void(QJsonObject,QString)>){throw std::logic_error("unexpected Core identity lookup");}
}

namespace {
using namespace pgn;
using Role=app::HorizonRole;
// This scenario always has the synthetic local identity before and after restart.
bool fixtureIdentityPresent(const QString& path)
{
#ifdef Q_OS_WIN
    const auto name = QStringLiteral("work-key.dpapi");
#else
    const auto name = QStringLiteral("work-key.secret-ref");
#endif
    return path == QDir::current().filePath(name);
}
const QString genesis(64,'a');
const QString miner="tpgn1"+QString(34,'z');
const QString core="tpgn1"+QString(34,'y');
const QString small="GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa";
const QString large="GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb";
/* RESTART */
};

QJsonObject identity(const QString& root,Role role){
    const auto installedGenesis=genesis;
    const bool useLocalCore=app::horizonRoleUsesLocalCore(role),testnetMode=true,goldOnlyTestnet=true;
    const auto lightState=root,applicationDirectory=root;
    QWidget window;
    auto* toolsButton=ui::createPublicProfileButton(&window);
    auto* canvas=&window;
    struct NoPortable { void prepareExisting(){throw std::logic_error("unexpected portable profile");} };
    NoPortable *portableProfile=nullptr;
    auto ownMiningAddress=std::make_shared<std::function<void(QString)>>();
    QString socialAddress;
    *ownMiningAddress=[&](QString value){socialAddress=value;};
    ui::NetworkWorkView work;
    auto* networkWork=&work;
    /* ATTACH */
    /* DETECT */
    int count=0;
    ui::WalletAccountRequest protectedWallet=[&](QString method,QJsonArray args,auto done){
        if(method!="miningIdentity"||!args.isEmpty())throw std::logic_error("unexpected method for the synthetic identity");
        ++count;
        done(miner,{});
    };
    /* STARTUP */
    /* NAME */
    struct Display {
        QString node,mining;
        void ensureNodeName(QString address){node=address;}
        void ensureMiningName(QString address){mining=address;}
        void ensureNative(QString){}
    } display;
    Display *screen=&display,*none=nullptr;
    auto displayConnection=&screen,accessConnection=&none;
    struct Connection {
        struct Session { QString genesis; };
        Session identity()const{return {genesis};}
    } session;
    Connection* current=&session;
    auto socialConnection=&current;
    const QString binding="fixture",wanted="fixture|";
    const auto socialBinding=&wanted;
    const auto nodeName=std::make_shared<QPair<QString,QString>>(binding,core);
    const auto nodeNameReading=std::make_shared<bool>(false);
    QWidget* inspectWallet=nullptr;
    auto sync=[&]{ /* DISPLAY */ };
    if(useLocalCore)sync();
    auto* field=toolsButton->findChild<QPlainTextEdit*>("pgn-public-audit-address");
    if(!field)throw std::logic_error("no profile address field");
    return {{"role",app::horizonRoleLabel(role)},{"profile",field->toPlainText()},
            {"work",work.last},{"social",socialAddress},{"provider",bool(protectedNameWallet())},
            {"mining",display.mining},{"node",display.node},{"asked",count}};
}

struct Worker {
    int starts=0;
    bool running()const{return starts>0;}
    bool start(){++starts;return true;}
    void requestStop(){throw std::logic_error("unexpected worker stop");}
};

int probe(const QString& mode){
    const auto installedGenesis=genesis;
    const auto root=QDir::currentPath();
    const auto data=app::mutableDataRoot(root);
    if(!data.startsWith(root+"/")||!QDir().mkpath(data))return 2;
    const auto path=app::horizonRoleFile(data);
    if(!app::saveHorizonRole(path,mode=="full"?Role::FullNode:Role::LightMiner))return 4;
    const auto startupRole=app::readHorizonRole(true,path);
    const auto before=identity(root,startupRole.role);
    auto roleTransition=std::make_shared<app::HorizonRoleTransition>(startupRole.role,path);
    QWidget window;
    window.setProperty("pgn_update_genesis",installedGenesis);
    window.setProperty("pgn_update_data_root",data);
    window.setProperty("pgn_worker_close_epoch",1);
    auto* roleNotice=new QLabel(&window);
    std::optional<HorizonRestart> restart;
    auto closeOwned=[&]{
        const auto epoch=window.property("pgn_worker_close_epoch").toULongLong();
        /* COMMIT */
        if(!finish())throw std::logic_error("could not commit the staged role");
    };
    auto pendingUpdateResume=std::make_shared<QJsonArray>();
    auto* canvas=&window;
    // A previous ON for the larger GPU must yield to the more recent OFF.
    pendingUpdateResume->append(QJsonObject{{"kind","gpu"},{"device",large}});
    canvas->setProperty("pgn_update_gpu_intents",QJsonObject{
        {small,QJsonObject{{"wanted",mode!="off"}}},{large,QJsonObject{{"wanted",false}}}});
    struct EmptyFleet {QJsonArray updateResumeChoices(){return {};}} empty;
    auto* cpuFleet=&empty;
    std::function<QJsonArray()> captureMiningUpdate;
    /* CAPTURE */
    auto* chooser=new ui::HorizonRoleSelector(startupRole, /* SWITCH */ ,roleNotice,&window);
    window.show();
    auto* toggle=chooser->findChild<QCheckBox*>("pgn-startup-role-switch");
    if(!toggle)return 5;
    toggle->click();
    QApplication::processEvents();
    auto* button=window.findChild<QAbstractButton*>(mode=="cancel"?"pgn-startup-role-cancel":"pgn-startup-role-restart");
    if(!button)return 6;
    button->click();
    QApplication::processEvents();
    const auto next=app::readHorizonRole(true,path);
    const auto after=identity(root,next.role);
    const auto startupArguments=restart?restart->arguments:QStringList{};
    const auto state=data;
    pendingUpdateResume=std::make_shared<QJsonArray>();
    canvas->setProperty("pgn_update_gpu_intents",QJsonObject{});
    /* RESTORE */
    const auto restored=*pendingUpdateResume;
    const auto replay=update::takeMiningUpdateResume(data,installedGenesis,true);
    const QJsonObject value{{"devices",QJsonArray{
        QJsonObject{{"id",large},{"implementation_architecture",120},{"memory_total_bytes","34359738368"}},
        QJsonObject{{"id",small},{"implementation_architecture",86},{"memory_total_bytes","8589934592"}}}}};
    QString profileGpu;
    QProcessEnvironment environment;
    // One card mining through the main worker: no card has a worker of its own here.
    const bool cardWorkersLive=false;
    struct NoCardWorkers {QString rememberedAttached(){return {};}bool running(const QString&){return false;}} noCardWorkers;
    auto* cardWorkers=&noCardWorkers;
    Worker backend;
    auto* lightWorker=&backend;
    const int profileArchitecture=0;
    /* PICK */
    struct Device {QString deviceId;} adapter{profileGpu};
    auto* device=&adapter;
    QElapsedTimer clock,run;
    clock.start();
    auto* resumeWindow=&clock;
    auto* switchRun=&run;
    auto switchTo=std::make_shared<QString>(),switchFrom=std::make_shared<QString>();
    auto switchStarted=std::make_shared<bool>(false);
    QJsonArray commands;
    const auto recordMiningRequested=[&](const char*){commands.append(device->deviceId);};
    /* REQUEST */
    for(int sample=0;sample<2;++sample){
        /* MATCH */
        if(!switchTo->isEmpty())throw std::logic_error("unexpected manual device switch");
        /* ON */
    }
    const QJsonObject out{{"before",before},{"after",after},{"switch",bool(restart)},
        {"flags",startupArguments.count("--resume-mining")},{"restored",restored},{"replay",replay},
        {"starts",backend.starts},{"commands",commands},{"pending",*pendingUpdateResume}};
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    return 0;
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("ModeSwitch");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 1;
    try {
        return probe(QString::fromLatin1(argv[1]));
    } catch (const std::exception& error) {
        std::cerr << "mode fixture: " << error.what() << '\n';
        return 1;
    }
}
