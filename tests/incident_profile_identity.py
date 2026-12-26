"""C11/C23. Exercise real first-run and delayed mining identity UI paths in a private Qt process."""
from functools import lru_cache
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
TESTS = HERE
sys.path.insert(0, str(TESTS))
import incident_native as native


def section(text, first, stop):
    start = text.index(first)
    return text[start:text.index(stop, start)]


def source(main):
    # Reuse the repository's in-memory Light gateway, never a service, signing
    # device or wallet. Derive the observed label from the submitted packet.
    gateway = (TESTS / "light_public_name_test.cpp").read_text(encoding="utf-8")
    stub = section(gateway, "static int checks", "static void age(")
    stub = stub.replace('state = "linked";',
                        'display = social::nameOpeningLabel(packet.statement, opening); state = "linked";')
    binding = section(main, "const auto attachAuditIdentity=[", "pgn::ui::WalletAccountRequest protectedWallet;")
    detection = section(main, "const auto protectedWalletSeen=", "if(goldOnlyTestnet){\n   auto* wallet=")
    begin = main.index("if(testnetMode", main.index("else if(goldOnlyTestnet)pgn::app::bindLightSocial("))
    startup = main[begin:main.index('if(testnetMode){\n  const auto exporter=', begin)]
    return (CPP.replace("/* GATEWAY */", stub).replace("/* ATTACH */", binding)
            .replace("/* DETECT */", detection).replace("/* STARTUP */", startup))


def run(main=None, headers=None):
    if main is None:
        main = (native.ROOT / 'src/app/main.cpp').read_text(encoding='utf-8')
    base = HERE if HERE != TESTS else None
    with tempfile.TemporaryDirectory(dir=base) as tmp:
        folder = Path(tmp).resolve()
        src = folder / 'profile.cpp'
        src.write_text(source(main), encoding='utf-8')
        for filename, content in (headers or {}).items():
            path = folder / filename
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding='utf-8')
        if shutil.disk_usage(folder).free <= 1024**3:
            raise RuntimeError("Insufficient free space for the Qt probe")
        exe, env = native.build(src, folder, includes=(folder,))
        env.update(HOME=str(folder), USERPROFILE=str(folder), APPDATA=str(folder),
                   LOCALAPPDATA=str(folder), XDG_CONFIG_HOME=str(folder), XDG_DATA_HOME=str(folder),
                   XDG_CACHE_HOME=str(folder), PGN_HORIZON_HOME=str(folder))
        def execute(mode):
            return json.loads(subprocess.check_output([exe, mode], cwd=folder, env=env, timeout=30))
        result = execute('first')
        result.update(execute('reopened'))
        return result


@lru_cache(maxsize=1)
def readings():
    return run()


CPP = r"""
#include "ui/first_run_overlay.h"
#include "ui/public_profile_button.h"
#include "ui/horizon_tray.h"
#include "app/horizon_user_paths.h"
#include "app/horizon_light_public_name.h"
#include "app/horizon_local_worker_profile.h"
#include "social/social_configured_mining_identity.h"
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>
#include <QApplication>
#include <iostream>
#include <memory>
#include <optional>

using namespace pgn;
/* GATEWAY */

namespace pgn::ui {
struct NetworkWorkView : QObject {
    QString last;
    void setMiningIdentity(QString,QString address){last=address;}
};
}

static const QString active="tpgn1"+QString(34,'z');
static const QString retired="tpgn1"+QString(34,'y');
static const QString label="OrioleTest";
static void store(const QString& path,const QJsonObject& object) {
    QFile f(path);
    need(f.open(QIODevice::NewOnly|QIODevice::WriteOnly),"isolated file");
    auto data=QJsonDocument(object).toJson();
    need(f.write(data)==data.size(),"fixture bytes");
}

static QJsonObject delayed(const QString& mode) {
    QTemporaryDir tmp;
    need(tmp.isValid(),"private state");
    const auto root=tmp.path(),lightState=root,applicationDirectory=root;
    const auto runtime=pgn::app::mutableDataRoot(root)+"/testnet/ui-runtime";
    need(runtime.startsWith(root+"/")&&QDir().mkpath(runtime),"temporary data root");
    const bool testnetMode=true,goldOnlyTestnet=!mode.startsWith("legacy");
    const QString installedGenesis(64,'a');
    if(mode.contains("Cache"))
        store(runtime+"/mining-address.json",{{"genesis",installedGenesis},{"address",retired}});
    if(mode.contains("Worker"))
        store(runtime+"/worker-stream.json",{{"miner_address",retired},{"local",mode!="legacyRemoteWorker"},
              {"program",pgn::app::localEngineHost(applicationDirectory)},
              {"network_arguments",QJsonArray{"--network","--state-root",root,"--miner",retired,"--genesis",installedGenesis}}});
    const auto available=[&]{
        // A zero-byte presence marker, never read. No private key or account.
#ifdef Q_OS_WIN
        QFile f(lightState+"/work-key.dpapi");
#else
        QFile f(lightState+"/work-key.secret-ref");
#endif
        need(f.open(QIODevice::WriteOnly|QIODevice::NewOnly),"test marker");
    };
    if(mode.startsWith("ready"))available();
    QWidget window;
    auto* toolsButton=ui::createPublicProfileButton(&window);
    auto* canvas=&window;
    struct NoPortable { void prepareExisting(){std::abort();} };
    NoPortable *portableProfile=nullptr;
    auto ownMiningAddress=std::make_shared<std::function<void(QString)>>();
    QString socialAddress;
    *ownMiningAddress=[&](QString value){socialAddress=value;};
    ui::NetworkWorkView work;
    auto* networkWork=&work;
    /* ATTACH */
    /* DETECT */
    int count=0;
    using Reply=std::function<void(QJsonValue,QString)>;
    std::function<void(QString,QJsonArray,Reply)> protectedWallet=
        [&](QString method,QJsonArray args,Reply done){
            need(method=="miningIdentity"&&args.isEmpty(),"only identity reads");
            if(++count<6)done({},"temporarily busy");
            else if(count==6)done("not an address",{});
            else done(active,{});
        };
    /* STARTUP */
    const auto observed=[&]{return toolsButton->property("pgn_public_audit_address").toString();};
    const auto initial=observed();
    auto* timer=window.findChild<QTimer*>(QString(),Qt::FindDirectChildrenOnly);
    if(mode.startsWith("late"))available();
    int interval0=timer?timer->interval():0;
    while(timer&&timer->isActive()&&count<6){
        const auto previous=count;
        QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection);
        if(count==previous)break;
    }
    const auto failed=observed();
    int interval6=timer?timer->interval():0;
    for(int i=0;i<3&&timer&&timer->isActive();++i)
        QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection);
    auto* field=toolsButton->findChild<QPlainTextEdit*>("pgn-public-audit-address");
    need(field,"address display");
    return {{"before",initial},{"failed",failed},{"asked",count},{"interval",interval0},
            {"after_six",interval6},{"stopped",!timer||!timer->isActive()},
            {"all_active",observed()==active&&field->toPlainText()==active&&socialAddress==active&&work.last==active},
            {"legacy_preserved",observed()==retired&&socialAddress==retired&&work.last==retired}};
}

static void isolate(const QString& scenario){
    QCoreApplication::setApplicationName(scenario);
    QSettings s;
    need(QFileInfo(s.fileName()).absoluteFilePath().startsWith(QDir::currentPath()+"/"),"private settings");
}

static QJsonObject first(const QString& scenario) {
    isolate(scenario);
    ui::FirstRunContext ctx;
    ctx.animations=false;
    ctx.findings.home=QDir::currentPath();
    ctx.defaultCorpusFolder=ctx.findings.home+"/corpus";
    ui::FirstRunCard card(ctx,nullptr);
    auto *field=card.findChild<QLineEdit*>("pgn-first-run-name");
    auto *publish=card.findChild<QCheckBox*>("pgn-first-run-publish");
    need(field&&publish,"welcome controls");
    field->setText(label);
    const bool initial=publish->isChecked();
    if(scenario!="automatic"){
        if(!publish->isChecked())publish->click();
        publish->click();
        if(scenario=="accepted")publish->click();
        field->clear();
        field->setText(label);
    }
    const auto answers=card.answers();
    QSettings s;
    const auto applied=app::applyFirstRun(answers,s,QDir::currentPath()+"/"+scenario+".json");
    need(applied.nameSaved&&applied.roleSaved,"persisted first run");
    QWidget window;
    auto* button=ui::createPublicProfileButton(&window);
    auto* menu=button->menu();
    menu->popup(QPoint(50,50));
    QCoreApplication::processEvents();
    need(menu->isVisible(),"open profile");
    menu->hide();
    QCoreApplication::processEvents();
    QSettings().sync();
    return {{"automatic",initial},{"choice",answers.publishName},{"agreed",applied.publicationAgreed},
            {"after_close",ui::confirmedSocialProfileName(QSettings())}};
}

static bool projection(const Gateway& g, const social::NameLinkPacket& packet, const QString& subject, int change) {
    using namespace pgn::social;
    // Two new readers, each with a fresh in-memory resolver and no saved labels.
    const Identity observer{g.genesis,subject};
    const auto anchor=g.blockAt(g.height);
    const auto network=change==1?QString(64,'f'):g.genesis;
    PublicDisplayRpc rpc=[&](QString method,QJsonArray args,auto done){
        if(method=="getblockhash"){
            need(args==QJsonArray{g.height},"exact height");
            done(change==2?QString(64,'f'):anchor,{});return;
        }
        need(method=="getsocialdisplaylinks","display-only call");
        const bool ranking=args.size()==2;
        // The chat also asks for the reader's own name.
        need(args.first().toArray()==(ranking?QJsonArray{packet.operatorId}:QJsonArray{subject,packet.socialScript}),"stable subject");
        if(ranking)need(args.last()==anchor,"exact tip");
        QJsonObject row{{"operator_id",packet.operatorId},{"display_name",g.display}};
        if(!ranking){
            row.insert("social_script",packet.socialScript);
            row.insert("operator_script",packet.nativeScript);
            row.insert("certificate_id",packet.id);
            row.insert("state","linked");
            row.insert("complete",true);
        }
        const auto schema=ranking?"PGN_SOCIAL_CURRENT_OPERATOR_NAMES_1":"PGN_SOCIAL_CURRENT_DISPLAY_1";
        done(QJsonObject{{"schema",schema},{"genesis",network},{"bestblockhash",anchor},
             {"height",g.height},{"current_display_only",true},{"permissions_granted",false},
             {"results",QJsonArray{row}}},{});
    };
    NativeDisplayResolver reader(rpc,observer);
    Snapshot chat; chat.identity=observer;chat.section=Section::Chat;chat.entries.resize(1);
    chat.entries[0].authorId=packet.socialScript;
    chat.entries[0].author="fallback";
    QString author,ranking;
    int reads=0;
    reader.decorate(chat,[&](Snapshot page,QString){author=page.entries[0].author;++reads;});
    reader.readOperatorNames(LeaderboardPeriod{anchor,g.height,{},0},{packet.operatorId},
        [&](QHash<QString,QString> names,QString){ranking=names.value(packet.operatorId);++reads;});
    return reads==2&&(change?(author=="fallback"&&ranking.isEmpty())
                            :(author.startsWith(label+QStringLiteral(" · "))&&ranking==label));
}

static QJsonObject reopened(const QString& scenario) {
    isolate(scenario);
    QWidget window;
    auto* button=ui::createPublicProfileButton(&window);
    auto* save=button->findChild<QPushButton*>("pgn-public-profile-save");
    auto* field=button->findChild<QLineEdit*>("pgn-public-profile-name");
    need(field&&save&&field->text()==label,"same local draft");
    const auto before=ui::confirmedSocialProfileName(QSettings());
    Gateway g;
    g.address=active;
    g.display={};
    const auto recovery=QDir::currentPath()+"/"+scenario+"-link.json";
    const auto notify=[&](auto& publisher){publisher->ensure(ui::confirmedSocialProfileName(QSettings()));};
    bool foreignRefused=false;
    if(scenario=="accepted") {
        g.foreignWallet=true;
        auto stale=g.publisher(recovery);
        notify(stale);spin(20);
        foreignRefused=!g.submits&&!g.walletSignatures;
        g.foreignWallet=false;
        g.legacy=true;
        auto offline=g.publisher(recovery);
        notify(offline);spin(50);
        need(g.submits==0,"offline start");
        g.legacy=false;
    }
    auto peer=g.publisher(recovery);
    notify(peer);
    spin(100);
    const int firstCount=g.submits;
    if(scenario=="declined"){
        need(g.walletSignatures==0||firstCount>0,"declined name never signed");
        save->click();
        notify(peer);spin(100);
    }
    if(scenario=="accepted"){
        field->setText("AnotherTest");
        save->click();
        auto *question=button->findChild<QMessageBox*>("pgn-public-profile-confirm");
        need(question,"second name requires a choice");
        question->reject();
        QCoreApplication::processEvents();
        notify(peer);spin(20);
    }
    social::NameLinkPacket packet;
    const bool bound=g.submits==1&&social::decodeNameLinkPacket(g.submitted,g.genesis,packet).isEmpty()
        &&packet.socialScript==g.social&&packet.nativeScript==g.wallet
        &&packet.operatorId==social::linkHash(QByteArray::fromHex(g.wallet.toLatin1()));
    QJsonArray projections;
    if(bound&&scenario=="accepted")
        for(QChar c:{QChar('c'),QChar('d')})
            for(int change:{0,1,2})projections.append(projection(g,packet,"0014"+QString(40,c),change));
    return {{"projection",projections},{"foreign_refused",foreignRefused},
            {"before",before},{"first",firstCount},{"submits",g.submits},{"signed",g.walletSignatures},
            {"confirmed",ui::confirmedSocialProfileName(QSettings())},{"bound",bound},{"observed",g.display}};
}

int main(int argc,char** argv){
    QApplication application(argc,argv);
    need(argc==2&&QDir::currentPath()==QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")),
         "private working directory");
    QCoreApplication::setOrganizationName("IsolatedPGN");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,QDir::currentPath());
    QJsonObject out;
    bool initial=QString::fromLocal8Bit(argv[1])=="first";
    if(initial){
        isolate("identity");
        for(const QString mode:{"late","ready","readyCache","lateWorker","legacyCache","legacyWorker","legacyRemoteWorker"})
            out[mode]=delayed(mode);
    }
    for(const QString scenario:{"automatic","declined","accepted"})
        out[scenario+(initial?"First":"Restart")]=initial?first(scenario):reopened(scenario);
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<"\n";
}
"""
