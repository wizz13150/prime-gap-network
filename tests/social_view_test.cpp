#include <QElapsedTimer>
#include <QThread>
#include <functional>
#include "ui/social_view.h"
#include "ui/social_leaderboard_table.h"
#include "social_news_checks.h"
#include "ui/social_channel_delegate.h"
#include "ui/social_merit_page.h"
#include "ui/calm_motion.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/render/horizon_primary_navigation.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QBuffer>
#include <cmath>
#include <QComboBox>
#include <QFile>
#include <QFontInfo>
#include <QJsonDocument>
#include <QHeaderView>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QStackedWidget>
#include <QScrollArea>
#include <QSettings>
#include <iostream>
#include <stdexcept>
#include "social_v4_checks.h"
#include "social_chat_checks.h"
#include "social_leaderboard_utc_checks.h"
#include "social_public_names_checks.h"
#include "social_owner_names_checks.h"
#include "social_chat_scroll_checks.h"
#include "social/social_numbers.h"
#include <QClipboard>
using namespace pgn;
static int checks=0;
static void check(bool condition,const char* message){++checks;if(!condition)throw std::runtime_error(message);}
template<class T>static T* find(QWidget& view,const QString& name){auto* p=view.findChild<T*>(name);check(p,"Missing social control");return p;}
static social::Identity A(){return {QString(64,'a'),"SYNTHETIC-ACCOUNT-A"};}
static social::Identity B(){return {QString(64,'a'),"SYNTHETIC-ACCOUNT-B"};}
static social::Identity C(){return {QString(64,'b'),"SYNTHETIC-ACCOUNT-A"};}
static social::Snapshot snapshot(const social::ReadRequest& request){
    social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;
    s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE — NOT NETWORK DATA";s.observedUtc=QDateTime::currentDateTimeUtc();return s;
}
static social::Entry entry(QString id,QString title,int age=0,QString category={}){
    return {id,"<b>Synthetic author</b>",title,"Synthetic text <script>literal only</script>",QDateTime::currentDateTimeUtc().addSecs(-age),category,{},{}};
}
static social::Provenance provenance(){return {A().genesis,"SYNTHETIC TEST FIXTURE — NOT NETWORK DATA",QDateTime::currentDateTimeUtc(),true};}
static QVector<social::Miner> miners(){
    QVector<social::Miner> values;
    for(const auto& id:QStringList{"missing","zero","large","adjacent"}){
        social::Miner m;m.id=id;m.name=id=="missing"?"Synthetic unavailable":id=="zero"?"Synthetic explicit zero":"Synthetic homonym";
        m.socialMemberId="canonical-"+id;
        if(id!="missing"){
            m.validatedSearchPositions={id=="zero"?QString("0"):id=="large"?QString("9007199254740993"):QString("9007199254740992"),provenance()};
            m.ticketsReported={QString("12"),provenance()};m.ticketsValidated={QString("9"),provenance()};
            m.validatedAudits={QString("7"),provenance()};m.lastActivityHeight={QString("16640"),provenance()};
        }
        values.append(m);
    }
    return values;
}
static void key(QWidget* view,int code){QKeyEvent e(QEvent::KeyPress,code,Qt::NoModifier);QApplication::sendEvent(view,&e);QKeyEvent up(QEvent::KeyRelease,code,Qt::NoModifier);QApplication::sendEvent(view,&up);}
static void fullyVisible(QWidget& root,QWidget* widget,const char* why){
    QApplication::processEvents();const QRect rect(widget->mapTo(&root,QPoint(0,0)),widget->size());
    check(widget->isVisible()&&!widget->visibleRegion().isEmpty()&&root.rect().contains(rect),why);
}
static social::AccessSnapshot reviewAccess(const social::Identity& identity){
    social::AccessSnapshot a;a.identity=identity;a.authenticated=true;a.community="synthetic-review-community";a.revision="synthetic-revision-1";a.source="SYNTHETIC REVIEW ONLY";a.observedUtc=QDateTime::currentDateTimeUtc();a.moderatorRoleId="preview-moderator";
    a.roles={{"preview-moderator","Moderators",10,{"VIEW_CHANNEL","SEND_MESSAGES","MANAGE_ROLES","MANAGE_MESSAGES","KICK_MEMBERS","BAN_MEMBERS"},false},{"preview-member","Members",0,{"VIEW_CHANNEL","SEND_MESSAGES"},false}};
    a.permissionCatalog={"VIEW_CHANNEL","SEND_MESSAGES","MANAGE_ROLES","MANAGE_MESSAGES","KICK_MEMBERS","BAN_MEMBERS"};a.grantablePermissions={"VIEW_CHANNEL","SEND_MESSAGES"};
    a.members={{"review-mod-a","Review mod A",{"preview-moderator"}},{"review-mod-b","Review mod B",{"preview-moderator"}},{"review-mod-c","Review mod C",{"preview-moderator"}},{"review-a","Review author A",{"preview-member"}},{"review-b","Review author B",{"preview-member"}},{"review-c","Review author C",{"preview-member"}}};
    a.session.identity=identity;a.session.state=social::AuthState::Verified;a.session.reference="SYNTHETIC-SESSION-NOT-A-TOKEN";a.session.verificationRef="SYNTHETIC-ASSERTION-NOT-CRYPTOGRAPHIC-PROOF";a.session.revocationRevision="preview-1";a.session.expiresUtc=QDateTime::currentDateTimeUtc().addSecs(300);
    a.session.devices={{"synthetic-device","Review device · synthetic",false}};a.session.device="synthetic-device";
    return a;
}

static social::Snapshot previewData(const social::ReadRequest& request){
    auto s=snapshot(request);s.source="Review fixtures";s.access=reviewAccess(request.identity);
    if(request.section==social::Section::Chat){
        s.channel=request.channel.isEmpty()?"preview-general":request.channel;
        s.channels=QVector<social::Channel>{{"preview-general","general","Network discussion"},{"preview-mining","mining","Mining discussions"},{"preview-research","research","Research notes"},{"preview-support","support","Support questions"}};
        s.participants=QVector<social::Participant>{{"review-mod-a","Review mod A",{},{"preview-moderator"}},{"review-mod-b","Review mod B",{},{"preview-moderator"}},{"review-mod-c","Review mod C",{},{"preview-moderator"}},{"review-a","Review author A",{},{"preview-member"}},{"review-b","Review author B",{},{"preview-member"}},{"review-c","Review author C",{},{"preview-member"}}};
        const QStringList messages{
            "Welcome. This channel keeps the discussion tied to the selected network.",
            "Can we include the exact observation window when we discuss a miner's activity?",
            "Yes. The source and observation time matter as much as the displayed count.",
            "I am preparing a short note about reading an audit receipt.\nIt separates the reported observation from a verified result.",
            "Please include the ticket reference in this channel so the discussion keeps its context.",
            "The draft is saved locally. I will review the wording before sharing it.",
            "A missing metric should remain [b]unavailable[/b]. It should not be presented as zero.",
            "[quote]A missing metric should remain unavailable.[/quote]That distinction matters when a snapshot is partial.",
            "The research topic now contains the method and the questions still open.",
            "Thanks. Let's keep the exact references with the next network snapshot."
        };
        for(int i=0;i<messages.size();++i){auto e=entry(QString("chat-%1").arg(i),{},(messages.size()-i)*150);e.author=i%2?"Review author B":"Review author A";e.body=messages[i];s.entries.append(e);}
    }else if(request.section==social::Section::Miners){
        s.miners=miners();
    }
    for(auto& e:s.entries){e.authorId=e.author.endsWith(" B")?"review-b":"review-a";e.bbcode=true;}

    return s;
}
static void checkMeritThreads(QApplication& app,const QString& path){
    QStringList rooms;
    const auto now=QDateTime::currentSecsSinceEpoch();
    const QString miner="0014"+QString(40,'a');
    QImage fixture(96,96,QImage::Format_RGB32);
    fixture.fill(QColor("#c67953"));
    QByteArray jpeg;
    QBuffer image(&jpeg);
    check(image.open(QIODevice::WriteOnly)&&fixture.save(&image,"JPEG"),"No synthetic Gold portrait");
    const auto faces=std::make_shared<const QHash<QString,social::Face>>(QHash<QString,social::Face>{{miner,{now*1000,jpeg}}});
    social::Services service;
    service.read=[&](const social::ReadRequest& request,auto done){
        auto data=snapshot(request);
        if(request.section==social::Section::Chat){
            rooms.append(request.channel);
            data.channel=request.channel.isEmpty()?QStringLiteral("global"):request.channel;
            data.channels=QVector<social::Channel>{{"global","general","Conversation"},{"records-golds","merit-records","Chain records",0,"On the chain"}};
            data.entries={entry("network-message",{})};
            data.faces=faces;
        }
        done(data,{});
    };
    const auto today=social::leaderboardWindowStart(social::Window::Day,now);
    auto gold=[today,miner](int height,double merit,double best){
        social::ChainGold row;
        row.height=height;row.block=QString(64,height==1?'a':height==2?'b':'c');row.time=today;
        row.owner=miner;row.merit=merit;row.best=best;row.gap=1500;row.judged=true;
        return row;
    };
    QSettings().setValue("social/meritRecordsExpanded",true);
    ui::SocialView view(path,service);
    view.resize(1050,680);
    view.show();view.setIdentity(A());view.refresh();
    app.processEvents();
    auto* rail=find<QListWidget>(view,"pgn-social-chat-channels");
    check(rail->count()==5,"Records must keep one network room and three local threads");
    auto* parent=rail->item(1);
    auto* day=rail->item(4);
    auto* overview=find<QWidget>(view,"pgn-social-merit-overview");
    auto* title=find<QLabel>(view,"pgn-social-global-channel");
    const auto activate=[&](QListWidgetItem* item){rail->setCurrentItem(item);rail->itemActivated(item);app.processEvents();};
    QVector<social::ChainGold> canonical{gold(1,30,-1),gold(2,31,30)};
    auto* page=static_cast<ui::SocialMeritPage*>(find<QWidget>(view,"pgn-social-merit-page"));
    activate(day);
    check(!find<QAbstractScrollArea>(view,"pgn-social-merit-history")->isVisible(),"Unread blocks tell no history");
    view.setChainGolds(canonical);
    check(!page->moving(),"The first reading of the blocks sets nothing in motion");
    check(day->data(ui::ChannelUnreadRole).toInt()==0,"First index read must not create unread records");
    activate(parent);
    check(overview->isVisible(),"Activating the parent shows the three holders");
    const auto before=rooms.size();
    find<QPushButton>(view,"pgn-social-merit-open-2")->click();
    check(rail->currentItem()==day&&title->text().endsWith("Today")&&!overview->isVisible(),"Parent button opens the Today thread");
    const auto* bounds=find<QLabel>(view,"pgn-social-merit-interval");
    auto* history=find<QAbstractScrollArea>(view,"pgn-social-merit-history");
    auto* messages=find<QListWidget>(view,"pgn-social-list-0");
    check(history->isVisible()&&history->accessibleName().endsWith("2")&&!messages->isVisible(),"The thread tells its records on the page, not in the message list");
    check(day->data(ui::ChannelRecordMeritRole).toDouble()==31,"The rail tells the best merit of the day");
    check(bounds->isVisible()&&!bounds->text().isEmpty(),"The day's UTC boundaries are visible in local time");
    check(rooms.size()==before,"A local thread must not issue another room read");
    canonical<<gold(3,32,31);
    view.setChainGolds(canonical);
    check(day->data(ui::ChannelUnreadRole).toInt()==0&&rail->item(2)->data(ui::ChannelUnreadRole).toInt()==1,
          "A fresh record is read in the open thread only");
    check(page->moving()==!ui::calmMotion(),"A record that falls under the eyes of the reader is shown falling");
    check(history->accessibleName().endsWith("3"),"A fallen record joins the history of the open thread");
    auto* search=find<QLineEdit>(view,"pgn-social-search-0");
    search->setText("32.00");app.processEvents();
    check(history->accessibleName().endsWith("1"),"The search box filters the records");
    search->clear();app.processEvents();
    canonical.removeLast();
    view.setChainGolds(canonical);
    check(rail->item(2)->data(ui::ChannelUnreadRole).toInt()==0,"A reorganisation clears orphan unread records");
    rail->setFocus();
    key(rail,Qt::Key_Left);app.processEvents();
    check(day->isHidden()&&overview->isVisible()&&!QSettings().value("social/meritRecordsExpanded").toBool(),
          "Left arrow collapses records, selects the parent and stores the choice");
    key(rail,Qt::Key_Right);app.processEvents();
    check(!day->isHidden(),"Right arrow expands the record threads");
    const auto capture=qEnvironmentVariable("PGN_SOL12_CAPTURES");
    if(!capture.isEmpty()){
        check(QDir().mkpath(capture),"Could not create the capture directory");
        check(view.grab().save(capture+"/merit-overview.png"),"Could not capture records overview");
        activate(day);
        check(view.grab().save(capture+"/merit-today.png"),"Could not capture Today");
    }
}
int main(int argc,char** argv){
 try{
    if(qEnvironmentVariableIsEmpty("PGN_SOCIAL_NATIVE_TEST")&&!test::prepareOffscreen())return 2;QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));
    QTemporaryDir temp;check(temp.isValid(),"No temporary draft directory");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path()+"/settings");
    if(app.arguments().contains("--news")){
        test::newscheck::rules();
        test::newscheck::transport(temp.path()+"/transport");
        test::newscheck::widgets(app,temp.path()+"/widgets");
        return 0;
    }
    checkMeritThreads(app,temp.path()+"/merit/drafts.json");
    test::v4::run(app,temp.path()+"/v4-contract");
    test::chat::run(temp.path()+"/send-contract/drafts.json");
    test::utc::run(app,temp.path()+"/utc-contract/drafts.json");
    test::utc::runWarmPeriods(temp.path()+"/utc-cache/drafts.json");
    test::utc::runStartupCache(temp.path()+"/ranking-startup");
    test::names::run(app,temp.path()+"/names-contract/outbox.json");
    test::owners::run(app,temp.path()+"/owners-named");
    social::DraftStore store(temp.path()+"/store/drafts.json");social::Drafts d,loaded;
    d.sections[0].body=QString::fromUtf8("Unicode café 🌌");check(store.save(A(),d).isEmpty()&&store.load(A(),loaded).isEmpty()&&loaded.sections[0].body==d.sections[0].body,"Unicode round-trip failed");
    check(store.path(A())!=store.path(B())&&store.path(A())!=store.path(C()),"Draft identity/genesis collision");
    check(store.load(B(),loaded).isEmpty()&&loaded.sections[0].body.isEmpty(),"Cross-identity draft leaked");
    d.sections[0].body=QString(4001,'x');check(!store.save(A(),d).isEmpty()&&store.load(A(),loaded).isEmpty()&&loaded.sections[0].body.startsWith("Unicode"),"Invalid save replaced complete draft");
    social::Drafts escaped;for(int i=0;i<3;++i)escaped.sections[i].body=QString(social::draftLimit(i),QChar(1));
    for(int i=0;i<8;++i)escaped.replies.insert(QString("topic-%1").arg(i),QString(4000,QChar(1)));
    social::DraftStore escapedStore(temp.path()+"/escaped/drafts.json");
    check(escapedStore.save(A(),escaped).isEmpty()&&escapedStore.load(A(),loaded).isEmpty()&&loaded.replies.size()==8,"Escaped JSON exceeds its own reload limit");
    escaped.replies.insert("ninth","no");check(!escapedStore.save(A(),escaped).isEmpty(),"Reply draft limit missing");
    {
        ui::SocialView local(temp.path()+"/local/drafts.json");local.resize(1280,677);local.show();app.processEvents();
        auto* tabs=find<QTabWidget>(local,"pgn-social-sections");
        check(tabs->widget(0)->findChildren<QScrollArea*>().isEmpty()&&tabs->widget(3)->findChildren<QScrollArea*>().isEmpty(),"Chat and Leaderboard have no whole-page scroll area");
        check(tabs->count()==6&&tabs->isTabVisible(0)&&tabs->isTabVisible(3)&&tabs->isTabVisible(4)&&!tabs->isTabVisible(1)&&!tabs->isTabVisible(2)&&!tabs->isTabVisible(5),"Chat, Leaderboard and Links stay visible and News requires a verified role");
        check(tabs->tabText(0)=="Chat"&&tabs->tabText(3)=="Leaderboard","Incorrect active subtab names");
        for(const auto hidden:{social::Section::Publications,social::Section::Forum}){local.selectSection(hidden);check(tabs->currentIndex()==0,"selectSection reopened a retired page");}
        for(auto* label:local.findChildren<QLabel*>())check(!label->text().contains("People, ideas")&&!label->text().contains("SOCIAL / COMMUNITY"),"Hero or marketing header remains");
        check(!find<QPlainTextEdit>(local,"pgn-social-draft-body-0")->isEnabled(),"Unscoped draft allowed");
        local.setIdentity(A());auto* body=find<QPlainTextEdit>(local,"pgn-social-draft-body-0");body->setPlainText("Draft A");
        local.setIdentity(B());check(body->toPlainText().isEmpty(),"Identity switch leaked draft");body->setPlainText("Draft B");
        local.setIdentity(C());check(body->toPlainText().isEmpty(),"Genesis switch leaked draft");body->setPlainText("Draft C");
        local.setIdentity(A());check(body->toPlainText()=="Draft A","Scoped draft not restored");
        body->setPlainText(QString(3999,'x')+QString::fromUtf8("🌌"));check(body->toPlainText().size()==3999,"Limit split Unicode surrogate");
        body->setPlainText("Close flush");auto* nav=local.findChild<QFrame*>("horizonNavigation");check(nav&&nav->height()==58,"Navigation diverges from Horizon height");
        const auto buttons=nav->findChildren<QPushButton*>();buttons[0]->setFocus();key(buttons[0],Qt::Key_Right);check(tabs->currentIndex()==3,"Arrow navigation did not skip retired sections");
        buttons[0]->setFocus();key(buttons[0],Qt::Key_Space);key(buttons[0],Qt::Key_Tab);check(QApplication::focusWidget()!=buttons[0],"Hidden tab proxy traps focus");
        body->setFocus();key(body,Qt::Key_Tab);check(QApplication::focusWidget()!=body,"Composer traps Tab");
        fullyVisible(local,find<QPushButton>(local,"pgn-social-send-0"),"Chat Send cut at 1280x720");
        fullyVisible(local,find<QPushButton>(local,"pgn-social-save-0"),"Chat Save cut at 1280x720");
        fullyVisible(local,find<QLabel>(local,"pgn-social-send-reason-0"),"Disabled Send reason cut");
        check(!find<QPushButton>(local,"pgn-social-send-0")->isEnabled(),"Unconnected send enabled");
    }
    social::DraftStore localStore(temp.path()+"/local/drafts.json");check(localStore.load(A(),loaded).isEmpty()&&loaded.sections[0].body=="Close flush","Close lost pending autosave");
    social::DraftStore brokenStore(temp.path()+"/broken/drafts.json");QDir().mkpath(QFileInfo(brokenStore.path(A())).absolutePath());QFile bad(brokenStore.path(A()));
    check(bad.open(QIODevice::WriteOnly),"No corrupt fixture");bad.write("{broken");bad.close();
    {ui::SocialView local(temp.path()+"/broken/drafts.json");local.setIdentity(A());check(!local.saveDrafts(),"Corrupt draft file silently overwritten");}
    // What follows the keys is written by a worker, never by the interface; a save asked for expressly is still written
    // before going on, and an earlier one never lands over it.
    {
        const QString base=temp.path()+"/aside/drafts.json";social::DraftStore asideStore(base);social::Drafts read;
        const auto settle=[&](const std::function<bool()>& done){QElapsedTimer clock;clock.start();while(!done()&&clock.elapsed()<5000){app.processEvents();QThread::msleep(5);}return done();};
        ui::SocialView local(base);local.resize(1280,677);local.show();app.processEvents();local.setIdentity(A());
        auto* body=find<QPlainTextEdit>(local,"pgn-social-draft-body-0");auto* saved=find<QLabel>(local,"pgn-social-save-status-0");
        body->setPlainText("Typed, then left alone");
        check(saved->text().startsWith("Saving locally"),"Typing does not say the draft is being saved");
        check(!QFile::exists(asideStore.path(A())),"Typing wrote the drafts' file at once");
        check(settle([&]{return saved->text().startsWith("Saved locally");}),"A draft typed is never said saved");
        check(asideStore.load(A(),read).isEmpty()&&read.sections[0].body=="Typed, then left alone","A draft typed did not reach the disk by itself");
        // The save of the keys is on its way when the member saves by hand something newer: the newer one stays.
        body->setPlainText("Older");QThread::msleep(520);app.processEvents();
        body->setPlainText("Newer, saved by hand");check(local.saveDrafts(),"Saving by hand failed");
        check(asideStore.load(A(),read).isEmpty()&&read.sections[0].body=="Newer, saved by hand","Saving by hand does not write before going on");
        for(int i=0;i<60;++i){app.processEvents();QThread::msleep(5);}
        check(asideStore.load(A(),read).isEmpty()&&read.sections[0].body=="Newer, saved by hand","An earlier save landed over a later one");
        check(saved->text().startsWith("Saved locally"),"The last save is not the one shown");
    }
    check(bad.open(QIODevice::ReadOnly)&&bad.readAll()=="{broken","Corrupt file not retained");bad.close();

    struct Pending{social::ReadRequest request;social::Services::Reply reply;};QVector<Pending> pending;
    social::Services services{[&](auto request,auto reply){pending.append({request,std::move(reply)});}};
    const auto chatRequest=[&]{
        for(auto turn=pending.crbegin();turn!=pending.crend();++turn)
            if(turn->request.section==social::Section::Chat)return *turn;
        throw std::runtime_error("The fixture has no pending Chat request");
    };
    auto* view=new ui::SocialView(temp.path()+"/remote/drafts.json",services);view->resize(1280,677);view->show();app.processEvents();
    check(pending.isEmpty(),"Network read inferred without identity");view->setIdentity(A());view->refresh();check(pending.size()==1,"Overlapping reads admitted");
    auto invalid=snapshot(chatRequest().request);invalid.authenticated=false;invalid.entries={entry("x",{})};chatRequest().reply(invalid,{});
    check(find<QListWidget>(*view,"pgn-social-list-0")->count()==0&&view->property("pgn_social_state_0")=="error","Unauthenticated content accepted");
    view->refresh();const auto old=chatRequest();view->setIdentity(C());old.reply(snapshot(old.request),{});
    check(find<QListWidget>(*view,"pgn-social-list-0")->count()==0,"Late wrong-genesis response accepted");
    auto* focus=find<QPlainTextEdit>(*view,"pgn-social-draft-body-0");focus->setFocus();app.processEvents();
    auto chat=snapshot(chatRequest().request);chat.entries={entry("new",{},10),entry("old",{},90)};chatRequest().reply(chat,{});
    check(QApplication::focusWidget()==focus,"Arriving content stole composer focus");
    auto* messages=find<QListWidget>(*view,"pgn-social-list-0");check(messages->count()==2&&messages->item(0)->text().contains("<script>literal only</script>"),"Chat is not safe plain text");
    check(!view->findChild<QTextBrowser*>("pgn-social-detail-0"),"Chat has a duplicate reading panel");
    view->setIdentity(A());chatRequest().reply(snapshot(chatRequest().request),{});
    auto validChat=snapshot(chatRequest().request);validChat.entries={entry("kept",{},10)};
    view->refresh();chatRequest().reply(validChat,{});view->refresh();auto duplicate=validChat;duplicate.entries.append(validChat.entries[0]);chatRequest().reply(duplicate,{});
    check(messages->count()==1&&view->property("pgn_social_state_0")=="error","Malformed refresh erased valid chat");
    const int beforeHidden=pending.size();
    for(const auto hidden:{social::Section::Publications,social::Section::Forum})view->selectSection(hidden);
    check(pending.size()==beforeHidden&&find<QTabWidget>(*view,"pgn-social-sections")->currentIndex()==0,"Hidden section started a read");

    view->selectSection(social::Section::Miners);auto data=snapshot(pending.last().request);data.miners=miners();data.miners[2].validatedSearchPositions.provenance.source="<img src='not-loaded'>";pending.last().reply(data,{});
    auto* table=find<QTableWidget>(*view,"pgn-social-miners");
    const QStringList columns{"Miner","Validated positions","Ranges reported","Tickets validated","Audits validated","Last activity · block"};
    check(table->columnCount()==12&&table->isColumnHidden(11),"Legacy Core keeps six metrics plus five tiers; unsupported largest gap stays hidden");for(int i=0;i<columns.size();++i)check(table->horizontalHeaderItem(i)->text()==columns[i],"Wrong leaderboard columns");
    {const ui::MeritTier tiers[]{ui::MeritTier::Gold,ui::MeritTier::Silver,ui::MeritTier::Bronze,ui::MeritTier::NearMiss};
     for(int col=6;col<11;++col){const auto* h=table->horizontalHeaderItem(col);check(!h->icon().isNull()&&!h->data(Qt::AccessibleTextRole).toString().isEmpty()&&!h->toolTip().isEmpty(),"Tier glyph lacks icon/accessibility");for(int row=0;row<table->rowCount();++row)check(table->item(row,col)->text()==QString::fromUtf8("—"),"Tier counter fabricated from absent data");}
     for(int col=7;col<11;++col)check(table->horizontalHeaderItem(col)->icon().pixmap(24,28).toImage()==ui::gapRosetteIcon(tiers[col-7],false).pixmap(24,28).toImage(),"Existing Mining artwork changed");
     check(table->horizontalHeaderItem(6)->toolTip()==QString::fromUtf8("Quadrigantium — merit 40"),"Q lost its approved meaning");}
    check(!table->showGrid(),"Leaderboard still draws a vertical grid");
    for(int row=0;row<table->rowCount();++row)check(table->rowHeight(row)==ui::LeaderboardRowHeight,"Leaderboard rows are not as high as in the mockup Alex chose");
    for(int n=0;n<5;++n)check(table->horizontalHeader()->logicalIndex(n+1)==6+n&&table->columnWidth(6+n)==ui::LeaderboardAwardWidth,"Awards are not of one width immediately after Miner");
    auto* totalButton=find<QPushButton>(*view,"pgn-social-period-total");auto* todayButton=find<QPushButton>(*view,"pgn-social-period-today");
    check(totalButton->isChecked()&&!todayButton->isChecked(),"Initial segmented Total state lost");
    check(table->item(0,0)->data(Qt::UserRole)!=table->item(1,0)->data(Qt::UserRole),"Homonymous display names collapsed canonical identities");
    const auto rowId=[&](int row){return table->item(row,0)->data(Qt::UserRole).toString();};
    // Ranked by validated tickets first (Robert, 23 Dec 2026); the exact volume below stays one click away.
    check(find<QLabel>(*view,"pgn-social-loaded-3")->text().contains("Sorted by Tickets validated (descending)"),"Default ticket ranking is not explicit");
    emit table->horizontalHeader()->sectionClicked(1);
    check(rowId(0)=="large"&&rowId(1)=="adjacent"&&rowId(2)=="zero"&&rowId(3)=="missing","Exact volume sort failed above 2^53 or missing value sorted as zero");
    check(table->item(0,1)->text()==social::leaderboardNumber("9007199254740993")&&table->item(0,1)->text()==table->item(1,1)->text(),"Scientific display fixture does not exercise equal rounded text");
    check(table->item(2,1)->text()=="0"&&table->item(3,1)->text()==QString::fromUtf8("—"),"Absent/explicit zero distinction failed");
    check((table->item(0,1)->textAlignment()&Qt::AlignRight)&&table->item(0,1)->data(Qt::AccessibleDescriptionRole).toString().contains(A().genesis)&&table->item(0,1)->toolTip().contains("9007199254740993"),"Numeric alignment or exact accessible provenance missing");
    check(table->item(0,1)->toolTip().contains("&lt;img")&&!table->item(0,1)->toolTip().contains("<img"),"External tooltip interpreted as rich content");
    check(find<QLabel>(*view,"pgn-social-loaded-3")->text().contains("Sorted by Validated positions (descending)"),"Default volume sort is not explicit");
    auto* sort=find<QHeaderView>(*view,"pgn-social-miner-sort-header");auto* refreshMiners=find<QPushButton>(*view,"pgn-social-refresh-3");refreshMiners->setFocus();key(refreshMiners,Qt::Key_Tab);app.processEvents();check(sort->hasFocus(),"Sort header is not reachable with Tab");key(sort,Qt::Key_Home);key(sort,Qt::Key_Right);key(sort,Qt::Key_Return);
    check(find<QLabel>(*view,"pgn-social-loaded-3")->text().contains("Sorted by Validated positions (ascending)"),"Changed sort order is not explicit");
    check(rowId(0)=="zero"&&rowId(1)=="adjacent"&&rowId(2)=="large"&&rowId(3)=="missing","Keyboard exact-volume sort failed or placed unknown first");
    {const QFontMetrics metrics(app.font());const auto wide=[&](const char* text){return metrics.horizontalAdvance(QString::fromUtf8(text))+1;};const auto keyed=QString::fromUtf8("Rob44444uk · 10df31f4…c46dbf");
     check(ui::SocialNameInRoom(metrics,keyed,wide("Rob44444uk · 10df31f4…c46dbf"))==keyed&&ui::SocialNameInRoom(metrics,keyed,wide("Rob44444uk …6dbf"))==QString::fromUtf8("Rob44444uk …6dbf")
         &&ui::SocialNameInRoom(metrics,keyed,wide("Rob44444uk"))=="Rob44444uk"&&ui::SocialNameInRoom(metrics,keyed,9999,true)=="Rob44444uk"&&ui::SocialNameInRoom(metrics,QString::fromUtf8("Ben · miner"),9999,true)==QString::fromUtf8("Ben · miner"),"A miner's name is cut while its key keeps the room");}
    // Equal counters are ordered by canonical operator identity, never homonym.
    key(sort,Qt::Key_Right);key(sort,Qt::Key_Return);check(rowId(0)=="adjacent"&&rowId(1)=="large"&&rowId(2)=="zero","Counter ties are not ordered by canonical identity");
    for(int col=1;col<6;++col){check(table->item(3,col)->text()==QString::fromUtf8("—"),"Missing metric became a fabricated zero");}
    for(const auto field:{&social::Miner::validatedSearchPositions,&social::Miner::ticketsReported,&social::Miner::ticketsValidated,&social::Miner::validatedAudits,&social::Miner::lastActivityHeight}){
        auto badMetric=data;(badMetric.miners[2].*field).provenance.genesis=C().genesis;check(!social::validate(badMetric,pending.last().request).isEmpty(),"Wrong-genesis value accepted");
        badMetric=data;(badMetric.miners[2].*field).provenance.authenticated=false;check(!social::validate(badMetric,pending.last().request).isEmpty(),"Unauthenticated metric accepted");
    }
    auto* window=find<QComboBox>(*view,"pgn-social-miner-window");check(window->count()==5&&window->itemText(1)==social::windowLabel(social::Window::Day)&&window->currentText()=="Total"&&pending.last().request.window==social::Window::AllTime&&find<QPushButton>(*view,"pgn-social-period-week")->isHidden(),"Legacy Core keeps Total/Today visible and unsupported calendar periods hidden");
    view->refresh();const auto oldPage=pgn::test::utc::rankingRead(pending);view->setIdentity(B());oldPage.reply(data,{});check(table->rowCount()==0,"Late old-identity leaderboard page accepted");
    view->setIdentity(A());auto current=snapshot(pending.last().request);current.miners=miners();pending.last().reply(current,{});
    view->refresh();pgn::test::utc::rankingRead(pending).reply({},"Source unavailable");check(table->rowCount()==4&&view->property("pgn_social_state_3")=="error","Error erased known snapshot");
    view->refresh();pgn::test::utc::rankingRead(pending).reply({},"Core RPC read failed (4): Operation timed out");
    {bool raw=false;for(const auto* label:view->findChildren<QLabel*>())raw|=label->text().contains("RPC")||label->text().contains("timed out");
     check(!raw&&table->rowCount()==4&&view->property("pgn_social_state_3")=="loading","a late node shows its technical error, or empties the ranking");}
    view->refresh();{const auto read=pgn::test::utc::rankingRead(pending);read.reply(snapshot(read.request),{});}check(table->rowCount()==0&&view->property("pgn_social_state_3")=="empty","Empty response confused with offline/error");
    {for(const auto& name:{"pgn-social-toggle-members","pgn-social-refresh-0","pgn-social-send-0"})check(!find<QPushButton>(*view,name)->icon().isNull(),"Chat action lacks its native vector icon");}
    view->setIdentity({});check(table->rowCount()==0&&messages->count()==0&&view->property("pgn_social_state_3")=="offline","Signout did not clear data/state");
    view->setIdentity(A());const auto late=pending.last();delete view;late.reply(snapshot(late.request),{});
    {
        ui::SocialView pages(temp.path()+"/page-refusals/drafts.json",services);pages.setIdentity(A());pages.selectSection(social::Section::Miners);
        auto first=snapshot(pending.last().request);first.miners={miners()[1]};first.nextCursor="page-two";pending.last().reply(first,{});
        auto* table=find<QTableWidget>(pages,"pgn-social-miners");auto* more=find<QPushButton>(pages,"pgn-social-more-3");
        more->click();const auto overlap=pending.last();auto bad=snapshot(overlap.request);bad.miners=first.miners;bad.nextCursor="page-three";overlap.reply(bad,{});
        check(table->rowCount()==1&&pages.property("pgn_social_state_3")=="error","Overlapping page duplicated an operator");
        more->click();const auto loop=pending.last();bad=snapshot(loop.request);bad.nextCursor=loop.request.cursor;loop.reply(bad,{});
        check(table->rowCount()==1&&pages.property("pgn_social_state_3")=="error","Repeated page cursor accepted");
        more->click();const auto next=pending.last();auto good=snapshot(next.request);good.miners={miners()[2]};next.reply(good,{});
        check(table->rowCount()==2,"Valid retry did not append one distinct operator");
        next.reply(first,{});check(table->rowCount()==2,"Duplicate page callback changed loaded rows");
    }
    // A long conversation, as in Discord (Alex, 23 Dec 2026): the screen holds five hundred messages; going back past
    // them lets the newest go, coming down reads them back, and one button returns to the latest messages. Nothing is
    // repeated, nothing is skipped, and new messages never land in the middle of old ones.
    {
        ui::SocialView longChat(temp.path()+"/long/drafts.json",services);longChat.resize(1280,677);longChat.show();app.processEvents();longChat.setIdentity(A());longChat.refresh();
        auto* list=find<QListWidget>(longChat,"pgn-social-list-0");auto* older=find<QPushButton>(longChat,"pgn-social-more-0");
        auto* newer=find<QPushButton>(longChat,"pgn-social-newer-0");auto* pill=find<QPushButton>(longChat,"pgn-social-new-messages");auto* loaded=find<QLabel>(longChat,"pgn-social-loaded-0");
        const auto base=QDateTime::currentDateTimeUtc().addSecs(-400000);const auto name=[](int n){return QString("m%1").arg(n,4,10,QChar('0'));};
        int latest=1500;   // how many messages the conversation has: m0000 … m1499
        // The node of the trial: the latest page, the page before a message, or the page after one.
        const auto serve=[&]{const auto turn=chatRequest();const auto& r=turn.request;auto s=snapshot(r);s.chatHistoryGeneration=QString(64,'e');
            int end=latest,begin=0;
            if(r.newer){begin=r.cursor.mid(1).toInt()+1;end=qMin(latest,begin+r.limit);s.newerRemain=end<latest;}
            else{if(!r.cursor.isEmpty())end=r.cursor.mid(1).toInt();begin=qMax(0,end-r.limit);if(begin>0)s.nextCursor=name(begin);}
            for(int n=begin;n<end;++n){auto e=entry(name(n),{});e.createdUtc=base.addSecs(n*60);e.body=QString("Message %1").arg(n);s.entries.append(e);}
            turn.reply(s,{});for(int n=0;n<4;++n)app.processEvents();};
        // What is on screen: from which message to which, and whether every message between them is there once.
        struct Span{int first{},last{},count{};bool whole()const{return count==last-first+1;}};
        const auto shown=[&]{Span s;s.first=1<<30;s.last=-1;QSet<QString> ids;for(int row=0;row<list->count();++row){const auto id=list->item(row)->data(Qt::UserRole).toString();if(!id.startsWith('m')||ids.contains(id))continue;ids.insert(id);const int n=id.mid(1).toInt();s.first=qMin(s.first,n);s.last=qMax(s.last,n);}s.count=ids.size();return s;};
        const auto back=[&](const char* why){const int before=pending.size();check(older->isEnabled(),why);older->click();check(pending.size()==before+1&&!chatRequest().request.newer&&chatRequest().request.limit==100,why);serve();};
        serve();auto s=shown();check(s.first==1400&&s.last==1499&&s.whole()&&older->isEnabled()&&newer->isHidden()&&pill->isHidden(),"A long conversation does not open on its latest hundred messages");
        for(int n=0;n<4;++n)back("Going back in a conversation stopped before the screen was full");
        s=shown();check(s.first==1000&&s.last==1499&&s.whole()&&newer->isHidden(),"Five hundred messages are not on screen after going back four pages");
        // Past what the screen holds: the hundred before come, the newest hundred go.
        back("Going back stops at what the screen holds");check(chatRequest().request.cursor==name(1000),"Going back does not ask for the page before the oldest message shown");
        s=shown();check(s.first==900&&s.last==1399&&s.whole(),"Going back past five hundred messages repeats, skips, or keeps more than the screen holds");
        check(!newer->isHidden()&&!pill->isHidden()&&pill->text().contains("Latest messages")&&loaded->text().contains("older part"),"Nothing says the reader is far from the latest messages, or offers the way back");
        // The latest messages keep arriving: they never land under old ones.
        latest=1501;longChat.refresh();serve();s=shown();check(s.first==900&&s.last==1399&&s.whole(),"A new message landed in the middle of an old part of the conversation");
        for(int n=0;n<3;++n)back("Going further back stopped");
        s=shown();check(s.first==600&&s.last==1099&&s.whole(),"Going far back repeats or skips messages");
        // Coming down again: the page after the last message shown, a hundred at a time, to the latest one.
        const auto down=[&]{const int before=pending.size();newer->click();check(pending.size()==before+1&&chatRequest().request.newer&&chatRequest().request.cursor==name(shown().last),"Coming down does not ask for the page after the last message shown");serve();};
        down();s=shown();check(s.first==700&&s.last==1199&&s.whole()&&!newer->isHidden(),"Coming down repeats or skips messages");
        down();down();down();s=shown();check(s.first==1000&&s.last==1499&&s.whole()&&!newer->isHidden(),"Coming down stopped before the latest messages");
        down();s=shown();check(s.first==1001&&s.last==1500&&s.whole()&&newer->isHidden()&&!loaded->text().contains("older part"),"Reaching the latest message does not end the reading from far back");
        // From there the conversation lives as usual: the reader, who is not at its very end, is told of a new message.
        latest=1502;longChat.refresh();serve();check(!pill->isHidden()&&pill->text().contains("New messages"),"A new message is not announced after coming back down");
        // The way back in one click, from far.
        pill->click();serve();s=shown();check(s.last==1501&&s.whole()&&pill->isHidden(),"The new-messages button does not bring the latest message");
        for(int n=0;n<6;++n)back("Going back again stopped");
        check(!pill->isHidden()&&pill->text().contains("Latest messages"),"Far back again, the way to the latest messages is not offered");
        const int before=pending.size();pill->click();check(pending.size()==before+1&&chatRequest().request.cursor.isEmpty()&&!chatRequest().request.newer,"The way back does not ask for the latest page");serve();
        s=shown();check(s.first==1402&&s.last==1501&&s.whole()&&newer->isHidden()&&pill->isHidden()&&older->isEnabled(),"Coming back in one click does not show the latest messages alone");
        // A node that no longer holds what follows: the latest page takes the place of what is on screen.
        for(int n=0;n<5;++n)back("Going back a third time stopped");
        newer->click();{const auto turn=chatRequest();auto empty=snapshot(turn.request);empty.chatHistoryGeneration=QString(64,'e');turn.reply(empty,{});}
        for(int n=0;n<6;++n){app.processEvents();QThread::msleep(2);}
        check(chatRequest().request.cursor.isEmpty()&&!chatRequest().request.newer,"A page that cannot be read forward leaves the reader in a hole");serve();
        s=shown();check(s.first==1402&&s.last==1501&&s.whole()&&newer->isHidden(),"After a page that could not be read forward, the latest messages are not shown");
    }
    // An answer to a message that is no longer there: said deleted when an owner removed it, said not loaded when it
    // is only further back, or when someone without the right asked for its removal.
    {
        ui::SocialView answers(temp.path()+"/answers/drafts.json",services);answers.resize(1280,677);answers.show();app.processEvents();answers.setIdentity(A());answers.refresh();
        auto* list=find<QListWidget>(answers,"pgn-social-list-0");const QString owner="0014"+QString(40,'9'),nobody="0014"+QString(40,'8');
        const QString gone(64,'1'),distant(64,'2'),kept(64,'3');
        QVector<social::gov::Event> decisions{{QString(64,'a'),owner,1000,QJsonArray{social::gov::ops::removeMessage(gone)}},{QString(64,'b'),nobody,2000,QJsonArray{social::gov::ops::removeMessage(kept)}}};
        const auto turn=chatRequest();auto s=snapshot(turn.request);s.chatHistoryGeneration=QString(64,'d');s.governance=std::make_shared<const social::gov::State>(social::gov::resolve(decisions,{owner}));
        auto one=entry("r1",{});one.parents={gone};one.body="Agreed";auto two=entry("r2",{},1);two.parents={distant};two.body="Same here";auto three=entry("r3",{},2);three.parents={kept};three.body="Me too";
        s.entries={one,two,three};turn.reply(s,{});for(int n=0;n<4;++n)app.processEvents();
        QHash<QString,QString> said;for(int row=0;row<list->count();++row){const auto shown=ui::SocialMessageDelegate::row(list->model()->index(row,0));if(shown.replyMissing)said.insert(shown.id,shown.replyExcerpt);}
        check(said.size()==3&&said.value("r1")=="Original message was deleted","An answer to a message an owner deleted does not say so");
        check(said.value("r2").isEmpty()&&said.value("r3").isEmpty(),"An answer to a message that is only further back, or that someone without the right wanted removed, is said to answer a deleted message");
    }
    {
        ui::SocialView paged(temp.path()+"/paged/drafts.json",services);paged.setIdentity(A());paged.selectSection(social::Section::Miners);
        int count=0;
        for(int page=0;page<6;++page){const auto req=pending.last().request;const int amount=page==0?95:page==5?5:100;
            check(req.limit==(page==5?5:100),"Remaining capacity not carried into bounded request");
            auto response=snapshot(req);for(int n=0;n<amount;++n){auto m=miners()[1];m.id=QString("page-miner-%1").arg(count++);response.miners.append(m);}response.nextCursor=QString("cursor-%1").arg(page+1);pending.last().reply(response,{});
            check(find<QTableWidget>(paged,"pgn-social-miners")->rowCount()==count,"Bounded page append failed");
            if(page<5){const int before=pending.size();find<QPushButton>(paged,"pgn-social-more-3")->click();find<QPushButton>(paged,"pgn-social-more-3")->click();check(pending.size()==before+1,"More overlaps reads");}}
        const int before=pending.size();check(count==500&&!find<QPushButton>(paged,"pgn-social-more-3")->isEnabled()&&find<QPushButton>(paged,"pgn-social-more-3")->isHidden(),"500-row buffer cap missing, or a button that loads nothing stays");
        find<QPushButton>(paged,"pgn-social-more-3")->click();check(pending.size()==before,"Read exceeded buffer cap");
    }
    {
        QVector<Pending> calls;social::Services service;service.read=[&](auto request,auto done){calls.append({request,done});};
        ui::SocialView ranking(temp.path()+"/design/drafts.json",service);ranking.resize(1366,900);ranking.show();ranking.setIdentity(A());ranking.selectSection(social::Section::Miners);app.processEvents();
        auto response=snapshot(calls.last().request);response.miners=miners();response.miners[0].socialMemberId=A().subject;calls.last().reply(response,{});app.processEvents();
        auto* grid=find<QTableWidget>(ranking,"pgn-social-miners");auto* total=find<QPushButton>(ranking,"pgn-social-period-total");auto* today=find<QPushButton>(ranking,"pgn-social-period-today");
        check(grid->height()==grid->parentWidget()->height(),"Leaderboard does not fill its allocated content slot");
        for(int size=1;size<=4;++size){auto small=response;small.miners.resize(size);ranking.refresh();pgn::test::utc::rankingRead(calls).reply(small,{});app.processEvents();bool compact=true;for(int row=0;row<grid->rowCount();++row)compact&=grid->rowHeight(row)==ui::LeaderboardRowHeight;check(grid->height()==grid->parentWidget()->height()&&compact,"One-to-four-row viewport must fill its slot without stretching rows");}
        for(int row=0;row<grid->rowCount();++row)check(grid->item(row,0)->data(Qt::UserRole+180).toBool()==(grid->item(row,0)->data(Qt::UserRole).toString()=="missing"),"Self-row highlight inferred from name or another identity");
        today->setFocus();key(today,Qt::Key_Space);
        // The read asked by the key is waited for itself, not for a fixed time: a busy computer answers later, never differently.
        // Today may be on its way already, read ahead in the background, and another period may be read right after it.
        const auto asked=[&]{for(auto i=calls.size();i-->0;)if(calls[i].request.section==social::Section::Miners&&calls[i].request.window==social::Window::Day)return i;return qsizetype(-1);};
        {QElapsedTimer waited;waited.start();while(waited.elapsed()<8000&&asked()<0)app.processEvents(QEventLoop::AllEvents,20);}
        check(today->isChecked()&&!total->isChecked()&&asked()>=0,"Keyboard Today button bypassed real UTC query");
        const auto stale=calls[asked()];const auto beforeCachedTotal=calls.size();total->click();app.processEvents();check(total->isChecked()&&!today->isChecked()&&calls.size()==beforeCachedTotal,"Warm Total should reset the visible period without another RPC");
        check(grid->rowCount()==4,"Cached Total rows disappeared while waiting for Core");
        stale.reply(response,{});check(grid->rowCount()==4,"Old period callback replaced the cached Total snapshot");
        auto* search=find<QLineEdit>(ranking,"pgn-social-search-3");search->setText("homonym");app.processEvents();int shown=0;for(int row=0;row<grid->rowCount();++row)shown+=!grid->isRowHidden(row);check(shown==2,"Loaded search collapsed homonyms or stopped filtering");
        search->clear();ranking.resize(1920,1080);app.processEvents();check(grid->width()>=ranking.width()-60&&grid->horizontalScrollBar()->maximum()==0,"Large ranking does not fill its workspace or hid metrics");
    }
    // The chat settings window has its own pictures: tests/social_settings_test.cpp --render <folder>.

    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--render"){
        const QString output=QString::fromLocal8Bit(argv[2]);check(QDir().mkpath(output),"No capture output directory");
        {QFont font("Segoe UI");font.setPixelSize(13);const QFontInfo actual(font);QJsonArray widths;const QFontMetrics metrics(font);for(int n=0;n<10;++n)widths.append(metrics.horizontalAdvance(QString::number(n)));for(int n=1;n<10;++n)check(widths[n]==widths[0],"Effective Segoe UI numeric glyphs are not tabular");QFile file(output+"/fonts.json");check(file.open(QIODevice::WriteOnly),"Font receipt unavailable");file.write(QJsonDocument(QJsonObject{{"requested_family","Segoe UI"},{"actual_family",actual.family()},{"style",actual.styleName()},{"pixel_size",actual.pixelSize()},{"digit_advances",widths}}).toJson());}
        QWidget shell;shell.setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
        auto* layout=new QVBoxLayout(&shell);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
        auto* top=new QFrame;top->setObjectName("horizonCoinNavigation");top->setStyleSheet(HorizonPrimaryNavigationStyle());top->setFixedHeight(43);auto* bar=new QHBoxLayout(top);bar->setContentsMargins(14,5,14,5);
        int primary=0;for(const auto& label:{"PGN\nPRIME GAP SEARCH","WALLET\nPGN CORE CLIENT","SOCIAL\nCOMMUNITY SPACE"}){auto* button=new QPushButton(label);button->setCheckable(true);button->setChecked(QString(label).startsWith("SOCIAL"));button->setFixedSize(QList<int>{260,210,210}[primary++],33);bar->addWidget(button);}
        auto* indicator=new QLabel("REVISION PREVIEW · synthetic fixtures · no network");indicator->setStyleSheet("font:11px 'Segoe UI';color:#e6bd64;");bar->addWidget(indicator,1);layout->addWidget(top);
        social::Services fixtures{[](auto request,auto done){auto review=previewData(request);if(request.section==social::Section::Miners){review.miners.clear();const int requested=qEnvironmentVariableIntValue("PGN_SOCIAL_REVIEW_MINERS");const int amount=requested>=1&&requested<=18?requested:18;for(int n=0;n<amount;++n){auto m=miners()[1];m.id=QString("preview-operator-%1").arg(n,4,10,QChar('0'));m.socialMemberId="preview-canonical-"+QString::number(n);m.name=n<2?"Review homonym":QString("Review miner %1").arg(n+1,2,10,QChar('0'));m.validatedSearchPositions.value=QString::number(9007199254740993ULL-100000000000000ULL*n);m.ticketsReported.value=QString::number(1900-n*71);m.ticketsValidated.value=QString::number(1800-n*67);m.validatedAudits.value=QString::number(700-n*29);m.lastActivityHeight.value=QString::number(17000-n*4);if(n==16)m.validatedAudits.value.reset();review.miners.append(m);}}done(review,{});}};auto* socialView=new ui::SocialView(temp.path()+"/review/drafts.json",fixtures);layout->addWidget(socialView,1);
        auto identity=A();identity.subject="Review author A";socialView->setIdentity(identity);
        for(const QSize size:{QSize(1366,990),QSize(1920,1080)}){
            shell.resize(size);shell.show();app.processEvents();check(shell.size()==size,"Page forces oversized shell");
            for(const int i:{0,3}){
                socialView->selectSection(static_cast<social::Section>(i));app.processEvents();
                if(i==0){find<QPlainTextEdit>(*socialView,"pgn-social-draft-body-0")->setPlainText("I will keep the exact observation window in the draft before sharing it.");find<QPushButton>(*socialView,"pgn-social-save-0")->click();}
                if(i==3){auto* table=find<QTableWidget>(*socialView,"pgn-social-miners");fullyVisible(shell,find<QPushButton>(*socialView,"pgn-social-period-today"),"Today action clipped");fullyVisible(shell,find<QPushButton>(*socialView,"pgn-social-refresh-3"),"Refresh clipped");check(table->horizontalScrollBar()->maximum()==0,"Leaderboard essential columns require horizontal scrolling");check(table->width()>=shell.width()-60,"Leaderboard imposes empty lateral margins");}
                if(i==3)if(auto* cap=socialView->findChild<QWidget*>("pgn-social-ranking-toolbar")){
                    auto* title=find<QLabel>(*socialView,"pgn-social-ranking-title");
                    auto luminance=[](QColor color){auto linear=[](double v){return v<=0.04045?v/12.92:std::pow((v+0.055)/1.055,2.4);};return 0.2126*linear(color.redF())+0.7152*linear(color.greenF())+0.0722*linear(color.blueF());};
                    const auto fg=luminance(title->palette().color(QPalette::WindowText)),bg=luminance(cap->palette().color(QPalette::Window));
                    check((qMax(fg,bg)+0.05)/(qMin(fg,bg)+0.05)>=4.5,"Integrated leaderboard title inherits illegible contrast");
                }
                if(i==0){fullyVisible(shell,find<QPushButton>(*socialView,"pgn-social-send-0"),"Chat Send clipped");fullyVisible(shell,find<QPushButton>(*socialView,"pgn-social-save-0"),"Chat Save clipped");fullyVisible(shell,find<QLabel>(*socialView,"pgn-social-send-reason-0"),"Chat reason clipped");fullyVisible(shell,find<QLabel>(*socialView,"pgn-social-save-status-0"),"Chat autosave status clipped");check(find<QLabel>(*socialView,"pgn-social-save-status-0")->visibleRegion().contains(find<QLabel>(*socialView,"pgn-social-save-status-0")->rect()),"Autosave status clipped by composer parent");}
                fullyVisible(shell,find<QLabel>(*socialView,"pgn-social-status"),"Stable status line clipped");app.processEvents();
                if(i==0){auto* composer=find<QWidget>(*socialView,"pgn-social-composer-0");for(const auto& name:{"pgn-social-send-reason-0","pgn-social-save-status-0"}){auto* label=find<QLabel>(*socialView,name);check(composer->rect().contains(QRect(label->mapTo(composer,QPoint{}),label->size())),"Composer status overflows parent after layout");}auto* saved=find<QLabel>(*socialView,"pgn-social-save-status-0");check(saved->fontMetrics().horizontalAdvance(saved->text())<=saved->contentsRect().width(),"Saved status text clipped");}
                QImage image(shell.size(),QImage::Format_ARGB32);image.fill(Qt::transparent);shell.render(&image);check(image.save(output+QString("/social-%1-%2.png").arg(size.width()).arg(i)),"Capture not saved");
            }
        }
    }
    {
        // RB5: the row of the identity this Horizon mines with is "You", even with no Social profile linked to it.
        QVector<Pending> calls;social::Services service;service.read=[&](auto request,auto done){calls.append({request,done});};
        ui::SocialView ranking(temp.path()+"/own/drafts.json",service);ranking.resize(1366,900);ranking.show();ranking.setIdentity(A());ranking.selectSection(social::Section::Miners);app.processEvents();
        const QString robert="62cef58058d5dffba2c13f8be58f71e6a6e8c5c6e0fb7a5a0e84e80917430c81";
        auto response=snapshot(calls.last().request);response.miners=miners();response.miners[2].id=robert;calls.last().reply(response,{});app.processEvents();
        auto* grid=find<QTableWidget>(ranking,"pgn-social-miners");
        const auto marked=[&]{QStringList ids;for(int row=0;row<grid->rowCount();++row)if(grid->item(row,0)->data(Qt::UserRole+180).toBool())ids.append(grid->item(row,0)->data(Qt::UserRole).toString());return ids;};
        check(marked().isEmpty(),"A row is marked before the mining identity is known");
        ranking.setOwnMiningAddress("tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vj");app.processEvents();
        check(marked()==QStringList{robert},"The mining identity's row (SHA-256 of its script) is not the only row marked");
        for(int row=0;row<grid->rowCount();++row)if(grid->item(row,0)->data(Qt::UserRole).toString()==robert)
            check(grid->item(row,0)->data(Qt::AccessibleDescriptionRole).toString().startsWith("You\n")&&grid->item(row,0)->toolTip().startsWith("<qt>You<br/>")&&grid->item(row,6)->data(Qt::UserRole+180).toBool(),"Own row lacks its You description or its rosette highlight");
        if(argc==3&&QString::fromLocal8Bit(argv[1])=="--render-own"){
            const QString output=QString::fromLocal8Bit(argv[2]);check(QDir().mkpath(output),"No own-row capture directory");
            check(ranking.grab().save(output+"/leaderboard-you.png"),"Own-row capture not saved");
        }
        ranking.setOwnMiningAddress("tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vb");app.processEvents();
        check(marked().isEmpty(),"An address with a bad checksum still marks a row");
    }
    {
        // Alex 20 Dec 2026: a PC that never mined, with the Social profile its owner's miner is linked to, owns that row.
        QVector<Pending> calls;social::Services service;service.read=[&](auto request,auto done){calls.append({request,done});};
        ui::SocialView ranking(temp.path()+"/same-profile/drafts.json",service);ranking.resize(1366,900);ranking.show();ranking.setIdentity(A());ranking.selectSection(social::Section::Miners);app.processEvents();
        auto response=snapshot(calls.last().request);response.miners=miners();response.miners[1].profileScript=A().subject;const auto mine=response.miners[1].id;
        calls.last().reply(response,{});app.processEvents();
        auto* grid=find<QTableWidget>(ranking,"pgn-social-miners");QStringList ids;
        for(int row=0;row<grid->rowCount();++row)if(grid->item(row,0)->data(Qt::UserRole+180).toBool())ids.append(grid->item(row,0)->data(Qt::UserRole).toString());
        check(ids==QStringList{mine},"The miner linked to this PC's Social profile is not marked as its own row");
    }
    {
        // Robert's chart, 29 Dec 2026: what a person mined counts from every computer and address. A linked computer that has
        // not mined since midnight is missing from today's ranking, and stays one of this person's.
        QVector<Pending> calls;social::Services service;service.read=[&](auto request,auto done){calls.append({request,done});};
        ui::SocialView ranking(temp.path()+"/every-computer/drafts.json",service);ranking.resize(1366,900);
        int told=0;ranking.setOwnMinersListener([&](QVector<social::Miner>){++told;});
        check(ranking.ownMinerIdentities().isEmpty(),"A miner of this person is named before any ranking is read");
        ranking.show();ranking.setIdentity(A());ranking.selectSection(social::Section::Miners);app.processEvents();
        const auto allTime=calls.last();check(allTime.request.window==social::Window::AllTime,"The ranking of all time is not read first");
        auto response=snapshot(allTime.request);response.miners=miners();
        response.miners[1].profileScript=response.miners[2].profileScript=A().subject;
        const auto stopped=response.miners[1].id,mining=response.miners[2].id;
        allTime.reply(response,{});app.processEvents();
        check(ranking.ownMinerIdentities()==QStringList{stopped,mining},"A computer of this person is missing from the ranking of all time");
        find<QPushButton>(ranking,"pgn-social-period-today")->click();
        const auto asked=[&]{for(auto i=calls.size();i-->0;)if(calls[i].request.section==social::Section::Miners&&calls[i].request.window==social::Window::Day)return i;return qsizetype(-1);};
        {QElapsedTimer waited;waited.start();while(waited.elapsed()<8000&&asked()<0)app.processEvents(QEventLoop::AllEvents,20);}
        check(asked()>=0,"Today's ranking is never read");
        const auto today=calls[asked()];response=snapshot(today.request);response.miners={miners()[2]};response.miners[0].profileScript=A().subject;
        response.leaderboardPeriod=social::LeaderboardPeriod{QString(64,'c'),178,social::leaderboardWindowStart(social::Window::Day,QDateTime::currentSecsSinceEpoch())};
        response.leaderboardPeriod->total=1;
        today.reply(response,{});app.processEvents();
        check(told>0&&ranking.ownMinerIdentities()==QStringList{stopped,mining},"A linked computer that has not mined today is no longer this person's");
    }
    {
        // PN (Alex, 7 December): "You" never hides a missing nickname. When the network shows
        // other miners' published names, your own row shows your published name too, beside "You".
        QVector<Pending> calls;social::Services service;service.read=[&](auto request,auto done){calls.append({request,done});};
        ui::SocialView ranking(temp.path()+"/own-name/drafts.json",service);
        const QString robert="62cef58058d5dffba2c13f8be58f71e6a6e8c5c6e0fb7a5a0e84e80917430c81",dejan=QString(64,'7');
        QStringList asked;
        ranking.setLeaderboardNameReader([&](social::LeaderboardPeriod,QStringList operators,social::LeaderboardNamesReply done){
            asked+=operators;done(QHash<QString,QString>{{robert,"Elongo Guy"},{dejan,"Dejan"}},{});
        });
        ranking.resize(1366,900);ranking.show();ranking.setIdentity(A());ranking.selectSection(social::Section::Miners);app.processEvents();
        ranking.setOwnMiningAddress("tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vj");
        check(!calls.isEmpty()&&calls.last().request.window==social::Window::AllTime,"The leaderboard does not open on its Total period");
        auto response=snapshot(calls.last().request);response.miners=miners();response.miners[2].id=robert;response.miners[1].id=dejan;
        social::LeaderboardPeriod period;period.anchor=QString(64,'c');period.height=178;period.total=response.miners.size();
        response.leaderboardPeriod=period;
        calls.last().reply(response,{});app.processEvents();
        auto* grid=find<QTableWidget>(ranking,"pgn-social-miners");
        check(asked.contains(robert)&&asked.contains(dejan),"Your own row is left out of the published name lookup");
        bool ownSeen=false,otherSeen=false;
        for(int row=0;row<grid->rowCount();++row){
            const auto* item=grid->item(row,0);const auto id=item->data(Qt::UserRole).toString();
            if(id==robert){
                ownSeen=true;
                check(item->text().startsWith("Elongo Guy · "),"Your own row hides your published nickname");
                check(item->data(Qt::UserRole+180).toBool()&&item->data(Qt::AccessibleDescriptionRole).toString().startsWith("You\n"),
                      "Your own row with a nickname lost its You badge");
            }else if(id==dejan){
                otherSeen=true;
                check(item->text().startsWith("Dejan · ")&&!item->data(Qt::UserRole+180).toBool(),"Another miner's nickname or badge is wrong");
            }
        }
        check(ownSeen&&otherSeen,"The named rows are missing from the leaderboard");
        if(argc==3&&QString::fromLocal8Bit(argv[1])=="--render-own-name"){
            const QString output=QString::fromLocal8Bit(argv[2]);check(QDir().mkpath(output),"No own-name capture directory");
            check(ranking.grab().save(output+"/leaderboard-you-nickname.png"),"Own-name capture not saved");
        }
    }
    test::scroll::run(temp.path()+"/scroll/drafts.json",argc==3&&QString::fromLocal8Bit(argv[1])=="--render-scroll"?QString::fromLocal8Bit(argv[2]):QString{});
    std::cout<<"PASS: V4 mixed surfaces and contrast; safe BBCode; Chat/Leaderboard and scoped drafts; service-authoritative roles/refusal; canonical identity menus and public names; exact pagination/UTC/volume; send retry/restart; Posted vs Delivered; post-layout Chat scroll anchors/follow/unseen/channel isolation\n";
    std::cout<<"CHECKS "<<(checks+test::v4::checks+test::chat::checks+test::utc::checks+test::names::checks+test::scroll::checks)<<"\n";
    return 0;
 }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
}
