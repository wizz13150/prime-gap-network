// The conversation as rows: grouping, day and NEW lines, and the smallest
// widget change for each refresh. Synthetic messages only.
#include "ui/social_view.h"
#include "ui/ranked_ranges_table.h"
#include "ui/social_chat_list.h"
#include "ui/social_emoji_picker.h"
#include "ui/social_channel_delegate.h"
#include <QMenu>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QShortcut>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QAbstractButton>
#include "social/social_timeline.h"
#include "social/social_members.h"
#include "social/social_chain_cards.h"
#include "social/social_chat_cache.h"
#include <QThreadPool>
#include "ui/social_entry_delegate.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPushButton>
#include <QScrollBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QKeyEvent>
#include <QSettings>
#include <QSplitter>
#include <iostream>
#include <stdexcept>
using namespace pgn;
using social::TimelineRow;
static int checks=0;
static void check(bool good,const QString& why){++checks;if(!good)throw std::runtime_error(why.toStdString());}
static void settle(int ms=40){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
static const QDateTime base(QDate(2026,12,8),QTime(10,0),QTimeZone::utc());
static social::Entry entry(int n,QString author,int seconds,QString body={}){
    social::Entry e;e.id=QString("m%1").arg(n,4,10,QChar('0'));e.authorId=author;e.author=author=="a"?"Ada":"Bo";e.createdUtc=base.addSecs(seconds);
    e.body=body.isEmpty()?QString("Synthetic message %1 with a few words.").arg(n):body;e.bbcode=true;return e;
}
static QVector<social::TimelineKey> keys(const QVector<TimelineRow>& rows){QVector<social::TimelineKey> out;for(const auto& row:rows)out.append({row.id,row.stamp()});return out;}
static void rows(){
    social::TimelineInput in;in.zone=QTimeZone::utc();in.self="a";in.selfNames={"Ada"};
    in.entries={entry(1,"a",0),entry(2,"a",60),entry(3,"a",60+301),entry(4,"b",400),entry(5,"b",430),entry(6,"b",86400+10)};
    auto t=social::timeline(in);
    check(t.size()==6&&t[0].groupStart&&t[0].dayStart&&t[0].own,"The first message must open a day and a group");
    check(!t[1].groupStart&&!t[1].dayStart,"A message from the same author within five minutes must join the group");
    check(t[2].groupStart&&!t[2].dayStart,"More than five minutes of silence must open a new group");
    check(t[3].groupStart&&!t[3].own&&!t[4].groupStart,"Another author must open a new group, and then be grouped");
    check(t[5].groupStart&&t[5].dayStart,"A new day must open a day and a group");
    in.zone=QTimeZone(14*3600);check(social::timeline(in)[5].dayStart&&!social::timeline(in)[4].dayStart,"Days must be cut in the reader's zone");
    in.zone=QTimeZone(-11*3600);check(social::timeline(in)[0].dayStart&&social::timeline(in)[5].dayStart,"Days must be cut in the reader's zone (west)");
    in.zone=QTimeZone::utc();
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
    check(social::timelineStamp(base,base.addSecs(3600),QTimeZone(3600))=="Today at 11:00"&&social::timelineStamp(base,base.addDays(1),QTimeZone::utc())=="Yesterday at 10:00","Message times must be local and relative");

    {social::TimelineInput talk;talk.zone=QTimeZone::utc();talk.self="a";for(int n=0;n<6;++n)talk.entries.append(entry(n,"b",n*200));
     const auto rows=social::timeline(talk);
     check(rows[0].groupStart&&!rows[1].groupStart&&!rows[2].groupStart&&!rows[3].groupStart&&rows[4].groupStart&&!rows[5].groupStart,"A monologue longer than ten minutes must show its author and time again");}
    // Replies and mentions.
    {social::TimelineInput r;r.zone=QTimeZone::utc();r.self="a";r.selfNames={"Ada"};
     r.entries={entry(1,"a",0,"The [b]first[/b] words"),entry(2,"b",10,"An answer"),entry(3,"b",20,"Hello @ada, are you there?"),
                entry(4,"b",30,"mail ada@example.org or @adam"),entry(5,"b",40,"Lost thread"),entry(6,"a",50,"mine")};
     r.entries[1].parents={"m0001"};r.entries[4].parents={"gone"};r.entries[5].parents={"m0002"};
     r.pending={{"r9","global","on its way",base.addSecs(60),social::Delivery::Sending,{},{"m0002"}}};
     const auto rows=social::timeline(r);
     check(rows[1].replyTo=="m0001"&&rows[1].replyAuthor=="Ada"&&rows[1].replyExcerpt=="The first words"&&!rows[1].replyMissing&&rows[1].groupStart,"A reply must name whom it answers and quote the first words, without markup");
     check(rows[1].mentionsMe,"An answer to the reader's message must be highlighted for the reader");
     check(rows[2].mentionsMe&&!rows[3].mentionsMe,"A mention is '@name' as a word of its own: not an e-mail address, not a longer name");
     check(rows[4].replyMissing&&rows[4].replyAuthor.isEmpty()&&rows[4].groupStart,"A reply to a message that is not loaded must say so");
     check(rows[5].replyAuthor=="Bo"&&!rows[5].mentionsMe,"The reader's own reply must not be highlighted as a mention");
     check(rows.last().id=="pending:r9"&&rows.last().replyAuthor=="Bo","A reply on its way must already show whom it answers");
     check(social::timelineExcerpt(QString("word ").repeated(60)).size()==90&&social::timelineExcerpt(QString("word ").repeated(60)).endsWith(QChar(0x2026)),"A long original must be cut to one short line");}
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
    social::TimelineInput in;in.zone=QTimeZone::utc();in.self="a";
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
static void click(QWidget* target,const QPoint& point){
    QMouseEvent press(QEvent::MouseButtonPress,point,target->mapToGlobal(point),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(target,&press);
    QMouseEvent release(QEvent::MouseButtonRelease,point,target->mapToGlobal(point),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(target,&release);
}
// Links and reply lines answer the pointer.
static void pointer(){
    ui::SocialChatList chat;auto* delegate=new ui::SocialMessageDelegate(&chat);chat.setMessageDelegate(delegate);chat.resize(720,400);chat.show();
    social::TimelineInput in;in.zone=QTimeZone::utc();in.self="a";
    in.entries={entry(1,"a",0,"Origin of the thread"),entry(2,"b",400,"See https://example.org/page?x=1, it is good. Ask @Ada")};
    for(int n=3;n<40;++n)in.entries.append(entry(n,"b",400+n*400));
    auto answer=entry(40,"b",400+40*400,"Answering the origin");answer.parents={"m0001"};in.entries.append(answer);
    chat.setRows(social::timeline(in));settle();
    QString opened;chat.linkActivated=[&](QString url){opened=url;};
    chat.scrollToItem(chat.item(1),QAbstractItemView::PositionAtTop);settle();
    auto index=chat.model()->index(1,0);QStyleOptionViewItem option;option.rect=chat.visualRect(index);
    const QPoint origin=delegate->bodyOrigin(option,index);QPoint on(-1,-1);
    for(int x=0;x<400&&on.x()<0;x+=3)if(!delegate->linkAt(option,index,origin+QPoint(x,8)).isEmpty())on=origin+QPoint(x+6,8);
    check(on.x()>origin.x()+10,"A web address in a message is not a link, or the whole line is one");
    check(delegate->linkAt(option,index,on)=="https://example.org/page?x=1","The link must be the address itself, without the comma that follows it");
    check(delegate->linkAt(option,index,origin+QPoint(2,8)).isEmpty(),"Plain words must not be a link");
    // Discord: the time beside a name, or in the margin of a grouped message, gives the full date under the pointer.
    {const QRect stampOne=delegate->stampRect(option,index);check(stampOne.isValid()&&option.rect.contains(stampOne)&&stampOne.left()>origin.x()+20,"The time beside the name has no place for its full date");
     const auto full=ui::SocialMessageDelegate::fullStamp(QDateTime(QDate(2026,12,18),QTime(22,7),QTimeZone::systemTimeZone()));
     check(full=="Friday 18 December 2026 at 22:07",QString("The full date reads '%1'").arg(full));}
    click(chat.viewport(),origin+QPoint(2,8));check(opened.isEmpty(),"A click on plain words opened a link");
    click(chat.viewport(),on);check(opened=="https://example.org/page?x=1","A click on a link did not ask to open it");
    chat.scrollToBottom();settle();
    index=chat.model()->index(chat.count()-1,0);option.rect=chat.visualRect(index);
    const QRect line=delegate->replyRect(option,index);
    check(line.isValid()&&line.height()==ui::SocialMessageMetrics::ReplyLine&&chat.viewport()->rect().contains(line.center()),"A reply has no line naming what it answers");
    check(option.rect.height()==chat.visualRect(chat.model()->index(chat.count()-2,0)).height()+ui::SocialMessageMetrics::ReplyLine||!ui::SocialMessageDelegate::row(chat.model()->index(chat.count()-2,0)).groupStart,
          "The reply line must add exactly its own height");
    click(chat.viewport(),QPoint(line.left()+20,line.center().y()));settle();
    check(chat.currentItem()==chat.item(0)&&chat.viewport()->rect().intersects(chat.visualItemRect(chat.item(0))),"A click on the reply line did not show the original message");
    check(delegate->replyRect(option,chat.model()->index(5,0)).isNull(),"A message that answers nothing has a reply line");
    // A chain card is drawn as a card, in its own colour.
    social::ChainCard gold;gold.kind=social::ChainCard::Kind::Gold;gold.id="card:gold:x:1";gold.title="Gold found";gold.text="found a Gold";gold.minerId=QString(64,'7');gold.minerName="Wizz";gold.time=base.addSecs(100);
    in.cards={gold};chat.setRows(social::timeline(in));settle();chat.scrollToTop();settle();
    check(chat.count()==41&&chat.item(1)->data(Qt::UserRole).toString()=="card:gold:x:1"&&chat.item(1)->text().contains("Gold found")&&chat.item(1)->text().contains("Wizz"),"The card is not a row of the conversation");
    index=chat.model()->index(1,0);option.rect=chat.visualRect(index);const QRect card=delegate->cardRect(option,index);
    check(option.rect.height()==ui::SocialMessageMetrics::CardHeight+2*ui::SocialMessageMetrics::CardGap&&card.isValid()&&option.rect.contains(card),"A card row must be exactly the card and its air");
    check(delegate->linkAt(option,index,card.center()).isEmpty()&&delegate->replyRect(option,index).isNull(),"A card has neither links nor a reply line");
    {const QImage shot=chat.viewport()->grab().toImage();int golden=0,framed=0;
     for(int y=card.top();y<=card.bottom();++y)for(int x=card.left();x<=card.right();++x){const QColor colour=shot.pixelColor(x,y);if(colour.red()>200&&colour.green()>170&&colour.blue()<90)++golden;if(colour!=shot.pixelColor(card.left()-6,card.center().y()))++framed;}
     check(golden>80,"The Gold card is not drawn in gold");check(framed>card.width()*card.height()/2,"The card has no surface of its own");}
}
static void view(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};
    QVector<social::Entry> records;for(int n=0;n<60;++n)records.append(entry(n,n%2?"a":"b",n*400));
    int reads=0;QVector<social::SendRequest> sent;
    social::Services services;services.sendChat=[&](social::SendRequest request,auto){sent.append(request);};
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
    // Alex, 18 Dec 2026: a found message stands alone, so it shows its avatar and name even when grouped in the conversation.
    check(!ui::SocialMessageDelegate::row(list->model()->index(62,0)).groupStart,"Message 62 follows its author's message 61 and must be grouped");
    search->setText("message 62");settle();
    check(ui::SocialMessageDelegate::row(list->model()->index(62,0)).groupStart,"A message found by search must show its header");
    search->clear();settle();
    check(!ui::SocialMessageDelegate::row(list->model()->index(62,0)).groupStart,"Clearing the search must put the conversation's grouping back");
    // Alex, 18 Dec 2026: the searched words stand out in the messages found, and a click on one shows it in the
    // conversation with the messages around it, as Discord's jump does.
    {search->setText("message 6");settle(80);int found=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++found;
     check(found==4,"Search 'message 6' must find messages 6 and 60 to 62");
     list->scrollToItem(list->item(61));settle();
     const auto index=list->model()->index(61,0);QStyleOptionViewItem option;option.rect=list->visualRect(index);
     const QPoint origin=delegate->bodyOrigin(option,index);const QImage shot=list->viewport()->grab().toImage();int warm=0;
     for(int y=origin.y();y<origin.y()+18&&y<shot.height();++y)for(int x=origin.x();x<origin.x()+360&&x<shot.width();++x){const QColor c=shot.pixelColor(x,y);if(c.red()>70&&c.red()<140&&c.green()>60&&c.blue()<80&&c.red()-c.blue()>25)++warm;}
     check(warm>150,"The searched words are not marked in a message found");
     auto* clicked=list->item(61);click(list->viewport(),list->visualItemRect(clicked).center());settle(120);
     int shown=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++shown;
     check(shown==63&&search->text()=="message 6","A click on a result must show the whole conversation and keep the words searched");
     check(list->currentItem()==clicked&&list->viewport()->rect().contains(list->visualItemRect(clicked).center()),"The clicked result is not shown in the conversation");
     check(list->viewport()->rect().intersects(list->visualItemRect(list->item(58)))&&list->viewport()->rect().intersects(list->visualItemRect(list->item(62))),"The result must come with the messages around it");
     check(clicked->data(ui::JumpedRole).toBool(),"The message reached from a result must glow");
     check(!ui::SocialMessageDelegate::row(list->model()->index(62,0)).groupStart,"In the conversation the messages are grouped again");
     QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(search,&enter);settle(80);
     shown=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++shown;check(shown==4,"Enter in the search box must go back to the results");
     search->setText("message 62");settle(80);shown=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++shown;check(shown==1,"Typing again must search again");
     search->clear();settle(80);shown=0;for(int row=0;row<list->count();++row)if(!list->item(row)->isHidden())++shown;check(shown==63,"Clearing the search did not restore the conversation");
     settle(2700);check(!clicked->data(ui::JumpedRole).toBool(),"The glow must fade");}
    // Replying: a bar above the box says whom; the message sent names the original.
    auto* replyBar=social.findChild<QWidget*>("pgn-social-reply-bar");auto* target=social.findChild<QLabel*>("pgn-social-reply-target");
    check(replyBar&&target&&!replyBar->isVisible(),"The reply replyBar must exist and stay hidden until a reply starts");
    // The actions on the message under the pointer, as in Discord: answer it, correct it when it is one's own, the
    // rest of its menu. Escape leaves an answer or a correction; arrow up in an empty box corrects one's last message.
    {using T=ui::SocialMessageDelegate;auto* delegate=static_cast<T*>(list->itemDelegate());
     const auto rowOf=[&](const QString& id){for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id)return r;return -1;};
     const auto offered=[&](const QString& id){return delegate->tools(T::row(list->model()->index(rowOf(id),0)));};
     check(rowOf(records[10].id)>=0&&rowOf(records[11].id)>=0,"The messages of the trial are not in the list");
     check(offered(records[10].id)==QVector<T::Tool>{T::ToolReact,T::ToolReply,T::ToolMore},"Someone else's message does not offer to react, to answer it and its menu, or offers to correct it");
     check(offered(records[11].id)==QVector<T::Tool>{T::ToolReact,T::ToolReply,T::ToolEdit,T::ToolMore},"One's own message does not offer to react, answer, correct and its menu");
     const auto click=[&](const QString& id,T::Tool tool){list->scrollToItem(list->item(rowOf(id)),QAbstractItemView::PositionAtCenter);settle();const QRect at=list->toolRectOf(id,tool);if(at.isEmpty()||!list->viewport()->rect().contains(at))return false;
         const QPointF p=at.center();const QPointF global=list->viewport()->mapToGlobal(p);
         QMouseEvent move(QEvent::MouseMove,p,global,Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&move);
         QMouseEvent press(QEvent::MouseButtonPress,p,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&press);
         QMouseEvent release(QEvent::MouseButtonRelease,p,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&release);settle();return true;};
     QShortcut* escape=nullptr;for(auto* each:social.findChildren<QShortcut*>())if(each->key()==QKeySequence(Qt::Key_Escape))escape=each;check(escape,"The Social tab has no Escape");
     const auto editing=[&]{return social.findChild<QPlainTextEdit*>("pgn-social-inline-edit");};
     check(click(records[10].id,T::ToolReply)&&replyBar->isVisible()&&target->text().contains("Synthetic message 10"),"The answer action of a message does not start an answer to it");
     emit escape->activated();settle();check(!replyBar->isVisible(),"Escape does not leave the answer being written");
     check(click(records[11].id,T::ToolEdit)&&editing()&&editing()->toPlainText()==records[11].body,"The correct action of one's own message does not open its field with its text");
     check(offered(records[11].id).isEmpty(),"A message being corrected still offers its actions over the field");
     emit escape->activated();settle();check(!editing(),"Escape does not leave the correction");
     check(click(records[10].id,T::ToolMore),"The menu action of a message is not on screen");
     {QMenu* menu=nullptr;for(auto* each:social.findChildren<QMenu*>("pgn-social-context-0"))if(each->isVisible())menu=each;
      bool reply=false;if(menu)for(auto* action:menu->actions())reply|=action->text()=="Reply";check(menu&&reply,"The menu action of a message does not open its menu");if(menu)menu->close();settle();}
     // Reactions under a message: a cell per emoji with its count; a click adds one's own or takes it back, at once
     // on screen; a moment later the run of clicks is one signed message beside the channel; the picker adds any emoji.
     {const QString up=QString::fromUtf8("\U0001F44D"),fire=QString::fromUtf8("\U0001F525"),party=QString::fromUtf8("\U0001F389"),target=records[10].id;
      const auto rowHigh=[&]{return list->visualItemRect(list->item(rowOf(target))).height();};const int plain=rowHigh();
      const auto under=[&]{return T::row(list->model()->index(rowOf(target),0)).reactions;};
      const auto has=[&](const QString& emoji,const char* count,bool mine){for(const auto& r:under())if(r.id==emoji)return r.count==QString(count)&&r.selected==mine;return false;};
      const auto press=[&](const QString& emoji){list->scrollToItem(list->item(rowOf(target)),QAbstractItemView::PositionAtCenter);settle();const QRect at=list->reactionRectOf(target,emoji);if(at.isEmpty()||!list->viewport()->rect().contains(at))return false;
          const QPointF p=at.center();const QPointF global=list->viewport()->mapToGlobal(p);
          QMouseEvent down(QEvent::MouseButtonPress,p,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&down);
          QMouseEvent released(QEvent::MouseButtonRelease,p,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&released);settle();return true;};
      records[10].reactions=QVector<social::Reaction>{{up,"Bo, Cy",QString("2"),false},{fire,"You",QString("1"),true},{QString(QChar(0xE000)),"Bo",QString("1"),false}};
      social.refresh();settle(80);
      check(under().size()==3&&rowHigh()>plain+20&&!list->reactionRectOf(target,up).isEmpty()&&!list->reactionRectOf(target,fire).isEmpty(),"Reactions are not shown under their message");
      check(list->reactionRectOf(target,QString(QChar(0xE000))).isEmpty()&&list->reactionRectOf(target,up).right()<list->reactionRectOf(target,fire).left(),"An emoji this Horizon cannot draw has a cell, or the cells are not side by side");
      const int before=sent.size();
      check(press(up)&&has(up,"3",true)&&sent.size()==before,"One's reaction does not show at once, or is signed before the reader has finished");
      check(press(up)&&has(up,"2",false),"A second click does not take one's reaction back at once");
      social.flushReactions();settle();check(sent.size()==before,"A click and its opposite sign a message");
      check(press(up)&&press(fire)&&sent.size()==before&&under().size()==2&&has(up,"3",true),"A reaction taken back, the last of its emoji, stays under the message");
      social.flushReactions();settle();
      check(sent.size()==before+1&&sent.last().side&&sent.last().channel=="global"&&sent.last().parents.isEmpty()
          &&sent.last().bbcode==social::chatReactionsText({{target,up,true},{target,fire,false}}),"A run of reactions is not one signed message beside the channel");
      // The node has not heard yet: what the reader asked stays on screen through a refresh.
      social.refresh();settle(80);check(has(up,"3",true)&&!list->reactionRectOf(target,up).isEmpty()&&list->reactionRectOf(target,fire).isEmpty(),"A refresh before the node heard undoes what the reader just did");
      // The node says the same: nothing moves.
      records[10].reactions=QVector<social::Reaction>{{up,"You, Bo, Cy",QString("3"),true}};social.refresh();settle(80);check(under().size()==1&&has(up,"3",true),"The node's word on the reactions is not shown");
      // The action under the pointer opens the picker; the emoji chosen there is the reaction.
      check(click(target,T::ToolReact),"The react action of a message is not on screen");
      auto* picker=static_cast<ui::SocialEmojiPicker*>(social.findChild<QFrame*>("pgn-social-emoji-picker"));check(picker&&picker->isVisible()&&picker->picked,"The react action does not open the emoji picker");
      if(picker&&picker->picked){picker->picked(party);picker->hide();settle();}
      check(sent.size()==before+1&&has(party,"1",true),"The emoji chosen in the picker is not shown at once");
      settle(1600);check(sent.size()==before+2&&sent.last().side&&sent.last().bbcode==social::chatReactionsText({{target,party,true}}),"A reaction left alone is not signed by itself a moment later");
      // Words are no reaction.
      social.react(target,"hello",true);social.flushReactions();check(sent.size()==before+2,"Words were sent as a reaction");
      // A busy message: twenty kinds, each with ten long names and fifty members. The page shows them; it must never
      // refuse a whole channel because one message is popular.
      {QVector<social::Reaction> many;QStringList who,names;for(int n=0;n<50;++n){who<<QString("0014%1").arg(n,40,16,QChar('0'));names<<QString("Member with a rather long public name %1").arg(n);}
       const QString label=QStringList(names.mid(0,10)).join(", ").left(social::ChatReactionLabel-12)+" and 40 more";
       for(uint code=0x1F600;many.size()<social::ChatReactionKinds;++code)many.append({QString::fromUcs4(reinterpret_cast<const char32_t*>(&code),1),label,QString("50"),false,who,names});
       records[10].reactions=many;social.refresh();settle(120);
       check(under().size()==social::ChatReactionKinds&&!social.findChild<QLabel*>("pgn-social-status")->text().contains("Unable"),"A message with twenty kinds of reactions and long names makes the page refuse the channel: "+social.findChild<QLabel*>("pgn-social-status")->text());
       check(social::validReactions(many)&&[&]{auto more=many;more.append({QString("x"),"Bo",QString("1"),false,{},{}});return !social::validReactions(more);}()
             &&[&]{auto odd=many;odd[0].names.removeLast();return !social::validReactions(odd);}()&&[&]{auto long_=many;long_[0].label=QString(social::ChatReactionLabel+1,'a');return !social::validReactions(long_);}(),"The bounds of the reactions of a message are not the ones the chat sends");}
      records[10].reactions.reset();social.refresh();settle(80);sent.clear();}   // the trials that follow count what they send themselves
     // A link's card under its message: it takes room, and a click on it opens the link like a click on the link.
     {const QString target=records[10].id;const auto rowHigh=[&]{return list->visualItemRect(list->item(rowOf(target))).height();};const int plain=rowHigh();
      social::LinkPreview told;told.id="carrier";told.url="https://www.youtube.com/watch?v=abc";told.title="A record prime gap";told.description="How it was found";told.site="YouTube";
      records[10].preview=told;social.refresh();settle(80);
      check(!list->previewRectOf(target).isEmpty()&&rowHigh()>=plain+80,"A link's card is not shown under its message");
      list->scrollToItem(list->item(rowOf(target)),QAbstractItemView::PositionAtCenter);settle();const QRect at=list->previewRectOf(target);
      QString opened;const auto usual=list->linkActivated;list->linkActivated=[&](QString url){opened=url;};
      const QPointF p=at.center();const QPointF global=list->viewport()->mapToGlobal(p);
      QMouseEvent down(QEvent::MouseButtonPress,p,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&down);
      QMouseEvent released(QEvent::MouseButtonRelease,p,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&released);settle();
      list->linkActivated=usual;check(opened==told.url,"A click on a link's card does not open its link");
      // The card's picture: a small JPEG as a Horizon makes them is shown; one made large to weigh on every reader's
      // memory is not read at all, and many cards never keep more than a few pictures in memory.
      {const auto* cards=static_cast<const T*>(list->itemDelegate());
       const auto jpegOf=[](int w,int h){QImage image(w,h,QImage::Format_RGB32);image.fill(Qt::darkCyan);QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"JPEG",40);return bytes;};
       auto small=told;small.id="small";small.jpeg=jpegOf(160,90);auto huge=told;huge.id="huge";huge.jpeg=jpegOf(640,640).left(social::preview::MaxJpeg);auto wide=told;wide.id="wide";wide.jpeg=jpegOf(336,96);
       auto broken=told;broken.id="broken";broken.jpeg=QByteArray("\xff\xd8\xff")+QByteArray(500,'x');
       check(small.jpeg.size()<=social::preview::MaxJpeg&&!cards->picture(small).isNull()&&cards->picture(small).width()==160,"A card does not show the small picture a Horizon makes");
       check(cards->picture(huge).isNull()&&cards->picture(wide).isNull()&&cards->picture(broken).isNull(),"A card reads a picture larger than a Horizon makes, or bytes that are no picture");
       for(int n=0;n<2000;++n){auto each=small;each.id=QString::number(n);if(cards->picture(each).isNull()){check(false,"One of many cards lost its picture");break;}}
       check(!cards->picture(small).isNull(),"After many cards a picture is no longer shown");}
      records[10].preview.reset();social.refresh();settle(80);check(list->previewRectOf(target).isEmpty()&&rowHigh()==plain,"A card stays when its message no longer has one");}
     // Arrow up in the empty box.
     auto* box=social.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");QString lastMine,lastText;for(const auto& e:records)if(e.authorId=="a"){lastMine=e.id;lastText=e.body;}
     box->setPlainText("Something being written");{QKeyEvent up(QEvent::KeyPress,Qt::Key_Up,Qt::NoModifier);QApplication::sendEvent(box,&up);}settle();
     check(!editing(),"Arrow up in a box that holds text started a correction");
     box->clear();settle();{QKeyEvent up(QEvent::KeyPress,Qt::Key_Up,Qt::NoModifier);QApplication::sendEvent(box,&up);}settle();
     check(editing()&&editing()->toPlainText()==lastText&&!lastMine.isEmpty(),"Arrow up in the empty box does not open one's last message for correction");
     emit escape->activated();settle();check(!editing(),"The correction started from the keyboard cannot be left");}
    social.replyToMessage(records[10].id);
    check(replyBar->isVisible()&&target->text().startsWith("Replying to ")&&target->text().contains("Synthetic message 10"),"Starting a reply did not show whom and what is answered");
    social.findChild<QPushButton*>("pgn-social-reply-cancel")->click();check(!replyBar->isVisible(),"The reply could not be cancelled");
    auto* body=social.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");body->setPlainText("Not an answer");social.findChild<QPushButton*>("pgn-social-send-0")->click();
    check(sent.size()==1&&sent[0].parents.isEmpty(),"A cancelled reply still named an original");
    social.replyToMessage(records[10].id);body->setPlainText("An answer");social.findChild<QPushButton*>("pgn-social-send-0")->click();settle();
    check(sent.size()==2&&sent[1].parents==QStringList{records[10].id}&&!replyBar->isVisible(),"A reply did not name the message it answers, or the replyBar stayed");
    {const auto last=ui::SocialMessageDelegate::row(list->model()->index(list->count()-1,0));
     check(last.replyTo==records[10].id&&!last.replyAuthor.isEmpty()&&last.delivery==social::Delivery::Sending,"The reply on its way does not show what it answers");}
    social.replyToMessage("unknown-id");check(!replyBar->isVisible(),"A reply to a message that is not loaded was started");
    // Links: never opened on a single click.
    QUrl opened;social.openLink=[&](const QUrl& url){opened=url;};
    list->linkActivated("javascript:alert(1)");check(!social.findChild<QMessageBox*>("pgn-social-link-confirm"),"A non-web address was offered for opening");
    list->linkActivated("https://example.org/a?b=1");auto* box=social.findChild<QMessageBox*>("pgn-social-link-confirm");
    check(box&&box->text().contains("https://example.org/a?b=1")&&box->text().contains("Site: example.org")&&opened.isEmpty(),"A link must first show its whole address and its site");
    QAbstractButton* go=nullptr;for(auto* button:box->buttons())if(button->text().contains("Open"))go=button;
    check(go&&box->defaultButton()!=go,"Opening must be a deliberate choice, not the default button");go->click();settle();
    check(opened==QUrl("https://example.org/a?b=1"),"Agreeing did not open the link");
    // Alex, 18 Dec 2026: the members column opens a little wider than the old 204 px, at a fixed width that never
    // follows the longest name; it can be widened by hand, and that width is kept.
    {auto* split=social.findChild<QSplitter*>("pgn-social-members-split");auto* pane=social.findChild<QWidget*>("pgn-social-members-pane");
     check(split&&pane&&pane->width()==240,QString("The members column must open at 240 px, not %1").arg(pane?pane->width():-1));
     social.resize(1100,900);settle();check(pane->width()==240,"The members column must keep its width when the window narrows");social.resize(1366,900);settle();
     split->setSizes({split->width()-split->handleWidth()-320,320});emit split->splitterMoved(split->width()-320,1);settle();
     check(pane->width()==320&&QSettings().value("social/membersWidth").toInt()==320,"A width set by hand must be kept");
     ui::SocialView again(path+".again",services);again.resize(1366,900);again.show();settle(80);
     check(again.findChild<QWidget*>("pgn-social-members-pane")->width()==320,"A new view must open the members column at the width set by hand");}
}
// The chain speaks in the channel: cards from two readings of the leaderboard.
static void cards(){
    using namespace social;
    const auto miner=[](QChar c,QString name,int golds,int height,quint64 merit){Miner m;m.id=QString(64,c);m.name=name;m.acceptedGold.value=QString::number(golds);
        m.lastActivityHeight.value=QString::number(height);if(merit)m.largestGapMerit=RecordedGapMerit{merit,merit>4000};m.largestRecordedGap.value="1200";return m;};
    const auto reading=[](Window window,qint64 start,QVector<Miner> miners){Snapshot s;s.window=window;LeaderboardPeriod period;period.anchor=QString(64,'b');period.height=1000;
        if(start>=0)period.utcStart=start;period.total=miners.size();s.leaderboardPeriod=period;s.miners=miners;return s;};
    ChainCards chain;const QDateTime now=base.addSecs(500);
    const auto a=reading(Window::Day,100,{miner('1',"Ada",2,990,3000),miner('2',"Bo",0,900,2500)});
    check(!chain.observe(nullptr,a,now)&&chain.cards().isEmpty(),"A first reading has nothing to compare with: no card");
    const auto b=reading(Window::Day,100,{miner('1',"Ada",2,990,3000),miner('2',"Bo",1,1001,2500)});
    check(chain.observe(&a,b,now)&&chain.cards().size()==1,"A Gold counted between two readings must make one card");
    {const auto card=chain.cards()[0];check(card.kind==social::ChainCard::Kind::Gold&&card.minerName=="Bo"&&card.minerId==QString(64,'2')&&card.title=="Gold found"
        &&card.text.contains("found a Gold")&&card.text.contains("block 1001")&&card.id.startsWith("card:")&&card.time==now,"The Gold card does not say who and where");}
    check(!chain.observe(&a,b,now)&&chain.cards().size()==1,"The same readings again must not repeat the card");
    const auto allA=reading(Window::AllTime,-1,{miner('1',"Ada",20,990,3000),miner('2',"Bo",7,900,2500)});
    const auto allB=reading(Window::AllTime,-1,{miner('1',"Ada",20,990,3000),miner('2',"Bo",8,1001,2500)});
    check(!chain.observe(&allA,allB,now)&&chain.cards().size()==1,"The same Gold seen through another period must not make a second card");
    // Alex, 20 Dec 2026: the records of all time only.
    auto c=b;c.miners[1].largestGapMerit=RecordedGapMerit{3142,false};
    check(!chain.observe(&b,c,now)&&chain.cards().size()==1,"A best of the day alone must not make a record card");
    {auto allRecord=allB;allRecord.miners[1].largestGapMerit=RecordedGapMerit{3142,false};
    check(chain.observe(&allB,allRecord,now)&&chain.cards().size()==2,"A merit above the best of all time must make a record card");
    const auto card=chain.cards()[1];check(card.kind==social::ChainCard::Kind::MeritRecord&&card.minerName=="Bo"&&card.title.contains("all time")&&card.merit==3142&&card.beaten==3000&&card.gap==1200
        &&card.text.contains("31.42")&&card.text.contains("was 30.00")&&card.text.contains("1200"),"The record card does not give the merit, the gap and what was beaten");
    check(!chain.observe(&allB,allRecord,now)&&chain.cards().size()==2,"The same record must not be told twice");}
    const auto nextDay=reading(Window::Day,200,{miner('2',"Bo",5,1100,9000)});
    check(!chain.observe(&c,nextDay,now)&&chain.cards().size()==2,"Readings of two different days must not be compared");
    {auto behind=c;behind.miners[1].acceptedGold.value="0";behind.leaderboardPeriod->height=900;
     check(!chain.observe(&c,behind,now)&&chain.cards().size()==2,"A node still catching up must not take a card back");}
    auto taken=c;taken.miners[1].acceptedGold.value="0";
    check(chain.observe(&c,taken,now)&&chain.cards().size()==1&&chain.cards()[0].kind==social::ChainCard::Kind::MeritRecord,"A Gold the chain took back must lose its card");
    auto allC=allB;allC.miners.append(miner('3',"Cy",0,1002,0));allC.leaderboardPeriod->total=3;
    check(chain.observe(&allB,allC,now)&&chain.cards().last().kind==social::ChainCard::Kind::NewMiner&&chain.cards().last().minerName=="Cy","A miner new to the whole leaderboard must be welcomed");
    {ChainCards quiet;auto part=allC;part.leaderboardPeriod->total=500;auto more=part;more.miners.append(miner('4',"Di",0,1003,0));
     check(!quiet.observe(&part,more,now),"A miner entering a partly loaded leaderboard is not a new miner");
     auto empty=reading(Window::Day,300,{miner('1',"Ada",0,1,0)});auto first=empty;first.miners[0].largestGapMerit=RecordedGapMerit{900,false};
     check(!quiet.observe(&empty,first,now),"The first merit of a period beats nothing: no record card");}
    // Alex, 19 Dec 2026: a restart for an update must not erase the cards, nor bring them back twice.
    {ChainCards reborn;reborn.restore(chain.toJson());
     check(reborn.cards().size()==chain.cards().size()&&reborn.cards()[0].id==chain.cards()[0].id&&reborn.cards()[0].title==chain.cards()[0].title
        &&reborn.cards()[0].time==chain.cards()[0].time&&reborn.cards()[0].minerName==chain.cards()[0].minerName,"The cards read back after a restart differ from the ones saved");
     auto record=allC;record.miners[1].largestGapMerit=RecordedGapMerit{3142,false};
     check(!reborn.observe(&allC,record,now)&&reborn.cards().size()==chain.cards().size(),"A record already told before the restart must not come back as a second card");
     auto saved=chain.toJson();auto old=saved[0].toObject();old["window"]=int(Window::Day);old["id"]="card:merit:old";
     {QJsonArray before;before.append(old);ChainCards updated;updated.restore(before);check(updated.cards().isEmpty(),"A saved record of one day must leave the chat");}
     QJsonArray junk;junk.append(QJsonObject{{"kind",9},{"id","card:x"},{"window",0}});junk.append(QJsonObject{{"kind",0},{"id","evil"},{"window",0}});
     ChainCards guarded;guarded.restore(junk);check(guarded.cards().isEmpty(),"A damaged card file must not draw cards");}
    // In the conversation, a card stands alone between messages.
    TimelineInput in;in.zone=QTimeZone::utc();in.self="a";in.entries={entry(1,"b",0),entry(2,"b",600)};in.cards=chain.cards();
    const auto rows=timeline(in);
    check(rows.size()==4&&rows[1].kind==TimelineRow::Kind::Card&&rows[2].kind==TimelineRow::Kind::Card&&rows[1].groupStart&&rows[3].groupStart&&rows[1].cardTitle.startsWith("Merit record")&&rows[1].author=="Bo",
          "Cards must sit at their time in the conversation, and the next message must show its author again");
}
// The column of people: groups, and presence read from the chain.
static void members(){
    using namespace social;
    MembersInput in;in.self="a";
    in.participants={{"a","Ada","You",{}},{"b","Bo","Last message 10:00 UTC",{}},{"c","Cy","Last message 09:00 UTC",{"mod"}}};
    Miner ada;ada.id=QString(64,'1');ada.name="Ada rig";ada.profileScript="a";ada.lastActivityHeight.value="990";
    Miner bo;bo.id=QString(64,'2');bo.name="Bo rig";PublicIdentity keys;keys.signingScripts={"b","b2"};bo.publicIdentity=keys;bo.lastActivityHeight.value="900";
    Miner dee;dee.id=QString(64,'3');dee.name="Dee";dee.profileScript="d";dee.lastActivityHeight.value="1000";
    Miner eve;eve.id=QString(64,'4');eve.name="Eve";eve.lastActivityHeight.value="10";
    in.miners={ada,bo,dee,eve};in.tip=1000;in.roles={{"mod","Moderators",5,{},false}};
    auto rows=memberRows(in);
    check(rows.size()==7&&memberCount(rows)==4,"The column must list the three writers and the silent miner at work, under three titles");
    check(rows[0].heading&&rows[0].title=="Moderators"&&rows[0].count==1&&rows[1].id=="c","A role must come first, with its people");
    check(rows[2].heading&&rows[2].title=="Mined recently"&&rows[2].count==2,"Miners with work in the last blocks must be grouped as having mined recently");
    check(rows[3].id=="a"&&rows[3].self&&rows[3].mining&&rows[3].minerId==ada.id&&rows[3].status==QStringLiteral("last work 10 blocks ago"),"The reader comes first in their group, with what the chain shows");
    check(rows[4].id=="d"&&rows[4].name=="Dee"&&rows[4].mining&&rows[4].status==QStringLiteral("worked in the latest block"),"A miner at work who never wrote here must still be in the room");
    check(rows[5].heading&&rows[5].title=="In the conversation"&&rows[5].count==1,"Writers the chain does not show at work have their own group");
    check(rows[6].id=="b"&&!rows[6].mining&&rows[6].minerId==bo.id&&rows[6].status=="Last message 10:00 UTC","A writer known as a miner by one of their keys must be linked to that miner, without being called mining");
    in.tip=-1;check(memberRows(in)==rows,"Without the leaderboard height, the most recent recorded work stands for the tip");
    in.miners.clear();rows=memberRows(in);
    check(rows.size()==5&&rows[2].title=="In the conversation"&&rows[3].id=="a"&&rows[3].status=="you"&&!rows[3].mining,"Without chain data nobody may be shown as mining");
    in.participants.clear();in.roles.clear();check(memberRows(in).isEmpty(),"An empty room has no rows");
    // 24 Dec 2026: the three owners read "Miner a432...57e6" and a miner paid in the last blocks "No recent message".
    const QString ben="0014"+QString(40,'5'),rob="0014"+QString(40,'a');
    Miner old;old.id=QString(64,'5');old.name="Benxy";old.lastActivityHeight.value="700";
    Miner now=old;now.name=publicIdentityDisplayName(old.id);now.lastActivityHeight.value="970";
    MinersKnown known;addRanking(known,{old},700);addRanking(known,{now},972);
    check(known.miners.size()==1&&known.tip==972&&known.miners[0].name=="Benxy"&&known.miners[0].lastActivityHeight.value==QString("970"),"Two rankings of a miner must give their name and their most recent work");
    MembersInput owners;owners.participants={{ben,ben,"No recent message",{"@owner"}},{rob,rob,"No recent message",{"@owner"}}};owners.roles={{"@owner","Owners",100,{},false}};
    owners.miners=known.miners;owners.tip=known.tip;owners.minerIds.insert(ben,old.id);rows=memberRows(owners);
    check(rows.size()==3&&rows[0].title=="Owners"&&rows[0].count==2,"The owners must stay one group");
    for(const auto& row:rows)if(row.id==ben)check(row.name=="Benxy"&&row.mining&&row.minerId==old.id&&row.status==QStringLiteral("last work 2 blocks ago"),"An owner the node names by their script must take the name and the work of their miner");
        else if(row.id==rob)check(row.name==rob&&!row.mining&&row.status=="No recent message","A person no ranking knows keeps their script: nothing is invented");
    check(presenceDue(100,100,"b","a")&&!presenceDue(99,100,"b","a")&&!presenceDue(100,100,"a","a")&&presenceDue(100,100,{},"a"),"The ranking must be read again at each new block, and only then");
}
// Channels: each has its own conversation, and shows what waits there.
static void channels(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};
    QMap<QString,QVector<social::Entry>> records;QVector<social::SendRequest> sent;int serial=100;
    social::Services services;
    bool miningGone=false;   // an owner deleted the second channel: the node no longer lists it and answers for the first
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";
        s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        s.channel=request.channel.isEmpty()||(miningGone&&request.channel=="mining")?"global":request.channel;s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');
        QVector<social::Channel> directory{{"global","general","Everything"},{"mining","mining","Rigs"}};if(miningGone)directory.removeLast();
        for(auto& channel:directory)if(request.readMarks.contains(channel.id))for(const auto& e:records[channel.id])
            if(e.authorId!="a"&&e.createdUtc.toMSecsSinceEpoch()>request.readMarks[channel.id])++channel.unread;
        s.participants=QVector<social::Participant>{{"a","Ada","You",{}},{"b","Bo","Last message 10:00 UTC",{}}};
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
        auto* people=social.findChild<QListWidget*>("pgn-social-chat-members");
        check(people&&people->count()==3&&!(people->item(0)->flags()&Qt::ItemIsEnabled)&&people->item(0)->text()==QString::fromUtf8("In the conversation — 2"),"The people column has no group title with its count");
        check(people->item(1)->data(Qt::UserRole).toString()=="a"&&people->item(1)->data(ui::MemberSelfRole).toBool()&&!people->item(1)->data(ui::MemberMiningRole).toBool()
              &&people->item(2)->text().startsWith("Bo")&&people->item(2)->text().contains("Last message"),"The people column does not list the reader first, then the others");
        auto* firstPerson=people->item(1);
        auto* first=rail->item(0);settle(20);
        say("mining","A new rig is hashing");say("mining","And a second one");social.refresh();settle();
        check(rail->item(1)->data(ui::ChannelUnreadRole).toInt()==2&&social.unreadTotal()==2&&announced==2,"Messages in another channel are not counted as unread");
        check(rail->item(0)==first&&people->item(1)==firstPerson,"A refresh recreated the channel rail or the people column");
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
    // The channel being read is deleted by an owner: the page moves to a channel that exists and says why, instead of
    // refusing the node's answer and staying on an error (found by the two-screen trial, 24 Dec 2026).
    {rail->setCurrentRow(1);emit rail->itemClicked(rail->item(1));settle(120);auto* title=again.findChild<QLabel*>("pgn-social-global-channel");auto* why=again.findChild<QLabel*>("pgn-social-send-reason-0");auto* state=again.findChild<QLabel*>("pgn-social-status");
     check(title&&why&&state&&title->text().contains("mining"),"The second channel is not the one read");
     miningGone=true;again.refresh();settle(300);
     check(rail->count()==1&&title->text().contains("general")&&!state->text().contains("Unable")&&why->text().contains("mining was deleted"),"A page whose channel was deleted stays on an error: "+state->text()+" / "+why->text());
     miningGone=false;again.refresh();settle(300);check(rail->count()==2&&title->text().contains("general"),"A channel that comes back is not listed again, or the page went back to it by itself");}
    // A reader who arrives after a message was posted still sees it as new (Alex, 10 Dec 2026: Robert in lounge was
    // posted just before Horizon started, and nothing showed it). The last day counts; older history does not.
    {auto e=entry(++serial,"b",0,"Posted an hour before this reader arrived");e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-3600);records["mining"].append(e);
     auto old=entry(++serial,"b",0,"Posted two days ago");old.createdUtc=QDateTime::currentDateTimeUtc().addDays(-2);records["mining"].prepend(old);}
    {int fresh=-1;ui::SocialView newcomer(QFileInfo(path).absolutePath()+"/newcomer/drafts.json",services);newcomer.unreadTotalChanged=[&](int total){fresh=total;};
     newcomer.resize(1366,900);newcomer.show();newcomer.setIdentity(me);settle(80);
     newcomer.refresh();settle(80);  // the first read sets the marks; the next one (the service polls) counts
     auto* seen=newcomer.findChild<QListWidget*>("pgn-social-chat-channels");
     check(seen->item(1)->data(ui::ChannelUnreadRole).toInt()==4&&newcomer.unreadTotal()==4&&fresh==4,
           "A newcomer does not see the last day of a channel as new, or sees older history as new");}
}
// The chat's cards read from the chain's Golds (Alex, 19 Dec 2026): the same for every full node, whatever it saw.
static void chainGoldCards(){
    using social::ChainGold;
    const qint64 monday=QDateTime(QDate(2026,12,14),QTime(0,0),QTimeZone::utc()).toSecsSinceEpoch();
    const QVector<ChainGold> golds{
        {1,"b1",monday+10*3600,"0014aa",25.10},   // first Gold of A: new miner
        {2,"b2",monday+11*3600,"0014bb",26.40},   // first Gold of B: new miner
        {3,"b3",monday+12*3600,"0014aa",31.268},  // 31.27 as Core ranks it; beats every earlier Gold, above 30: all-time record, once
        {4,"b4",monday+86400+3600,"0014aa",28.00},  // first of its day, below 30: a Gold
        {5,"b5",monday+86400+7200,"0014bb",30.50},  // beats the day (28) only: record of the day
        {6,"b6",monday+86400+9000,"0014bb",29.90},  // below 30: never a record
    };
    QHash<QString,QPair<QString,QString>> names{{"0014aa",{"idA","Robert"}},{"0014bb",{"idB","wizz-rtx"}}};
    const auto cards=social::chainCardsFromGolds(golds,names);
    check(cards.size()==6,"One card per Gold");
    check(cards[0].kind==social::ChainCard::Kind::NewMiner&&cards[0].minerName=="Robert"&&cards[1].kind==social::ChainCard::Kind::NewMiner,"A first Gold is a new miner");
    check(cards[2].kind==social::ChainCard::Kind::MeritRecord&&cards[2].title.endsWith("all time")&&cards[2].text.contains("31.27")&&cards[2].text.contains("was 26.40"),
          "A record is told once, under the widest period it beats");
    check(cards[3].kind==social::ChainCard::Kind::Gold&&cards[3].text.contains("block 4"),"A Gold below 30 is a plain Gold");
    {auto ticket=golds;ticket[3].rosettes={1,2,6,14};ticket[3].gap=1332;const auto shown=social::chainCardsFromGolds(ticket,names);
     social::TimelineInput in;in.zone=QTimeZone::utc();in.self="a";in.cards=shown;const auto rows=social::timeline(in);in.cards[3].rosettes={1,2,6,15};const auto later=social::timeline(in);
     check(shown[3].rosettes==QList<int>{1,2,6,14}&&shown[3].gap==1332&&shown[4].gap<0&&rows[3].cardGap==1332&&shown[4].rosettes.isEmpty()&&rows.size()==6&&rows[3].cardRosettes==shown[3].rosettes&&rows[3].stamp()!=later[3].stamp()&&rows[2].stamp()==later[2].stamp(),
           "A card carries the rosettes of its ticket and is drawn again when one is added");}
    check(cards[2].merit==3127&&cards[2].beaten==2640&&cards[3].merit==2800&&cards[3].beaten<0,"A card carries its merit, and a record what it beat");
    check(cards[4].kind==social::ChainCard::Kind::Gold,"The best of a day alone is a plain Gold (Alex, 20 Dec 2026)");
    check(cards[5].kind==social::ChainCard::Kind::Gold,"A merit under 30 sets no record");
    auto shuffled=golds;std::reverse(shuffled.begin(),shuffled.end());
    const auto again=social::chainCardsFromGolds(shuffled,names);
    bool same=again.size()==cards.size();for(int i=0;same&&i<cards.size();++i)same=again[i].id==cards[i].id&&again[i].text==cards[i].text&&again[i].title==cards[i].title;
    check(same,"The cards depend on the chain alone, not on the order it was read");
    check(social::chainCardChannel("records-golds")&&social::chainCardChannel("golds")&&social::chainCardChannel("global")&&!social::chainCardChannel("mining"),"Chain cards belong to their own channels, never to General");
    const auto records=social::chainCardsOf("records-golds",cards),found=social::chainCardsOf("golds",cards);
    check(records.size()==1&&records[0].kind==social::ChainCard::Kind::MeritRecord&&found.size()==5&&social::chainCardsOf("global",cards).size()==1&&social::chainCardsOf("global",cards)[0].id==records[0].id&&records[0].rosettes.isEmpty()&&social::chainCardsOf("mining",cards).isEmpty(),"Merit records in one channel, every other Gold in the other");
    check(social::chainCardsOf("golds",cards,2).size()==2&&social::chainCardsOf("golds",cards,2)[1].id==found[4].id,"A long list keeps its newest cards");
}
// Robert's record ranges: shown in place of the miners, over the same periods; without blocks the view says why.
static void recordRanges(){
    QTemporaryDir dir;ui::SocialView view(dir.filePath("ranges.json"));qint64 asked=-1;QVector<social::RankedRange> rows(2);
    rows[0].owner="0014ee5f";rows[0].points=14;rows[0].counts[0]=1;rows[0].counts[1]=1;rows[0].counts[2]=1;rows[0].start="150474000000000000000";rows[0].end="150474250000000000000";rows[0].ticketNumber="1894";rows[0].merit=28.799;rows[0].targetQ16=1814365;rows[0].time=1797790000;
    rows[1].owner="0014a432";rows[1].points=1;rows[1].counts[3]=1;rows[1].time=1797780000;
    view.resize(1380,820);view.show();view.selectSection(social::Section::Miners);settle();
    auto* table=view.findChild<QTableWidget*>("pgn-social-record-ranges");auto* miners=view.findChild<QTableWidget*>("pgn-social-miners");auto* note=view.findChild<QLabel*>("pgn-social-record-ranges-note");
    check(table&&miners&&note&&!table->isVisible(),"the miners come first");
    view.findChild<QPushButton*>("pgn-social-mode-ranges")->click();settle();check(!table->isVisible()&&note->text().contains("full node"),"without blocks the view says why");
    view.setRankedRangeReader([&](qint64 from)->std::optional<QVector<social::RankedRange>>{asked=from;return from?QVector<social::RankedRange>{}:rows;});settle();
    check(asked==0&&table->isVisible()&&!miners->isVisible()&&table->rowCount()==2,"the ranges take the place of the miners");
    check(table->item(0,2)->text()=="14"&&table->item(0,5)->text()=="1.50474e20"&&table->item(0,11)->text()=="1894"&&table->item(0,7)->text()=="1"&&table->item(1,10)->text()=="1"&&table->item(0,6)->text()=="0","a row tells its range, its ticket, its points and its five rosettes");
    check(table->item(0,1)->text()==ui::meritTargetText(1814365)&&table->item(0,1)->text().contains("27.6")&&table->item(1,1)->text()==QString(QChar(0x2014)),"a range tells the Gold difficulty it was judged by");
    check(table->item(1,5)->text()==QString(QChar(0x2014))&&table->item(1,3)->text()==QString(QChar(0x2014)),"an unknown start or merit is not invented");
    {// Alex 20 Dec 2026, 23:55: the columns both tables share have the same place, the same width and the same titles.
     auto* a=miners->horizontalHeader();auto* b=table->horizontalHeader();bool same=true;
     // Without miners loaded here, the miners' table is not laid out: the Top 100 is held to the formula the miners use.
     const auto shared=ui::leaderboardTextWidths(ui::leaderboardInnerWidth(table),!miners->isColumnHidden(11));
     same=b->sectionSize(0)==shared[0]&&b->sectionSize(1)==shared[1];
     for(const int col:{0,1,6,7,8,9,10})same&=a->visualIndex(col)==b->visualIndex(col)&&(col<6||b->sectionSize(col)==ui::LeaderboardAwardWidth);
     check(same,"Miner, the rosettes Q G S B R and the column after them keep their place and width from Miners to Top 100");
     const auto* ha=static_cast<ui::LeaderboardHeader*>(a);const auto* hb=static_cast<ui::LeaderboardHeader*>(b);
     check(ha->groups.value(1)=="VALIDATED"&&hb->groups.value(1)=="GOLD"&&hb->captions.value(1)=="Difficulty","the Top 100 names the Gold difficulty where the miners have their positions");
     check(table->item(0,7)->data(ui::LeaderboardInkRole).isValid()&&!table->item(0,6)->data(ui::LeaderboardInkRole).isValid(),"a rosette count is coloured, a zero is quiet");
     check(!table->item(0,3)->data(ui::LeaderboardInkRole).isValid()&&table->item(0,3)->data(ui::LeaderboardMeritRole).toULongLong()==2879,"a best merit wears the miners' merit colours, never its rosette's");
     // Alex, 22 Dec 2026: from 30 the Top 100 is painted with the ranking's merit colours, as the miners are.
     const auto painted=[&](QColor ink){table->clearSelection();const auto box=table->visualItemRect(table->item(0,3));const auto image=table->viewport()->grab(box).toImage();
      int hits=0;for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x){const auto c=image.pixelColor(x,y);hits+=std::abs(c.red()-ink.red())<24&&std::abs(c.green()-ink.green())<24&&std::abs(c.blue()-ink.blue())<24;}return hits>4;};
     const auto gold=ui::leaderboardMeritColor(3190,false),neutral=ui::leaderboardMeritColor(2879,false);check(painted(neutral)&&!painted(gold),"a merit below 30 is not neutral");
     auto better=rows;better[0].merit=31.9;view.setRankedRangeReader([&](qint64){return std::optional(better);});settle();check(painted(gold),"a merit from 30 is not painted in the ranking's colours");
     view.setRankedRangeReader([&](qint64 from)->std::optional<QVector<social::RankedRange>>{asked=from;return from?QVector<social::RankedRange>{}:rows;});settle();
     int lastRight=0;for(int col=0;col<12;++col)if(!b->isSectionHidden(col))lastRight=qMax(lastRight,b->sectionViewportPosition(col)+b->sectionSize(col));
     check(lastRight<=table->viewport()->width(),"the Top 100 fits its width");}
    {// Read beside the interface: the rows shown stay until the answer, one reading at a time, the last request wins.
     QList<ui::SocialView::RankedRangeAnswer> waiting;
     view.setRankedRangeAsyncReader([&](qint64,ui::SocialView::RankedRangeAnswer done){waiting.append(std::move(done));});settle();
     check(waiting.size()==1&&table->isVisible()&&table->rowCount()==2,"the rows shown stay while the Top 100 is read");
     view.refreshRankedRanges();view.refreshRankedRanges();check(waiting.size()==1,"one reading of the Top 100 at a time");
     auto one=rows;one.removeLast();waiting.takeFirst()(std::optional(one),true);settle();
     check(waiting.size()==1&&table->rowCount()==2,"a request made during a reading is read once more, the late answer is not shown");
     waiting.takeFirst()(std::optional(one),true);settle();check(waiting.isEmpty()&&table->rowCount()==1,"the last answer of the Top 100 is shown");
     view.refreshRankedRanges();check(waiting.size()==1,"the Top 100 is read again when asked");
     waiting.takeFirst()({},false);settle();check(table->isVisible()&&table->rowCount()==1,"a reading that failed keeps the rows shown");
     view.setRankedRangeAsyncReader({});settle();check(table->rowCount()==2,"without it the first reader answers at once");}
    if(qEnvironmentVariableIsSet("PGN_RANGES_PICTURE"))check(view.grab().save(qEnvironmentVariable("PGN_RANGES_PICTURE")),"The Top 100 picture was not written");
    {// Alex 20 Dec 2026, 23:30: under its rows the Top 100 had a white background; it has the miners' dark one.
     const auto empty=table->viewport()->grab().toImage();const auto below=empty.pixelColor(empty.width()/2,empty.height()-8);
     check(empty.height()>table->rowViewportPosition(1)+120&&below.lightness()<60,"the empty part of the Top 100 is dark like the miners' table");}
    view.findChild<QPushButton*>("pgn-social-period-today")->click();settle();const auto now=QDateTime::currentSecsSinceEpoch();
    check(asked%86400==0&&asked<=now&&asked>now-2*86400&&!table->isVisible()&&note->text().startsWith("No range"),"the period is passed on and an empty one is said");
    view.findChild<QPushButton*>("pgn-social-mode-miners")->click();settle();check(!note->isVisible()&&!view.findChild<QLineEdit*>("pgn-social-search-3")->isHidden(),"the miners come back");
    using W=social::Window;const qint64 at=1797790000; // Sunday 20 Dec 2026, 17:26:40 UTC
    check(social::leaderboardWindowStart(W::AllTime,at)==0&&social::leaderboardWindowStart(W::Hour,at)==at-at%3600&&social::leaderboardWindowStart(W::Day,at)==at-at%86400,"hour and day starts");
    for(const auto w:{W::Hour,W::Day,W::Week,W::Month}){const auto start=social::leaderboardWindowStart(w,at);const auto end=social::leaderboardWindowEnd(w,start);check(end&&start<=at&&at<*end,"a period does not hold the present");}
}
// Alex, 23 Dec 2026: an opening shows the channels and the last messages read, before the node answers.
static void savedChat(const QString& folder){
    const social::Identity me{QString(64,'a'),"a"};
    QVector<social::Entry> records;for(int n=0;n<60;++n)records.append(entry(n,n%2?"a":"b",n*400));
    const auto shift=base.secsTo(QDateTime::currentDateTimeUtc())-60*400-60;for(auto& e:records)e.createdUtc=e.createdUtc.addSecs(shift);
    {   // The file: the last 100 messages of a channel, nothing of another profile or chain, nothing unread.
        social::ChatCache cache;QVector<social::Entry> many;for(int n=0;n<130;++n)many.append(entry(n,"b",n));
        social::chat_cache::remember(cache,"a","global",{{"global","Global",{},7},{"lounge","Lounge",{}}},many);
        check(cache.messages.value("global").size()==100&&cache.messages.value("global").first().id==many[30].id&&cache.channels.first().unread==0,"the chat kept is not the last 100 messages, read");
        const auto bytes=social::chat_cache::bytes(cache,me.genesis);
        check(!bytes.isEmpty()&&bytes==social::chat_cache::bytes(cache,me.genesis)&&bytes.size()<=social::chat_cache::maxBytes,"the same chat does not give the same bytes");
        const auto back=social::chat_cache::parse(bytes,me.genesis,"a");
        check(back&&back->channels.size()==2&&back->channel=="global"&&back->messages.value("global").size()==100&&back->messages.value("global").last().body==many.last().body&&back->messages.value("global").last().createdUtc==many.last().createdUtc,"the chat kept is not read back as it was");
        check(!social::chat_cache::parse(bytes,me.genesis,"b")&&!social::chat_cache::parse(bytes,QString(64,'b'))&&!social::chat_cache::parse("{}",me.genesis),"a chat of another profile or chain was accepted");
        social::chat_cache::remember(cache,"a","global",{{"lounge","Lounge",{}}},many);check(cache.messages.isEmpty(),"the messages of a channel that is gone were kept");
    }
    bool hold=false;QVector<std::function<void()>> held;int unread=-1;
    social::Services services;
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";
        s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        s.channel="global";s.channels=QVector<social::Channel>{{"global","Global",{}}};s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');
        s.entries=records;if(hold)held.append([&services,request,reply]{services.read(request,reply);});else reply(s,{});
    };
    const auto file=social::chat_cache::path(folder+"/leaderboard",me.genesis,me.subject);
    {ui::SocialView first(folder+"/drafts.json",services);first.setLeaderboardCacheScope(folder+"/leaderboard",me.genesis);first.resize(1366,900);first.show();first.setIdentity(me);settle(80);}
    QThreadPool::globalInstance()->waitForDone();
    QFile written(file);check(written.open(QIODevice::ReadOnly),"the chat read from the node was not kept");
    const auto bytes=written.readAll();const auto kept=social::chat_cache::parse(bytes,me.genesis,me.subject);
    check(kept&&kept->channels.size()==1&&kept->messages.value("global").size()==60,"the chat kept is not the one the node gave");
    check(!bytes.contains("draft")&&!bytes.contains("pending")&&!bytes.contains("token")&&!bytes.contains("key"),"the chat file holds more than published messages");
    hold=true;
    ui::SocialView second(folder+"/drafts.json",services);second.unreadTotalChanged=[&](int total){unread=total;};
    second.setNodeState(ui::SocialView::NodeState::Starting);
    second.setLeaderboardCacheScope(folder+"/leaderboard",me.genesis);second.resize(1366,900);second.show();
    QThreadPool::globalInstance()->waitForDone();settle(80);
    auto* list=static_cast<ui::SocialChatList*>(second.findChild<QListWidget*>("pgn-social-list-0"));
    check(list&&list->count()==60&&second.property("pgn_social_state_0")=="saved","an opening does not show the messages kept before the node answers");
    check(unread==-1&&held.isEmpty(),"the messages kept were counted as unread, or read from a node that is not there");
    second.setIdentity(me);settle(80);
    check(list->count()==60&&held.size()>=1&&unread==-1,"the messages kept left the screen while the node was asked");
    // The node answers: a message is gone there and one is new. Its list replaces the one kept, without a double.
    records.removeFirst();auto next=entry(60,"b",0);next.createdUtc=records.last().createdUtc.addSecs(30);records.append(next);
    hold=false;{const auto asked=held;held.clear();for(const auto& again:asked)again();}settle(80);
    QSet<QString> ids;for(int row=0;row<list->count();++row)ids.insert(ui::SocialMessageDelegate::row(list->model()->index(row,0)).id);
    check(list->count()==60&&ids.size()==60&&!ids.contains("m0000")&&ids.contains("m0060")&&second.property("pgn_social_state_0")!="saved","the node's messages did not replace the ones kept");
    check(unread==-1,"the chat kept raised a count of unread messages");
    // The node stops answering while the chat is open: its last messages stay on screen (Alex, 23 Dec 2026).
    QThreadPool::globalInstance()->waitForDone();
    second.setIdentity({});second.setNodeState(ui::SocialView::NodeState::Silent);settle(80);
    check(list->count()==60&&second.property("pgn_social_state_0")=="saved","the chat was emptied when the node stopped answering");
    QThreadPool::globalInstance()->waitForDone();
}
// A link written in the box: a line above the box says that a preview will be added, and nothing is asked of the
// site while the message is written. The page is asked once the message is posted, and the preview is sent after
// it, as an answer to it. Nothing is asked for other links, for a refused preview, nor when previews are off.
static void linkFlow(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};QVector<social::Entry> records;for(int n=0;n<6;++n){auto e=entry(n,n%2?"a":"b",0);e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-600+n*30);records.append(e);}
    QVector<social::SendRequest> sent;QVector<std::function<void(social::SendResult)>> answers;QStringList asked;std::function<void(std::optional<social::LinkPreview>)> told;
    social::Services services;services.sendChat=[&](social::SendRequest request,std::function<void(social::SendResult)> done){sent.append(request);answers.append(std::move(done));};
    services.linkPreview=[&](QString url,std::function<void(std::optional<social::LinkPreview>)> done){asked.append(url);told=std::move(done);};
    int stops=0;services.linkPreviewStop=[&]{++stops;};
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        s.channel=request.channel.isEmpty()?QString("global"):request.channel;s.channels=QVector<social::Channel>{{"global","Global",{}},{"mining","Mining",{}}};s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');if(s.channel=="global")s.entries=records;reply(s,{});};
    ui::SocialView social(path,services);social.resize(1366,900);social.show();social.setIdentity(me);settle(80);
    auto* box=social.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");auto* send=social.findChild<QPushButton*>("pgn-social-send-0");
    auto* bar=social.findChild<QWidget*>("pgn-social-link-bar");auto* words=social.findChild<QLabel*>("pgn-social-link-text");auto* drop=social.findChild<QPushButton*>("pgn-social-link-drop");
    check(box&&send&&bar&&words&&drop&&!bar->isVisible()&&social.linkPreviews(),"The line about a link's preview has no place above the box");
    const QString link="https://www.youtube.com/watch?v=abc";social::LinkPreview found;found.url=link;found.title="A record prime gap";found.description="How it was found";found.site="YouTube";
    const auto answer=[&](int n,const QString& id){social::SendResult r;r.identity=sent[n].identity;r.channel=sent[n].channel;r.requestId=sent[n].requestId;r.outcome=social::SendOutcome::Posted;r.messageId=id;answers[n](r);};
    // Any other link: no line. A link of a listed site: a line of words, and nothing is asked of the site, however
    // long the message is being written.
    box->setPlainText("See https://example.org/page and http://www.youtube.com/watch?v=abc");settle(1100);check(asked.isEmpty()&&!bar->isVisible(),"A line is shown, or a page asked, for a link whose site is not listed");
    box->setPlainText("See "+link);settle(1100);check(asked.isEmpty()&&bar->isVisible()&&words->text()=="A preview of youtube.com will be added when you send.","Nothing says that a preview will be added, or the site is not named as the link names it");
    box->setPlainText("See "+link+" tonight");settle(3000);check(asked.isEmpty()&&bar->isVisible(),"The page of a link is asked while its message is still being written");
    // Sent: the message goes first; its page is asked only once it is posted; the preview follows as an answer to it.
    send->click();settle();check(sent.size()==1&&sent[0].bbcode.contains(link)&&sent[0].parents.isEmpty()&&!bar->isVisible()&&asked.isEmpty(),"The message did not go first, the line stayed above the box, or the page was asked before the message was posted");
    answer(0,"posted-1");settle();check(asked==QStringList{link}&&sent.size()==1,"The page of a link that was sent is not asked once its message is posted");
    told(found);settle();check(sent.size()==2&&sent[1].parents==QStringList{"posted-1"}&&sent[1].channel==sent[0].channel&&sent[1].side&&!sent[0].side,"The preview does not follow its message as an answer to it, beside the channel");
    {const auto back=social::preview::decode(sent[1].bbcode);check(back&&back->url==link&&back->title==found.title&&back->description==found.description,"What follows the message is not the preview of its page");}
    // The cross: this link goes without a preview, and its site is never asked.
    box->setPlainText("Again "+link);settle(1100);check(bar->isVisible(),"A second message with a link is not announced");
    drop->click();settle();check(!bar->isVisible(),"The preview cannot be refused");
    box->setPlainText("Again "+link+" please");settle(1100);check(!bar->isVisible(),"A refused preview comes back while the message is written");
    send->click();settle();answer(2,"posted-2");settle();check(sent.size()==3&&asked.size()==1,"A page was asked, or a preview sent, for a link whose preview was refused");
    // Sent at once, before the line even shows: the preview follows all the same, and its page is asked after the post.
    box->setPlainText("Quick "+link);send->click();settle();check(sent.size()==4&&asked.size()==1,"The page of a link sent at once is asked before its message is posted");
    answer(3,"posted-3");settle();check(sent.size()==4&&asked.size()==2,"A link sent at once is not prepared");
    told(found);settle();check(sent.size()==5&&sent[4].parents==QStringList{"posted-3"}&&social::preview::decode(sent[4].bbcode),"The preview of a link sent at once never follows");
    // A page that tells nothing, or tells of another link: no preview.
    box->setPlainText("Empty "+link);send->click();settle();answer(5,"posted-4");settle();told(std::nullopt);settle();check(sent.size()==6&&asked.size()==3,"A preview was sent for a page that tells nothing");
    {auto other=found;other.url="https://www.youtube.com/watch?v=other";box->setPlainText("Other "+link);send->click();settle();answer(6,"posted-5");settle();told(other);settle();check(sent.size()==7&&asked.size()==4,"A preview of another link was sent");}
    // Turned off while a page is being read: the reading is cut and its answer is not sent. Off: no line, nothing
    // asked. On again: the line is back, and still nothing is asked.
    box->setPlainText("Late "+link);send->click();settle();answer(7,"posted-6");settle();check(asked.size()==5&&stops==0,"The page of a posted link is not asked");
    social.setLinkPreviews(false);check(stops==1&&!QSettings().value("social/linkPreviews",true).toBool(),"Turning previews off does not cut the page being read");
    told(found);settle();check(sent.size()==8,"A preview is sent although previews were turned off while its page was read");
    box->setPlainText("Off "+link);settle(1100);check(!bar->isVisible(),"A line is shown although previews are turned off");
    send->click();settle();answer(8,"posted-7");settle();check(asked.size()==5&&sent.size()==9,"A page is asked although previews are turned off");
    box->setPlainText("On "+link);settle(1100);social.setLinkPreviews(true);settle();check(bar->isVisible()&&asked.size()==5,"Previews cannot be turned on again, or turning them on asks a page");
    // The box's own menu holds the choice.
    {QContextMenuEvent open(QContextMenuEvent::Mouse,QPoint(8,8),box->viewport()->mapToGlobal(QPoint(8,8)));QApplication::sendEvent(box->viewport(),&open);settle(80);
     auto* menu=social.findChild<QMenu*>("pgn-social-draft-menu");QAction* choice=nullptr;if(menu)for(auto* action:menu->actions())if(action->objectName()=="pgn-social-link-previews")choice=action;
     check(menu&&choice&&choice->isCheckable()&&choice->isChecked()&&menu->actions().size()>3,"The message box's menu does not hold the choice about link previews, or lost its usual entries");
     choice->trigger();check(!social.linkPreviews(),"The menu's choice does not turn link previews off");menu->close();settle(80);social.setLinkPreviews(true);}
    // Another channel: the preview above the box was for the words left behind; it comes back with them.
    {auto* rail=social.findChild<QListWidget*>("pgn-social-chat-channels");check(rail,"The chat has no rail of channels");
     const auto go=[&](const QString& id){if(!rail)return false;for(int r=0;r<rail->count();++r)if(rail->item(r)->data(Qt::UserRole).toString()==id){rail->setCurrentItem(rail->item(r));emit rail->itemClicked(rail->item(r));settle(80);return true;}return false;};
     box->setPlainText("Switch "+link);settle(1100);const int known=int(asked.size());check(bar->isVisible()&&words->text().contains("youtube.com"),"A link written before changing channel is not announced");
     check(go("mining")&&box->toPlainText().isEmpty()&&!bar->isVisible(),"The preview of a link written in another channel stays above the box");
     settle(1100);check(!bar->isVisible()&&asked.size()==known,"A page is asked for a channel whose box is empty");
     check(go("global")&&box->toPlainText().contains(link),"The words left in a channel are not found again");settle(1100);
     check(asked.size()==known&&bar->isVisible(),"Back in the channel, the link left there is not announced again, or its page was asked");}
    box->clear();settle(60);
}
// The search box: typing filters the messages on screen; Enter searches the whole history kept on this computer, and a
// message found there, older than what the screen holds, is shown in its conversation.
static void historySearch(const QString& path){
    const social::Identity me{QString(64,'a'),"a"};QVector<social::Entry> records;for(int n=0;n<360;++n)records.append(entry(n,n%2?"a":"b",n*60));
    QVector<social::ChatSearchRequest> asked;std::function<void(social::ChatSearchResult)> told;QStringList pages;
    social::Services services;services.searchChat=[&](social::ChatSearchRequest request,std::function<void(social::ChatSearchResult)> done){asked.append(request);told=std::move(done);};
    services.read=[&](social::ReadRequest request,social::Services::Reply reply){
        social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section!=social::Section::Chat){reply({},"Synthetic fixture has no leaderboard.");return;}
        s.channel="global";s.channels=QVector<social::Channel>{{"global","Global",{}}};s.chatSend=social::SendAvailability{true,{}};s.chatHistoryGeneration=QString(64,'d');
        if(request.newer){reply(s,{});return;}
        const int end=request.cursor.isEmpty()?int(records.size()):request.cursor.toInt(),begin=qMax(0,end-qMax(1,request.limit));
        if(!request.cursor.isEmpty())pages<<request.cursor;
        for(int n=begin;n<end;++n)s.entries.append(records[n]);if(begin>0)s.nextCursor=QString::number(begin);reply(s,{});};
    ui::SocialView social(path,services);social.resize(1366,900);social.show();social.setIdentity(me);settle(120);
    auto* box=social.findChild<QLineEdit*>("pgn-social-search-0");auto* list=social.findChild<QListWidget*>("pgn-social-list-0");
    check(box&&list&&box->toolTip().contains("Enter")&&box->toolTip().contains("kept on this computer"),"The search box does not say that Enter searches the whole history");
    box->setFocus();box->setText("message 0007");settle(80);
    check(asked.isEmpty(),"Typing in the search box asks the history at every letter");
    {QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(box,&enter);}settle(80);
    check(asked.size()==1&&asked[0].channel=="global"&&asked[0].text=="message 0007"&&asked[0].limit==50&&told,"Enter in the search box does not search the history of the channel kept on this computer");
    social::ChatSearchResult found;found.hits.append({records[7].id,"b","Bo",records[7].createdUtc,records[7].body});found.hits.append({records[300].id,"b","Bo",records[300].createdUtc,records[300].body});found.more=true;
    told(found);settle(80);
    auto* menu=social.findChild<QMenu*>("pgn-social-history-hits");QList<QAction*> hits;if(menu)for(auto* action:menu->actions())if(action->isEnabled())hits.append(action);
    check(menu&&menu->isVisible()&&hits.size()==2&&hits[0]->text().contains("Bo")&&hits[0]->text().contains("Synthetic message 7")&&hits[0]->data().toString()==records[7].id,"What the history holds is not listed under the search box, with its author and its words");
    check(menu->actions().first()->text().contains("2 messages")&&menu->actions().last()->text().contains("Older messages may match"),"The list of what was found does not say how many, or that older ones may match");
    const auto held=[&](const QString& id){for(int row=0;row<list->count();++row)if(list->item(row)->data(Qt::UserRole).toString()==id)return true;return false;};
    check(!held(records[7].id)&&pages.isEmpty(),"The oldest message of the trial is already on screen: the trial proves nothing");
    hits[0]->trigger();menu->close();
    for(int tries=0;tries<200&&!held(records[7].id);++tries)settle(40);
    settle(120);
    check(held(records[7].id)&&pages.size()>=2,"A message found in the history, older than the screen, is not brought to the screen");
    {bool seen=false;for(int row=0;row<list->count();++row)if(list->item(row)->data(Qt::UserRole).toString()==records[7].id)seen=!list->item(row)->isHidden()&&list->viewport()->rect().intersects(list->visualItemRect(list->item(row)));
     check(seen,"A message found in the history is read but not shown in its conversation");}
    // A search answered after the words changed lists nothing.
    box->setText("another");settle(60);{QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(box,&enter);}settle(60);check(asked.size()==2,"A second search is not asked");
    box->setText("changed meanwhile");settle(60);told(found);settle(60);
    {auto* late=social.findChild<QMenu*>("pgn-social-history-hits");check(!late||!late->isVisible(),"The answer to words that are no longer in the box is listed");}
    box->clear();settle(60);
}
int main(int argc,char** argv){
    try{
        if(!test::prepareOffscreen())return 2;
        QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));
        QCoreApplication::setOrganizationName("PGN-test-social-timeline");QSettings().clear();   // the members width starts unset
        QTemporaryDir temp;check(temp.isValid(),"No temporary directory");
        rows();cards();chainGoldCards();members();widget();recordRanges();pointer();view(temp.path()+"/drafts.json");savedChat(temp.path()+"/saved");linkFlow(temp.path()+"/links/drafts.json");historySearch(temp.path()+"/search/drafts.json");channels(temp.path()+"/channels/drafts.json");
        QSettings().clear();std::cout<<"social timeline: "<<checks<<" checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
}
