// C29, D33. The actual primary tabs and chat with an inert directory and outbox.
#include "ui/social_view.h"
#include "social/social_drafts.h"
#include "ui/render/horizon_notification_dot.h"
#include "ui/render/primary_tab_light.h"
#include "ui/render/mining_status_button.h"
#include "ui/render/horizon_tab_icons.h"
#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QJsonArray>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QSettings>
#include <QThreadPool>
#include <iostream>

namespace {
using namespace pgn::social;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

QJsonArray rect(QWidget* w){return {w->x(),w->y(),w->width(),w->height()};}
QJsonArray tabs(){
    /* TABS */
    topBox->addStretch();
    top->resize(1360,43);
    top->show();
    QApplication::processEvents();
    QJsonArray rows;
    auto read=[&]{
        QApplication::processEvents();
        const auto before=rect(pgn);
        pgn->setChecked(false);
        socialButton->setChecked(true);
        pgn::ui::showNotification(socialButton,socialNotification,2,"Chat","messages");
        QApplication::processEvents();
        const auto image=[&]{
            const qreal factor=socialButton->devicePixelRatioF();
            QImage pixels(socialButton->size()*factor,QImage::Format_ARGB32_Premultiplied);
            require(!pixels.isNull(),"Social tab image unavailable");
            pixels.setDevicePixelRatio(factor);
            pixels.fill(Qt::transparent);
            socialButton->render(&pixels);
            return pixels;
        };
        const auto full=image();
        const auto text=socialButton->text();
        socialButton->setText(text.chopped(1));
        const auto shortened=image();
        socialButton->setText(text);
        const auto width=socialButton->fontMetrics().horizontalAdvance(text.section('\n',1));
        rows.append(QJsonObject{{"label",text},{"scale",socialButton->devicePixelRatioF()},
                    {"visibleE",full!=shortened},{"edge",19+17+4+width},{"dot",rect(socialNotification)},
                    {"before",before},{"mining",rect(pgn)},{"wallet",rect(walletButton)},{"social",rect(socialButton)},
                    {"need",pgn->neededWidth()},{"states",pgn->property("miningCardStates").toList().size()}});
        socialButton->setChecked(false);
        pgn->setChecked(true);
    };
    read();
    QVariantList cards;
    for(int i=0;i<8;++i)cards.append(MiningCardState(QString::number(i),"Sample",i%2));
    pgn->present(cards);
    read();
    pgn->present({});
    read();
    delete top;
    return rows;
}

QJsonObject drafts(bool legacy){
    const Identity a{QString(64,'a'),"SYNTHETIC-A"}, b{a.genesis,"SYNTHETIC-B"};
    const auto path=QDir::current().filePath(legacy?"legacy/drafts.json":"new/drafts.json");
    DraftStore store(path);
    Drafts initial;
    if(legacy)initial.sections[0].body="legacy";
    require(store.save(a,initial).isEmpty(),"Seeding the isolated drafts failed");
    Services services;
    bool defer=false;
    QString automatic="one";
    std::function<void()> late;
    QJsonArray outbox;
    services.read=[&](ReadRequest request,Services::Reply done){
        if(request.section!=Section::Chat)return;
        Snapshot s;
        s.identity=request.identity;s.section=request.section;s.authenticated=true;
        s.source="Synthetic directory";s.observedUtc=QDateTime::currentDateTimeUtc();
        s.channel=request.channel.isEmpty()?automatic:request.channel;
        s.channels=QVector<Channel>{{"one","One",{}},{"two","Two",{}}};
        s.chatSend=SendAvailability{true,{}};
        s.chatHistoryGeneration=QString(64,'d');
        if(defer){late=[done,s]{done(s,{});};return;}
        done(s,{});
    };
    services.sendChat=[&](SendRequest request,auto){
        outbox.append(QJsonArray{request.identity==a?"A":request.identity==b?"B":"unknown",request.channel,request.bbcode});
    };
    pgn::ui::SocialView view(path,services);
    view.setIdentity(a);
    view.selectSection(Section::Chat);
    auto* body=dynamic_cast<QPlainTextEdit*>(view.findChild<QObject*>("pgn-social-draft-body-0"));
    auto* rooms=dynamic_cast<QListWidget*>(view.findChild<QObject*>("pgn-social-chat-channels"));
    auto* send=dynamic_cast<QPushButton*>(view.findChild<QObject*>("pgn-social-send-0"));
    require(body&&rooms&&rooms->count()==2&&send,"Missing chat controls");
    auto choose=[&](int row){
        rooms->setCurrentRow(row);
        auto* room=rooms->item(row);
        require(room,"Missing chat room");
        require(QMetaObject::invokeMethod(rooms,"itemClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,room)),"Room click failed");
    };
    QJsonObject stages;
    const auto record=[&](QString label){
        stages.insert(label,QJsonArray{rooms->currentRow(),body->toPlainText(),send->isEnabled()});
    };
    record("initial");
    body->clear();
    body->setPlainText("A first");
    choose(1);
    record("second");
    body->setPlainText("A second");
    defer=true;
    choose(0);
    require(bool(late),"No delayed reply");
    defer=false;
    automatic="two";
    view.setIdentity(b);
    record("newOwner");
    body->setPlainText("B second");
    record("beforeLate");
    late();
    record("afterLate");
    send->click();
    view.setIdentity(a);
    record("restoredSecond");
    choose(0);
    record("restoredFirst");
    send->click();
    stages.insert("outbox",outbox);
    Drafts saved;
    require(store.load(a,saved).isEmpty(),"Cannot reload saved drafts");
    stages.insert("savedSecond",saved.chats.value("two"));
    return stages;
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("PrimaryAndChat");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    if(app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    try{
        require(argc<=2,"One social view required");
        const auto section=argc==2?QString::fromLatin1(argv[1]):QStringLiteral("all");
        QJsonObject out;
        if(section=="all"||section=="tabs")out.insert("tabs",tabs());
        if(section=="all"||section=="drafts"){
            out.insert("new",drafts(false));
            out.insert("legacy",drafts(true));
        }
        require(!out.isEmpty(),"Unknown social view");
        QThreadPool::globalInstance()->waitForDone();
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 3;}
}
