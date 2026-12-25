// The sheet under a leaderboard row: what it says, where it draws, what a
// click does. Synthetic rows only; nothing here is network data.
#include "ui/social_view.h"
#include "ui/social_leaderboard_table.h"
#include "social/social_miner_profile.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QClipboard>
#include <QImage>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
using namespace pgn;
static int checks=0;
static void check(bool good,const char* why){++checks;if(!good)throw std::runtime_error(why);}
static social::Identity me(){return {QString(64,'a'),"SYNTHETIC-PROFILE-ACCOUNT"};}
static social::Provenance provenance(){return {me().genesis,"SYNTHETIC TEST FIXTURE",QDateTime::currentDateTimeUtc(),true};}
static social::Miner miner(QString id,QString name,QString positions,QString reported,QString validated,QString block){
    social::Miner m;m.id=std::move(id);m.name=std::move(name);
    if(!positions.isEmpty())m.validatedSearchPositions={positions,provenance()};
    if(!reported.isEmpty())m.ticketsReported={reported,provenance()};
    if(!validated.isEmpty())m.ticketsValidated={validated,provenance()};
    if(!block.isEmpty())m.lastActivityHeight={block,provenance()};
    return m;
}
static bool has(const QVector<ui::MinerProfileItem>& items,const QString& text){
    for(const auto& item:items)if(item.text==text)return true;
    return false;
}
static void click(QWidget* target,QPoint at){
    QMouseEvent press(QEvent::MouseButtonPress,QPointF(at),QPointF(target->mapToGlobal(at)),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(target,&press);
    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(at),QPointF(target->mapToGlobal(at)),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(target,&release);
}
static void model(){
    auto a=miner("op-a","Ada","750","12","9","16640");
    a.validatedAudits={QString("7"),provenance()};
    a.rosettes[1]={QString("2"),provenance()};
    a.largestRecordedGap={QString("1234"),provenance()};a.largestGapMerit=social::RecordedGapMerit{3125,false};
    social::PublicIdentity identity;identity.operatorId="op-a";identity.signingScripts={"0014aa","0014bb"};identity.aliasesComplete=false;a.publicIdentity=identity;
    const auto b=miner("op-b","Bo","250","","","");
    const auto silent=miner("op-c","Cy","","","","");
    social::MinerProfileContext context{{a,b,silent},social::LeaderboardPeriod{QString(64,'c'),16652,{},3,{}},{}};
    context.otherPeriods.append({"Today",{miner("op-a","Ada","40","","","")}});
    context.otherPeriods.append({"This week",{b}});
    const auto p=social::minerProfile(a,1,true,context);
    check(p.name=="Ada"&&p.rank==1&&p.own,"Profile lost identity, rank or the own-row mark");
    check(p.positions==QString("750")&&p.share==QString("75.0 %"),"Share of the loaded rows is wrong");
    check(p.validated==QString("9")&&p.reported==QString("12")&&p.validatedPercent==75,"Ticket rate is wrong");
    check(p.audits==QString("7")&&p.rosettes[1]==QString("2")&&!p.rosettes[0],"Audits or rosettes are wrong");
    check(p.largestGap==QString("1234")&&p.merit==QString("31.25")&&p.meritHundredths==3125,"Largest gap or merit is wrong");
    check(p.lastBlock&&p.blocksAgo==12&&social::blocksAgoLabel(*p.blocksAgo)=="12 blocks ago","Last activity is not counted in blocks from the snapshot");
    check(p.signingKeys==2&&!p.signingKeysComplete&&p.linkKeys.size()==2,"Signing keys are wrong");
    check(p.periods.size()==1&&p.periods[0].first=="Today"&&p.periods[0].second=="40","Other periods must list only periods where this miner appears");
    const auto q=social::minerProfile(silent,3,false,context);
    check(!q.positions&&!q.share&&!q.validatedPercent&&!q.audits&&!q.lastBlock&&!q.blocksAgo&&!q.largestGap&&!q.merit&&!q.signingKeys,
          "An absent value was invented");
    check(social::profileNumber("1234567")==QString("1")+QChar(0x202f)+"234"+QChar(0x202f)+"567"&&social::profileNumber("1234")=="1234","Readable integers are wrong");
    check(social::blocksAgoLabel(1)=="1 block ago"&&social::blocksAgoLabel(0)=="at the snapshot block","Block distance wording is wrong");

    const QRect panel(0,36,1200,ui::MinerProfilePanelHeight);
    const auto items=ui::MinerProfilePanel::layout(p,panel,true);
    for(const auto& expected:{QString("Ada"),QString::fromUtf8("Rank #1 · You"),QString("750"),QString("75.0 % of loaded rows"),QString("9 / 12"),QString("75 % of reported"),
                              "Block "+social::profileNumber("16640"),QString("12 blocks ago"),QString("1234"),QString("merit 31.25"),QString("2+ signing keys"),QString("Today 40"),QString("op-a")})
        check(has(items,expected),("The sheet does not show the miner's data: "+expected).toUtf8().constData());
    for(const auto& item:items)check(panel.contains(item.rect),"A sheet element is drawn outside the sheet");
    QStringList actions;for(const auto& item:items)if(item.kind==ui::MinerProfileItem::Button){actions<<item.action;
        check(ui::MinerProfilePanel::hit(items,item.rect.center())==item.action,"A sheet button cannot be clicked");}
    check(actions==QStringList{"copy-id","mention","messages","link"},"Sheet actions are missing");
    const auto empty=ui::MinerProfilePanel::layout(q,panel,true);
    check(has(empty,QString::fromUtf8("—"))&&!has(empty,"0")&&has(empty,"No public name linked"),"An absent value is not drawn as a dash");
    for(const auto& item:empty)if(item.action=="link"){check(!item.enabled&&ui::MinerProfilePanel::hit(empty,item.rect.center()).isEmpty(),"Link is offered without a key to link");}
    const auto narrow=ui::MinerProfilePanel::layout(p,QRect(0,0,700,ui::MinerProfilePanelHeight),true);
    for(const auto& item:narrow)for(const auto& other:narrow)
        if(&item!=&other&&item.kind==ui::MinerProfileItem::Button&&other.kind==ui::MinerProfileItem::Button)
            check(!item.rect.intersects(other.rect),"Sheet buttons overlap on a narrow table");
    QImage image(1200,36+ui::MinerProfilePanelHeight,QImage::Format_ARGB32);image.fill(Qt::white);
    {QPainter painter(&image);ui::MinerProfilePanel::paint(painter,items,panel,"mention");}
    check(image.pixelColor(6,40)==QColor::fromRgba(ui::openPart::Ground)&&ui::openPart::Ground!=ui::SocialDark::Base,"The sheet is not told from the rows by its own ground");
    int inked=0;for(int y=36;y<image.height();++y)for(int x=0;x<image.width();++x)if(image.pixelColor(x,y).lightness()>170)++inked;
    check(inked>400&&image.pixelColor(4,4)==QColor(Qt::white),"The sheet is empty or paints outside itself");
}
// The chain part of the sheet: a miner with nine days of Golds, on wide and narrow tables, over each length of time.
static std::shared_ptr<social::MinerCareer> careerOf(int days,int golds){
    auto c=std::make_shared<social::MinerCareer>();c->tip=1157;c->golds=golds;c->last100=46;c->streak=3;c->longest=12;c->before=32.1;
    c->best={842,1798000000,1666,35.86,QString(64,'e'),"1313"};
    const qint64 last=QDate(2026,12,25).toJulianDay();
    for(int i=0;i<days;++i)c->days.append({last-days+1+i,(i*37)%61+4});
    for(int i=0;i<5;++i)c->recent.append({1157-i,1798228967-i*700,quint64(1330+i*21),28.63+i*.9,QString(64,QChar('a'+i)),i?QString::number(1300-i):QString{}});
    return c;
}
static void career(const QString& captures){
    auto a=miner("op-a","Ada","750","12","9","16640");a.rosettes[1]={QString("537"),provenance()};
    a.largestRecordedGap={QString("1234"),provenance()};a.largestGapMerit=social::RecordedGapMerit{3125,false};
    auto p=social::minerProfile(a,1,true,{{a},social::LeaderboardPeriod{QString(64,'c'),16652,{},3,{}},{}});
    check(ui::minerProfilePanelHeight(p)==ui::MinerProfilePanelHeight,"A sheet without the chain leaves an empty place");
    p.career=careerOf(9,537);
    const auto columns=[](const auto& items){int n=0;for(const auto& item:items)n+=item.kind==ui::MinerProfileItem::Column;return n;};
    for(const int wide:{1336,1000,760})for(const int span:{7,30,0}){
        p.careerSpan=span;const QRect panel(0,0,wide,ui::minerProfilePanelHeight(p));
        const auto items=ui::MinerProfilePanel::layout(p,panel,true);
        for(const auto& item:items){if(!panel.contains(item.rect))std::cerr<<wide<<" "<<item.text.toStdString()<<"\n";check(panel.contains(item.rect),"A part of the career is drawn outside the sheet");}
        check(columns(items)==(span==7?7:9),"The graph does not hold one bar for each day of the chosen time");
        check(has(items,"BEST GOLD")==false&&has(items,QString::fromUtf8("BEST GOLD · CHAIN RECORD"))&&!has(items,"LARGEST RECORDED GAP"),"The best Gold is told twice");
        for(const auto& item:items)check(!item.text.contains("PGN")&&!item.text.contains("COIN"),"What a miner earned is shown to everybody");
        QImage image(panel.size(),QImage::Format_ARGB32);image.fill(ui::SocialDark::color(ui::SocialDark::Base));
        {QPainter painter(&image);ui::MinerProfilePanel::paint(painter,items,panel,"span:30");}
        if(!captures.isEmpty())image.save(captures+QString("/career-%1-%2.png").arg(wide).arg(span));
    }
    const QRect panel(0,0,1336,ui::minerProfilePanelHeight(p));p.careerSpan=7;
    auto items=ui::MinerProfilePanel::layout(p,panel,true);
    check(has(items,"Ticket 1313 "+QString::fromUtf8("· Block 842"))&&has(items,"1"+QString(QChar(0x202f))+"666")&&has(items,"merit 35.86")&&has(items,"not settled"),"Gap, ticket, block or merit of the best Gold is missing");
    for(const auto& item:items)if(item.kind==ui::MinerProfileItem::Column)check(ui::MinerProfilePanel::tip(items,item.rect.center()).contains("Gold"),"A bar does not say its day");
    for(const auto& item:items)if(item.kind==ui::MinerProfileItem::Row)check(ui::MinerProfilePanel::hit(items,item.rect.center())==item.action,"A Gold does not open its block");
    // Many days: each bar holds the same number of them, and none is lost.
    p.career=careerOf(900,9000);p.careerSpan=0;items=ui::MinerProfilePanel::layout(p,panel,true);int told=0,sum=0;
    for(const auto& item:items)if(item.kind==ui::MinerProfileItem::Column){++told;sum+=QString(item.tip.section(": ",1).section(' ',0,0)).remove(QChar(0x202f)).toInt();}
    int all=0;for(const auto& d:p.career->days)all+=d.second;check(told>40&&told<=panel.width()/9&&sum==all,"The graph of a long time loses days");
    p.career=careerOf(1,1);items=ui::MinerProfilePanel::layout(p,panel,true);check(columns(items)==1,"The first day of a miner has no bar");
    // A Gold that has just come: only today's bar grows and only its line is lit.
    auto was=careerOf(9,536);was->days.last().second-=1;was->recent.removeFirst();p.career=careerOf(9,537);p.careerBefore=was;p.careerSpan=7;
    items=ui::MinerProfilePanel::layout(p,panel,true);int grown=0,lit=0;
    for(const auto& item:items){grown+=item.kind==ui::MinerProfileItem::Column&&item.from!=item.rect;lit+=item.fresh;}
    check(grown==1&&lit==1,"A new Gold does not show itself, or moves something else");
}
static void view(const QString& path){
    struct Pending{social::ReadRequest request;social::Services::Reply reply;};QVector<Pending> pending;
    QVector<QStringList> linked;
    social::Services services;
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){pending.append({request,reply});};
    services.publicNameLink=[&](social::Identity,QStringList keys){linked.append(keys);};
    ui::SocialView social(path,services);social.resize(1366,900);social.show();social.setIdentity(me());
    const auto answer=[&](social::Section section,auto fill){
        for(int i=pending.size()-1;i>=0;--i)if(pending[i].request.section==section){
            social::Snapshot s;s.identity=pending[i].request.identity;s.section=section;s.window=pending[i].request.window;s.authenticated=true;
            s.source="SYNTHETIC TEST FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();s.channel=pending[i].request.channel;fill(s);
            const auto reply=pending[i].reply;pending.remove(i);reply(s,{});return;}
        throw std::runtime_error("The view did not ask for the expected section");};
    answer(social::Section::Chat,[](social::Snapshot& s){s.channel="global";s.channels=QVector<social::Channel>{{"global","Global",{}}};s.chatSend=social::SendAvailability{true,{}};});
    social.selectSection(social::Section::Miners);QApplication::processEvents();
    answer(social::Section::Miners,[](social::Snapshot& s){
        auto a=miner("op-a","Ada","750","12","9","16640");
        social::PublicIdentity identity;identity.operatorId="op-a";identity.signingScripts={"0014aa"};identity.aliasesComplete=true;
        identity.provenance=provenance();a.publicIdentity=identity;
        s.miners={a,miner("op-b","Bo","250","4","4","16600")};
        s.leaderboardPeriod=social::LeaderboardPeriod{QString(64,'c'),16652,{},2,{}};});
    QApplication::processEvents();
    auto* table=static_cast<ui::LeaderboardTable*>(social.findChild<QTableWidget*>("pgn-social-miners")); // no Q_OBJECT: the name is the contract
    check(table&&table->rowCount()==2&&table->item(0,0)->text()=="Ada","Leaderboard fixture did not load");
    check(table->profileItems().isEmpty()&&table->rowHeight(0)==ui::LeaderboardRowHeight,"A sheet is open before any click");
    click(table->viewport(),table->visualItemRect(table->item(0,0)).center());QApplication::processEvents();
    check(table->rowHeight(0)==ui::LeaderboardRowHeight+ui::MinerProfilePanelHeight&&table->expandedOperator()=="op-a","A click did not open the sheet");
    auto items=table->profileItems();
    check(has(items,"Ada")&&has(items,"750")&&has(items,"75.0 % of loaded rows")&&has(items,"9 / 12")&&has(items,"12 blocks ago"),
          "The open sheet is empty: the miner's name and values are missing");
    const auto panel=table->profilePanelRect();
    const auto shot=table->viewport()->grab().toImage();
    check(shot.pixelColor(panel.left()+6,panel.top()+3)==QColor::fromRgba(ui::openPart::Ground),"The open sheet is not painted");
    const auto button=[&](const QString& action){for(const auto& item:table->profileItems())if(item.action==action)return item.rect.center();
        throw std::runtime_error("Sheet action missing");};
    click(table->viewport(),panel.center());QApplication::processEvents();
    check(table->expandedOperator()=="op-a","A click inside the sheet folded it");
    click(table->viewport(),button("copy-id"));
    // A full node: the Golds of the open miner are read from the chain, and again at each new block.
    {QString asked,opened;int days=9;
     social.setMinerCareerReader([&](const QString& id,const QStringList& scripts,auto done){asked=id+":"+scripts.join(',');done(*careerOf(9,days));},[&](const QString& hash){opened=hash;});
     check(asked=="op-a:0014aa"&&has(table->profileItems(),"RECENT GOLDS")&&table->rowHeight(0)==ui::LeaderboardRowHeight+ui::MinerProfilePanelHeight+ui::MinerCareerHeight,"The open sheet does not show the Golds of its miner");
     click(table->viewport(),button("span:0"));bool chosen=false;for(const auto& item:table->profileItems())chosen|=item.action=="span:0"&&item.chosen;check(chosen,"The length of time does not follow the click");
     click(table->viewport(),button("block:"+QString(64,'a')));check(opened==QString(64,'a')&&table->expandedOperator()=="op-a","A recent Gold does not open its block");
     QHelpEvent help(QEvent::ToolTip,button("span:0"),table->viewport()->mapToGlobal(button("span:0")));QApplication::sendEvent(table->viewport(),&help);
     social.setMinerCareerReader({},{});}
    check(QApplication::clipboard()->text()=="op-a","Copy did not copy the miner ID");
    click(table->viewport(),button("link"));
    check(linked.size()==1&&linked[0]==QStringList{"0014aa"},"Link did not open the name link with this miner's keys");
    click(table->viewport(),button("mention"));QApplication::processEvents();
    auto* tabs=social.findChild<QTabWidget*>("pgn-social-sections");auto* draft=social.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");
    check(tabs->currentIndex()==0&&draft->toPlainText()=="@Ada ","Mention did not open the chat with the mention ready");
    social.selectSection(social::Section::Miners);QApplication::processEvents();
    while(!pending.isEmpty()){const auto last=pending.takeLast();last.reply({},"Synthetic fixture has no further data.");}
    check(table->expandedOperator()=="op-a"&&!table->profileItems().isEmpty(),"The sheet did not survive a visit to the chat");
    click(table->viewport(),table->visualItemRect(table->item(1,0)).center());QApplication::processEvents();
    check(table->expandedOperator()=="op-b"&&has(table->profileItems(),"Bo")&&table->rowHeight(0)==ui::LeaderboardRowHeight,"Opening another row did not move the sheet");
    // The row is now taller: its centre is on the sheet, which never folds. Click the row's own band.
    {const auto band=table->visualItemRect(table->item(1,0));
     click(table->viewport(),QPoint(band.center().x(),band.top()+ui::LeaderboardRowHeight/2));}QApplication::processEvents();
    check(table->expandedOperator().isEmpty()&&table->rowHeight(1)==ui::LeaderboardRowHeight,"A second click on the row did not fold the sheet");
}
int main(int argc,char** argv){
    try{
        if(!test::prepareOffscreen())return 2;
        QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));
        QTemporaryDir temp;check(temp.isValid(),"No temporary directory");
        model();career(argc>1?QString::fromLocal8Bit(argv[1]):QString{});view(temp.path()+"/drafts.json");
        std::cout<<"social profile: "<<checks<<" checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
}
