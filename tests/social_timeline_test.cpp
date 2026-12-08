// The conversation as rows: grouping, day and NEW lines, and the smallest
// widget change for each refresh. Synthetic messages only.
#include "ui/social_view.h"
#include "ui/social_chat_list.h"
#include "ui/social_channel_delegate.h"
#include <QPlainTextEdit>
#include <QLineEdit>
#include "social/social_timeline.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>
#include <iostream>
#include <stdexcept>
using namespace pgn;
using social::TimelineRow;
static int checks=0;
static void check(bool good,const QString& why){++checks;if(!good)throw std::runtime_error(why.toStdString());}
static void settle(int ms=40){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
static const QDateTime base(QDate(2026,12,8),QTime(10,0),QTimeZone::UTC);
static social::Entry entry(int n,QString author,int seconds,QString body={}){
    social::Entry e;e.id=QString("m%1").arg(n,4,10,QChar('0'));e.authorId=author;e.author=author=="a"?"Ada":"Bo";e.createdUtc=base.addSecs(seconds);
    e.body=body.isEmpty()?QString("Synthetic message %1 with a few words.").arg(n):body;e.bbcode=true;return e;
}
static QVector<social::TimelineKey> keys(const QVector<TimelineRow>& rows){QVector<social::TimelineKey> out;for(const auto& row:rows)out.append({row.id,row.stamp()});return out;}
static void rows(){
    social::TimelineInput in;in.zone=QTimeZone::UTC;in.self="a";in.selfNames={"Ada"};
    in.entries={entry(1,"a",0),entry(2,"a",60),entry(3,"a",60+301),entry(4,"b",400),entry(5,"b",430),entry(6,"b",86400+10)};
    auto t=social::timeline(in);
    check(t.size()==6&&t[0].groupStart&&t[0].dayStart&&t[0].own,"The first message must open a day and a group");
    check(!t[1].groupStart&&!t[1].dayStart,"A message from the same author within five minutes must join the group");
    check(t[2].groupStart&&!t[2].dayStart,"More than five minutes of silence must open a new group");
    check(t[3].groupStart&&!t[3].own&&!t[4].groupStart,"Another author must open a new group, and then be grouped");
    check(t[5].groupStart&&t[5].dayStart,"A new day must open a day and a group");
    in.zone=QTimeZone(14*3600);check(social::timeline(in)[5].dayStart&&!social::timeline(in)[4].dayStart,"Days must be cut in the reader's zone");
    in.zone=QTimeZone(-11*3600);check(social::timeline(in)[0].dayStart&&social::timeline(in)[5].dayStart,"Days must be cut in the reader's zone (west)");
    in.zone=QTimeZone::UTC;
    in.firstNewId="m0005";t=social::timeline(in);
    check(t[4].firstNew&&t[4].groupStart&&!t[3].firstNew,"The NEW line must open its own group");
    in.firstNewId.clear();
    in.entries[1].pinned=true;check(social::timeline(in)[1].groupStart,"A pinned message must show its author");in.entries[1].pinned=false;
    in.pending={{"r2","global","Second on its way",base.addSecs(90000),social::Delivery::Sending,{},{}},{"r1","global","First on its way",base.addSecs(100),social::Delivery::Failed,"Wallet locked",{}}};
    t=social::timeline(in);
    check(t.size()==8&&t[6].id=="pending:r1"&&t[7].id=="pending:r2"&&t[6].delivery==social::Delivery::Failed&&t[6].deliveryNote=="Wallet locked"
          &&t[7].delivery==social::Delivery::Sending&&t[6].own&&t[6].author=="Ada","Messages on their way must close the conversation in send order");
    check(social::timelineDayLabel(QDate(2026,12,8),QDate(2026,12,8))=="Today"&&social::timelineDayLabel(QDate(2026,12,7),QDate(2026,12,8))=="Yesterday"
          &&social::timelineDayLabel(QDate(2026,11,30),QDate(2026,12,8))=="30 November"&&social::timelineDayLabel(QDate(2025,12,31),QDate(2026,1,1))=="Yesterday"
          &&social::timelineDayLabel(QDate(2025,12,30),QDate(2026,1,1))=="30 December 2025","Day labels are wrong");
    check(social::timelineStamp(base,base.addSecs(3600),QTimeZone(3600))=="Today at 11:00"&&social::timelineStamp(base,base.addDays(1),QTimeZone::UTC)=="Yesterday at 10:00","Message times must be local and relative");

    // A waiting row leaves when the node shows its message.
    {social::PendingMessage byId{"r1","global","Hello",base.addSecs(500),social::Delivery::Published,{},{},"m0004",0};
     social::PendingMessage unknown{"r2","global","Hello",base.addSecs(500),social::Delivery::Published,{},{},"not-shown",1};
     social::PendingMessage lost=unknown;lost.requestId="r3";lost.seenReads=2;
     social::PendingMessage failed{"r4","global","Synthetic message 2 with a few words.",base.addSecs(100),social::Delivery::Failed,"No answer",{},{},0};
     social::PendingMessage sameWordsLater{"r5","global","Synthetic message 2 with a few words.",base.addSecs(5000),social::Delivery::Sending,{},{},{},0};
     social::PendingMessage others{"r6","global","Synthetic message 4 with a few words.",base,social::Delivery::Failed,{},{},{},0};
     social::PendingMessage elsewhere{"r7","mining","Synthetic message 2 with a few words.",base.addSecs(100),social::Delivery::Sending,{},{},{},0};
     const auto left=social::unsettled({byId,unknown,lost,failed,sameWordsLater,others,elsewhere},in.entries,"a","global");
     QStringList ids;for(const auto& p:left)ids<<p.requestId;
     check(ids==QStringList{"r2","r5","r6","r7"},"Waiting rows are settled wrongly: "+ids.join(','));}
    // Differences.
    in.pending.clear();const auto before=social::timeline(in);const auto old=keys(before);
    check(social::timelinePatch(old,before).empty(),"An unchanged refresh must change nothing");
    in.entries.append(entry(7,"a",86400+20));auto after=social::timeline(in);auto patch=social::timelinePatch(old,after);
    check(!patch.rebuild&&patch.remove.isEmpty()&&patch.insert==QVector<int>{6}&&patch.update.isEmpty(),"A new message must be one insertion at the end");
    in.entries.prepend(entry(0,"b",-1000));after=social::timeline(in);patch=social::timelinePatch(old,after);
    check(!patch.rebuild&&patch.insert==QVector<int>{0,7}&&patch.update==QVector<int>{1},"Older history must insert at the top and only repaint the row that lost its day line");
    in.entries.remove(0,3);after=social::timeline(in);patch=social::timelinePatch(old,after);
    check(!patch.rebuild&&patch.remove==QVector<int>{1,0}&&patch.insert==QVector<int>{4},"Rows leaving the window must be removed from the highest index down");
    auto renamed=before;renamed[3].author="Bo the miner";patch=social::timelinePatch(old,renamed);
    check(patch.update==QVector<int>{3}&&patch.insert.isEmpty()&&patch.remove.isEmpty(),"A new public name must repaint that row only");
    auto swapped=before;swapped.swapItemsAt(0,1);check(social::timelinePatch(old,swapped).rebuild,"A changed order must rebuild");
    auto twice=before;twice.append(before[0]);check(social::timelinePatch(old,twice).rebuild,"A duplicated row must rebuild rather than corrupt the list");
}
static void widget(){
    ui::SocialChatList list;auto* delegate=new ui::SocialMessageDelegate(&list);list.setItemDelegate(delegate);list.resize(720,500);list.show();
    social::TimelineInput in;in.zone=QTimeZone::UTC;in.self="a";
    for(int n=0;n<500;++n)in.entries.append(entry(n,n%7<4?"a":"b",n*40,n%5?QString{}:QString("A longer synthetic message %1 that must wrap over several lines of the conversation. ").arg(n).repeated(3)));
    QElapsedTimer clock;clock.start();
    check(list.setRows(social::timeline(in))&&list.count()==500,"The list did not take 500 rows");settle();
    const auto first=clock.elapsed();
    const int built=delegate->layoutsBuilt();check(built>0&&built<=1000,"Text layouts were not built once per message");
    check(list.verticalScrollBar()->maximum()-list.verticalScrollBar()->value()<=2,"A fresh conversation must open on its latest message");
    QVector<QListWidgetItem*> items;for(int row=0;row<list.count();++row)items.append(list.item(row));
    check(!list.setRows(social::timeline(in))&&delegate->layoutsBuilt()==built,"An unchanged refresh rebuilt rows or text layouts");
    {QImage image(list.viewport()->size(),QImage::Format_ARGB32);list.viewport()->render(&image);
     check(delegate->layoutsBuilt()==built,"Painting built text layouts again");
     const int names=list.dynamicPropertyNames().size();list.viewport()->render(&image);
     check(list.dynamicPropertyNames().size()==names,"Painting keeps writing diagnostic properties");
     int ink=0;for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x)if(image.pixelColor(x,y).lightness()>150)++ink;
     check(ink>200&&image.pixelColor(2,2).lightness()<40,"The conversation is not painted as light text on the dark ground");}
    in.entries.append(entry(500,"b",500*40));clock.restart();
    check(list.setRows(social::timeline(in))&&list.count()==501,"A new message was not added");
    const auto append=clock.elapsed();settle();
    for(int row=0;row<500;++row)check(list.item(row)==items[row],"A new message recreated the rows already shown");
    check(delegate->layoutsBuilt()==built+1,"A new message rebuilt other messages' text layouts");
    check(append<=qMax<qint64>(60,first/4),QString("Adding one message to 500 took %1 ms (first load %2 ms)").arg(append).arg(first));
    check(list.verticalScrollBar()->maximum()-list.verticalScrollBar()->value()<=2,"A reader following the conversation did not stay on the latest message");
    // Spacing: a grouped message is tight under its group; a new group breathes.
    const auto height=[&](int row){return list.visualItemRect(list.item(row)).height();};
    const auto message=[&](int row){return ui::SocialMessageDelegate::row(list.model()->index(row,0));};
    int grouped=-1,opening=-1;for(int row=1;row<40;++row){const auto m=message(row);if(m.body.size()<60&&!m.dayStart){if(m.groupStart&&opening<0)opening=row;if(!m.groupStart&&grouped<0)grouped=row;}}
    check(grouped>0&&opening>0,"Spacing fixture lacks a grouped and an opening message");
    check(height(opening)-height(grouped)==ui::SocialMessageMetrics::GroupTop+ui::SocialMessageMetrics::NameLine-ui::SocialMessageMetrics::GroupedTop,
          "A group opening must add exactly its top gap and name line");
    check(height(grouped)<=30&&height(grouped)>=18,QString("A grouped one-line message must be one tight line, got %1 px").arg(height(grouped)));
    in.entries.remove(0,1);check(list.setRows(social::timeline(in))&&list.count()==500&&list.item(0)==items[1],"Dropping the oldest row recreated the others");
    list.resetConversation();check(list.count()==0,"Reset did not empty the conversation");
    check(list.setRows(social::timeline(in))&&list.count()==500,"The conversation did not reload after a reset");
    auto* pill=list.newMessagesPill();check(pill->parentWidget()==&list&&!pill->isVisible(),"The new-messages pill must float over the conversation, hidden until needed");
    settle();list.verticalScrollBar()->setValue(list.verticalScrollBar()->maximum()/2);settle();
    list.newMessages(false);check(pill->isVisible()&&pill->geometry().bottom()<list.height()&&pill->geometry().center().x()>list.width()/3,"The new-messages pill is not shown over the bottom of the conversation");
    list.jumpToLatest();settle();check(!pill->isVisible(),"Jumping to the latest message did not clear the pill");
}
static void view(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};
    QVector<social::Entry> records;for(int n=0;n<60;++n)records.append(entry(n,n%2?"a":"b",n*400));
    int reads=0;
    social::Services services;
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";
        s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        ++reads;s.channel="global";s.channels=QVector<social::Channel>{{"global","Global",{}}};s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');
        s.entries=records;reply(s,{});
    };
    // Entries must be recent enough for the view's validation: shift the fixture to now.
    const auto shift=base.secsTo(QDateTime::currentDateTimeUtc())-60*400-60;for(auto& e:records)e.createdUtc=e.createdUtc.addSecs(shift);
    ui::SocialView social(path,services);social.resize(1366,900);social.show();social.setIdentity(me);settle(80);
    auto* list=static_cast<ui::SocialChatList*>(social.findChild<QListWidget*>("pgn-social-list-0"));
    check(list&&list->count()==60&&reads>=1,"The view did not load the conversation");
    auto* delegate=static_cast<ui::SocialMessageDelegate*>(list->itemDelegate());
    QVector<QListWidgetItem*> items;for(int row=0;row<list->count();++row)items.append(list->item(row));const int built=delegate->layoutsBuilt();
    social.refresh();settle();
    for(int row=0;row<60;++row)check(list->item(row)==items[row],"A refresh without news recreated the conversation");
    check(delegate->layoutsBuilt()==built,"A refresh without news rebuilt text layouts");
    auto next=entry(60,"b",0);next.createdUtc=records.last().createdUtc.addSecs(30);records.append(next);social.refresh();settle();
    check(list->count()==61&&list->item(0)==items[0]&&list->item(59)==items[59],"An arriving message recreated the conversation");
    check(!ui::SocialMessageDelegate::row(list->model()->index(60,0)).firstNew,"A reader at the bottom must not get a NEW line");
    auto* pill=social.findChild<QPushButton*>("pgn-social-new-messages");
    check(pill&&pill->parentWidget()==list&&!pill->isVisible(),"The pill must belong to the conversation and stay hidden at the bottom");
    auto* bar=list->verticalScrollBar();bar->setSliderDown(true);bar->setSliderPosition(bar->maximum()/3);bar->setSliderDown(false);settle();
    next=entry(61,"b",0);next.createdUtc=records.last().createdUtc.addSecs(400);records.append(next);
    next=entry(62,"b",0);next.createdUtc=records.last().createdUtc.addSecs(5);records.append(next);social.refresh();settle();
    check(list->count()==63&&pill->isVisible(),"Messages arriving while reading history did not raise the pill");
    check(ui::SocialMessageDelegate::row(list->model()->index(61,0)).firstNew&&!ui::SocialMessageDelegate::row(list->model()->index(62,0)).firstNew,
          "The NEW line must sit above the first message that arrived while reading history");
    pill->click();settle(80);
    check(!pill->isVisible()&&bar->maximum()-bar->value()<=2,"The pill did not jump to the latest message");
    check(!ui::SocialMessageDelegate::row(list->model()->index(61,0)).firstNew,"The NEW line must go once the reader is back on the latest message");
    auto* search=social.findChild<QLineEdit*>("pgn-social-search-0");search->setText("message 61");settle();
    int visible=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++visible;
    check(visible==1&&!list->item(61)->isHidden(),"Search does not filter the conversation rows");
    search->clear();settle();visible=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++visible;check(visible==63,"Clearing the search did not restore the conversation");
}
// Channels: each has its own conversation, and shows what waits there.
static void channels(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};
    QMap<QString,QVector<social::Entry>> records;QVector<social::SendRequest> sent;int serial=100;
    social::Services services;
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";
        s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        s.channel=request.channel.isEmpty()?"global":request.channel;s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');
        QVector<social::Channel> directory{{"global","general","Everything"},{"mining","mining","Rigs"}};
        for(auto& channel:directory)if(request.readMarks.contains(channel.id))for(const auto& e:records[channel.id])
            if(e.authorId!="a"&&e.createdUtc.toMSecsSinceEpoch()>request.readMarks[channel.id])++channel.unread;
        s.channels=directory;s.entries=records[s.channel];reply(s,{});
    };
    services.sendChat=[&](social::SendRequest request,auto){sent.append(request);};
    const auto say=[&](const QString& channel,const QString& words){auto e=entry(++serial,"b",0,words);e.createdUtc=QDateTime::currentDateTimeUtc();records[channel].append(e);};
    int announced=-1;
    {
        ui::SocialView social(path,services);social.unreadTotalChanged=[&](int total){announced=total;};
        social.resize(1366,900);social.show();social.setIdentity(me);settle(80);
        auto* rail=social.findChild<QListWidget*>("pgn-social-chat-channels");auto* list=social.findChild<QListWidget*>("pgn-social-list-0");
        check(rail&&rail->count()==2&&rail->currentRow()==0,"The channel rail does not list the channels");
        check(rail->item(1)->data(ui::ChannelNameRole).toString()=="mining"&&rail->item(1)->data(ui::ChannelUnreadRole).toInt()==0,"A channel never opened must start read");
        auto* first=rail->item(0);settle(20);
        say("mining","A new rig is hashing");say("mining","And a second one");social.refresh();settle();
        check(rail->item(1)->data(ui::ChannelUnreadRole).toInt()==2&&social.unreadTotal()==2&&announced==2,"Messages in another channel are not counted as unread");
        check(rail->item(0)==first,"A refresh recreated the channel rail");
        // The badge is painted: accent pixels on the right of the row.
        {QImage shot=rail->viewport()->grab().toImage();const QRect row=rail->visualItemRect(rail->item(1));int accent=0;
         for(int y=row.top();y<row.bottom();++y)for(int x=row.center().x();x<row.right();++x){const QColor c=shot.pixelColor(x,y);if(c.green()>200&&c.red()<140&&c.blue()>150)++accent;}
         check(accent>40,"The unread badge is not drawn on the channel");}
        settle(20);say("global","Read as it arrives");social.refresh();settle();
        check(rail->item(0)->data(ui::ChannelUnreadRole).toInt()==0&&social.unreadTotal()==2,"The channel being read must not count as unread");
        rail->setCurrentRow(1);emit rail->itemClicked(rail->item(1));settle(80);
        check(list->count()==2&&list->item(0)->text().contains("A new rig is hashing"),"Opening a channel did not show its own conversation");
        social.refresh();settle();
        check(rail->item(1)->data(ui::ChannelUnreadRole).toInt()==0&&social.unreadTotal()==0&&announced==0,"Reading a channel did not clear its unread count");
        auto* body=social.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");body->setPlainText("Nice rig");social.findChild<QPushButton*>("pgn-social-send-0")->click();
        check(sent.size()==1&&sent[0].channel=="mining"&&list->count()==3,"A message is not sent in the channel being read");
        settle(20);say("global","While you were in mining");social.refresh();settle();
        check(rail->item(0)->data(ui::ChannelUnreadRole).toInt()==1&&social.unreadTotal()==1,"A message in the channel left behind is not counted");
        rail->setCurrentRow(0);emit rail->itemClicked(rail->item(0));settle(80);
        check(list->count()==2,"A message on its way followed the reader into another channel");
        rail->setCurrentRow(1);emit rail->itemClicked(rail->item(1));settle(80);
        check(list->count()==3&&ui::SocialMessageDelegate::row(list->model()->index(2,0)).delivery==social::Delivery::Sending,"Coming back to a channel lost the message on its way");
        rail->setCurrentRow(0);emit rail->itemClicked(rail->item(0));settle(80);
        settle(20);say("mining","Left for later");social.refresh();settle(650);
        check(rail->item(1)->data(ui::ChannelUnreadRole).toInt()==1,"A message in the channel left behind is not counted again");
    }
    // What waits in a channel still waits after a restart: the marks are kept on this computer.
    ui::SocialView again(path,services);again.resize(1366,900);again.show();again.setIdentity(me);settle(80);
    auto* rail=again.findChild<QListWidget*>("pgn-social-chat-channels");
    check(rail->count()==2&&rail->item(0)->data(ui::ChannelUnreadRole).toInt()==0&&rail->item(1)->data(ui::ChannelUnreadRole).toInt()==1,"A restart forgot what was read and what was not");
}
int main(int argc,char** argv){
    try{
        if(!test::prepareOffscreen())return 2;
        QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));
        QTemporaryDir temp;check(temp.isValid(),"No temporary directory");
        rows();widget();view(temp.path()+"/drafts.json");channels(temp.path()+"/channels/drafts.json");
        std::cout<<"social timeline: "<<checks<<" checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
}
