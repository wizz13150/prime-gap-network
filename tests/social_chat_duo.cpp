#undef NDEBUG
// Two members talk through the real chat: two chat pages of Horizon, each on its own real chat service, both reading
// one node (a fake one, inside this program, with a fake wallet). Every gesture is a click or a key sent to the page,
// as a person would; after each step a picture of the two pages side by side is saved, and what was measured is
// printed. Nothing is signed for real and nothing leaves this program.   Usage: pgn-social-chat-duo <folder>
#include "social/social_core_service.h"
#include "social/social_governance.h"
#include "social/social_link_preview.h"
#include "social/social_signing_contract.h"
#include "ui/social_view.h"
#include "ui/social_chat_list.h"
#include "ui/social_emoji_picker.h"
#include "ui/social_link_fetcher.h"
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QHoverEvent>
#include <QInputDialog>
#include <QLineEdit>
#include <QPointer>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <ctime>
#include <cstdio>
#include <functional>
#include <memory>
using namespace pgn;
using namespace pgn::social;
namespace {
using T=ui::SocialMessageDelegate;
QString signature(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toBase64());}
QString digest(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
// How long the pages' own thread works in a row without coming back to its events: for that long, the window does not
// answer. A timer due every 5 ms notes, each time it fires, the processor time that thread used since it last fired (the
// clock would also count the moments when a busy computer gives the processor to another program).
#ifdef Q_OS_LINUX
qint64 threadWorkUs(){timespec t{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return qint64(t.tv_sec)*1000000+t.tv_nsec/1000;}
#else
qint64 threadWorkUs(){return 0;}
#endif
struct Beat { qint64 last{},worst{},ever{};int everStep{};
    void tick(){const qint64 now=threadWorkUs();worst=qMax(worst,now-last);last=now;}
    qint64 read(int step){tick();const qint64 ms=worst/1000;if(ms>ever){ever=ms;everStep=step;}return ms;}
    void again(){last=threadWorkUs();worst=0;} };
void pump(int ms){QElapsedTimer clock;clock.start();do{QCoreApplication::processEvents();QThread::msleep(4);}while(clock.elapsed()<ms);}
bool until(const std::function<bool()>& done,int ms=12000){QElapsedTimer clock;clock.start();while(!done()&&clock.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(4);}return done();}
QString member(char c){return "0014"+QString(40,c);}
// The node both pages read: it keeps what is submitted and hands it back in order, like the relay of a Core node.
struct Node {
 QString genesis=QString(64,'a'),generation=QString(64,'c');QJsonArray rows;int submitted{};
 CoreSocialCrypto crypto(){return {
  [](QByteArray message,auto done){done(signature(message),{});},
  [](QString,QByteArray message,QString proof,auto done){done(proof==signature(message),proof==signature(message)?QString{}:QString("Test signature mismatch"));}
 };}
 CoreSocialRpc rpc(){return [this](CoreSocialCall call,QJsonArray args,auto done){
  if(call==CoreSocialCall::ReadPeers){done(QJsonObject{{"genesis",genesis},{"relay_peers",QJsonArray{}}},{});return;}
  if(call==CoreSocialCall::SubmitEvent){++submitted;const auto message=args[0].toString().toUtf8();bool found=false;for(const auto& r:rows)if(r.toObject().value("canonical_message")==args[0])found=true;if(!found)add(message,args[1].toString());
   done(QJsonObject{{"genesis",genesis},{"state","accepted_local"},{"reason",""},{"proof_id",digest(message)}},{});return;}
  int cursor=args[1].toInt();const bool reset=args[0].toString()!=generation&&!args[0].toString().isEmpty();if(reset)cursor=0;QJsonArray result;int next=cursor;for(int i=cursor;i<rows.size()&&result.size()<args[2].toInt();++i){result.append(rows[i]);next=i+1;}
  done(QJsonObject{{"genesis",genesis},{"generation",generation},{"records",result},{"next_cursor",next},{"more",next<rows.size()},{"reset",reset}},{});
 };}
 void add(QByteArray message,QString proof={}){rows.append(QJsonObject{{"seq",rows.size()+1},{"canonical_message",QString::fromUtf8(message)},{"signature",proof.isEmpty()?signature(message):proof}});}
 static QJsonObject body(const QJsonValue& row){const auto m=row.toObject().value("canonical_message").toString().toUtf8();return QJsonDocument::fromJson(m.mid(m.indexOf('\n')+1)).object();}
 static bool receipt(const QJsonValue& row){return row.toObject().value("canonical_message").toString().startsWith("PGN/SOCIAL/RECEIPT/1\n");}
 // What the node holds: messages of the channels, signed messages beside them, receipts. (The decisions about the
 // chat travel on a line of their own and are counted apart.)
 static bool ruling(const QString& channel){return channel.startsWith("sys/")&&!channel.startsWith(chatSidePrefix());}
 int count(bool beside,bool receipts)const{int n=0;for(const auto& r:rows){if(receipt(r)!=receipts)continue;const auto channel=body(r).value("channel").toString();if(!receipts&&ruling(channel))continue;if(channel.startsWith(chatSidePrefix())==beside)++n;}return n;}
 int decisions()const{int n=0;for(const auto& r:rows)if(!receipt(r)&&ruling(body(r).value("channel").toString()))++n;return n;}
 QString lastMessage()const{QString id;for(const auto& r:rows){if(receipt(r))continue;const auto b=body(r);if(b.value("channel").toString()=="global")id=b.value("event_id").toString();}return id;}
 QString idOfText(const QString& text)const{QString id;for(const auto& r:rows){if(receipt(r))continue;const auto b=body(r);if(QString::fromUtf8(QByteArray::fromBase64(b.value("bbcode_b64").toString().toLatin1()))==text)id=b.value("event_id").toString();}return id;}
};
int counter=0;
QByteArray eventBy(const Node& node,const QString& who,const QString& channel,const QString& text,qint64 at,const QStringList& parents={}){
 QJsonObject b{{"v",1},{"genesis",node.genesis},{"origin","pgn-social://"+node.genesis},{"sender_script",who},{"signing_address","fixture-"+who.right(4)},{"device",QString(32,who.at(4))},{"channel",channel},{"created_ms",at},
               {"nonce",digest(QByteArray::number(++counter))},{"kind","chat"},{"bbcode_b64",QString::fromLatin1(text.toUtf8().toBase64())},{"parents",QJsonArray::fromStringList(parents)}};
 b.insert("event_id",digest("PGN/SOCIAL/EVENT-ID/1\n"+canonical(b)));return "PGN/SOCIAL/EVENT/1\n"+canonical(b);
}
QString idOf(const QByteArray& message){return QJsonDocument::fromJson(message.mid(message.indexOf('\n')+1)).object().value("event_id").toString();}
QImage drawn(int w,int h,int tint){QImage image(w,h,QImage::Format_RGB32);for(int y=0;y<h;++y)for(int x=0;x<w;++x)image.setPixel(x,y,qRgb((x*3+tint*40)%256,(y*4+tint*70)%256,(x+y+tint*25)%256));return image;}
QByteArray pngOf(const QImage& image){QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"PNG");return bytes;}
// One of the two people: their name, their chat service, their page.
struct Person {
 QString script,name;CoreSocialService* service{};ui::SocialView* view{};ui::SocialChatList* list{};QPlainTextEdit* box{};QLabel* status{};
 QVector<Reaction> under(const QString& id)const{for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id)return T::row(list->model()->index(r,0)).reactions;return {};}
 bool shows(const QString& id)const{for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id)return true;return false;}
 int countOf(const QString& id,const QString& emoji)const{for(const auto& r:under(id))if(r.id==emoji)return r.count.value_or("0").toInt();return 0;}
 bool mine(const QString& id,const QString& emoji)const{for(const auto& r:under(id))if(r.id==emoji)return r.selected;return false;}
 void bring(const QString& id)const{for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id){list->scrollToItem(list->item(r),QAbstractItemView::PositionAtCenter);pump(40);return;}}
 QPoint rowPoint(const QString& id)const{for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id){const QRect at=list->visualItemRect(list->item(r));return QPoint(at.left()+120,at.top()+qMin(16,at.height()/2));}return QPoint(-1,-1);}
};
// The gestures of a person.
void moveTo(QWidget* on,QPoint p){QHoverEvent over(QEvent::HoverMove,p,on->mapToGlobal(p),QPointF(-1,-1));QApplication::sendEvent(on,&over);QMouseEvent move(QEvent::MouseMove,p,on->mapToGlobal(p),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(on,&move);pump(30);}
void clickAt(QWidget* on,QPoint p){moveTo(on,p);QMouseEvent down(QEvent::MouseButtonPress,p,on->mapToGlobal(p),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(on,&down);
 QMouseEvent up(QEvent::MouseButtonRelease,p,on->mapToGlobal(p),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(on,&up);pump(30);}
void rightClickAt(QWidget* on,QPoint p){moveTo(on,p);QContextMenuEvent open(QContextMenuEvent::Mouse,p,on->mapToGlobal(p));QApplication::sendEvent(on,&open);pump(120);}
void typeIn(QWidget* box,const QString& text){box->setFocus(Qt::OtherFocusReason);for(const auto ch:text){QKeyEvent down(QEvent::KeyPress,0,Qt::NoModifier,QString(ch));QApplication::sendEvent(box,&down);QKeyEvent up(QEvent::KeyRelease,0,Qt::NoModifier,QString(ch));QApplication::sendEvent(box,&up);}pump(30);}
void pressKey(QWidget* box,int key,Qt::KeyboardModifiers with=Qt::NoModifier){QKeyEvent down(QEvent::KeyPress,key,with);QApplication::sendEvent(box,&down);QKeyEvent up(QEvent::KeyRelease,key,with);QApplication::sendEvent(box,&up);pump(30);}
QMenu* openMenu(const Person& who,const char* name){QMenu* found=nullptr;for(auto* each:who.view->findChildren<QMenu*>(name))if(each->isVisible())found=each;return found;}
QAction* actionOf(QMenu* menu,const QString& words){if(menu)for(auto* action:menu->actions())if(action->text().contains(words,Qt::CaseInsensitive))return action;return nullptr;}
// (A menu deletes itself once it has closed: nothing of it is touched afterwards without asking whether it is still there.)
void clickAction(QMenu* menu,QAction* action){
 if(!menu||!action)return;const QPointer<QMenu> alive(menu);const QPointer<QAction> entry(action);const QString words=action->text();
 auto done=std::make_shared<bool>(false);const auto heard=QObject::connect(action,&QAction::triggered,qApp,[done]{*done=true;});clickAt(menu,menu->actionGeometry(action).center());pump(80);QObject::disconnect(heard);
 if(!*done&&entry){entry->trigger();if(alive)alive->close();pump(80);std::printf("   (the entry \"%s\" was chosen by the program: the click on the menu did not choose it off screen)\n",qPrintable(words));}}
// A submenu opens when the pointer rests on its entry.
QMenu* openSub(QMenu* menu,QAction* entry){if(!menu||!entry||!entry->menu())return nullptr;moveTo(menu,menu->actionGeometry(entry).center());pump(500);
 if(!entry->menu()->isVisible()){menu->setActiveAction(entry);entry->menu()->popup(menu->mapToGlobal(menu->actionGeometry(entry).topRight()));pump(80);std::printf("   (the submenu was opened by the program: resting the pointer did not open it off screen)\n");}
 return entry->menu();}
}
int main(int argc,char** argv){
 QApplication app(argc,argv);if(argc<2||argc>3){std::fprintf(stderr,"Usage: pgn-social-chat-duo <folder> [reactions|links|manage|sizes]\n");return 2;}
 const QString part=argc>2?QString::fromLocal8Bit(argv[2]):QString("all");
 QCoreApplication::setOrganizationName("pgn-chat-duo");QCoreApplication::setApplicationName("trial");
 const QString out=QString::fromLocal8Bit(argv[1]);QDir().mkpath(out);QTemporaryDir temp;if(!temp.isValid())return 2;
 QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
 Node relay;const QString side=chatSideChannel("global");
 const QString annId=member('a'),bobId=member('b');QHash<QString,QString> names{{annId,"Ann"},{bobId,"Bob"},{member('c'),"Chen"},{member('d'),"Dee"}};
 for(int n=0;n<80;++n)names.insert("0014"+QString("%1").arg(n+1,40,16,QChar('0')),QString("Miner%1").arg(n+1));
 const auto nameOf=[&names](const QString& script){return names.value(script,script);};
 // What a site answers, for the previews: a video, an article whose address holds parentheses, a site that never answers.
 const QString video="https://www.youtube.com/watch?v=abc",article="https://en.wikipedia.org/wiki/Gap_(mathematics)",silent="https://github.com/never/answers";
 QStringList asked;
 ui::SocialLinkFetcher fetcher([&](QUrl url,qint64,std::function<void(ui::LinkAnswer)> done){
  const QString key=url.toString(QUrl::FullyEncoded);asked<<key;ui::LinkAnswer answer;answer.status=200;
  if(key==video){answer.type="text/html";answer.body="<head><meta property=\"og:title\" content=\"A record prime gap, explained\"><meta property=\"og:description\" content=\"How a gap of merit 41 was found and checked twice.\"><meta property=\"og:site_name\" content=\"YouTube\"><meta property=\"og:image\" content=\"https://i.ytimg.com/vi/abc/hq.jpg\"></head>";}
  else if(key=="https://i.ytimg.com/vi/abc/hq.jpg"){answer.type="image/png";answer.body=pngOf(drawn(640,360,1));}
  else if(key==article){answer.type="text/html";answer.body="<head><title>Gap (mathematics) - Wikipedia</title><meta name=\"description\" content=\"In number theory, a prime gap is the difference between two successive prime numbers.\"></head>";}
  else return;   // never answers
  QTimer::singleShot(700,qApp,[done,answer]{done(answer);});},3000);
 const auto make=[&](const QString& script,const QString& name,char device){
  Person p;p.script=script;p.name=name;
  CoreSocialContext context{{relay.genesis,script},"fixture-"+name,QString(32,device),"global","Isolated test"};context.owners={annId};context.ownerMiners.clear();context.decisionsFile=temp.filePath(name+"/decisions.json");
  p.service=new CoreSocialService(context,relay.crypto(),relay.rpc(),temp.filePath(name+"-outbox.json"));
  Services services=p.service->services();const auto read=services.read;
  // Names, as the wallet's public names give them in Horizon.
  services.read=[read,nameOf,script](ReadRequest request,Services::Reply done){read(std::move(request),[nameOf,script,done](Snapshot s,QString error){
   for(auto& e:s.entries){e.author=nameOf(e.authorId);if(e.reactions)for(auto& r:*e.reactions){QStringList told;for(int n=0;n<r.who.size();++n){if(n<r.names.size())r.names[n]=nameOf(r.who[n]);if(told.size()<10)told<<(r.who[n]==script?QString("You"):nameOf(r.who[n]));}
     const int all=r.count.value_or("0").toInt();if(!r.who.isEmpty())r.label=told.join(", ")+(all>told.size()?QString(" and %1 more").arg(all-told.size()):QString{});}}
   if(s.participants)for(auto& one:*s.participants)one.name=nameOf(one.id);for(auto& one:s.people)one.name=nameOf(one.id);done(std::move(s),error);});};
  services.linkPreview=[&fetcher](QString url,std::function<void(std::optional<LinkPreview>)> done){fetcher.fetch(url,std::move(done));};
  p.view=new ui::SocialView(temp.filePath(name+"-drafts.json"),services);p.view->resize(940,660);p.view->show();p.view->setIdentity(context.identity);p.view->selectSection(Section::Chat);
  auto* view=p.view;p.service->changed=[view]{view->refresh();};p.service->start();
  p.list=static_cast<ui::SocialChatList*>(p.view->findChild<QListWidget*>("pgn-social-list-0"));p.box=p.view->findChild<QPlainTextEdit*>("pgn-social-draft-body-0");p.status=p.view->findChild<QLabel*>("pgn-social-status");
  return p;};
 // Earlier in the evening.
 const qint64 start=QDateTime::currentMSecsSinceEpoch()-900000;
 relay.add(eventBy(relay,member('c'),"global","Good evening. Anyone mining tonight?",start));
 const auto found=eventBy(relay,annId,"global","Yes, and ticket 512 just gave a gap of merit 31.4.",start+60000);relay.add(found);const QString gap=idOf(found);
 relay.add(eventBy(relay,member('d'),"global","Nice one! Audited already?",start+120000));
 Person ann=make(annId,"Ann",'1'),bob=make(bobId,"Bob",'2');
 if(!ann.list||!bob.list||!ann.box||!bob.box){std::fprintf(stderr,"FAILED: a chat page has no list or no box\n");return 1;}
 int step=0;Beat beat;QTimer pulse;pulse.setTimerType(Qt::PreciseTimer);QObject::connect(&pulse,&QTimer::timeout,&pulse,[&beat]{beat.tick();});beat.again();pulse.start(5);
 // Enter in the box: the message's id once the node holds it; empty when it never left.
 const auto sendFrom=[&](const Person& who)->QString{const int before=relay.count(false,false);pressKey(who.box,Qt::Key_Return);if(!until([&]{return relay.count(false,false)>before;},10000))return {};return relay.lastMessage();};
 const auto shot=[&](const QString& file,const QString& said){
  pump(120);const qint64 busy=beat.read(step+1);const int gapWide=12,top=26;QImage whole(ann.view->width()+bob.view->width()+gapWide,qMax(ann.view->height(),bob.view->height())+top,QImage::Format_RGB32);whole.fill(QColor("#0b0f14"));QPainter painter(&whole);
  int left=0;for(const Person* one:{&ann,&bob}){
   painter.setPen(QColor("#9fb3c8"));QFont face("Segoe UI");face.setPixelSize(14);face.setBold(true);painter.setFont(face);painter.drawText(QRect(left+8,0,one->view->width()-16,top),Qt::AlignVCenter|Qt::AlignLeft,one->name+(one->script==annId?QString::fromUtf8("  \u00b7  owner"):QString::fromUtf8("  \u00b7  member")));
   painter.drawPixmap(left,top,one->view->grab());
   QList<QWidget*> above;for(auto* each:one->view->findChildren<QMenu*>())if(each->isVisible())above<<each;for(auto* each:one->view->findChildren<QFrame*>("pgn-social-emoji-picker"))if(each->isVisible())above<<each;
   for(auto* each:above)painter.drawPixmap(QPoint(left,top)+each->mapToGlobal(QPoint(0,0))-one->view->mapToGlobal(QPoint(0,0)),each->grab());
   for(auto* each:one->view->findChildren<QDialog*>())if(each->isVisible()){const QPixmap picture=each->grab();painter.drawPixmap(left+(one->view->width()-picture.width())/2,top+qMax(0,(one->view->height()-picture.height())/2),picture);}
   left+=one->view->width()+gapWide;}
  painter.end();const QString path=QString("%1/duo-%2-%3.png").arg(out).arg(++step,2,10,QChar('0')).arg(file);whole.save(path);
  std::printf("STEP %02d %s | %s | longest the pages worked in a row, unable to answer, since the last step: %lld ms | status Ann: \"%s\" | status Bob: \"%s\" | node: %d messages, %d decisions, %d beside, %d receipts (%d of them for what is beside)\n",step,qPrintable(file),qPrintable(said),static_cast<long long>(busy),
   qPrintable(ann.status?ann.status->text():QString{}),qPrintable(bob.status?bob.status->text():QString{}),relay.count(false,false),relay.decisions(),relay.count(true,false),relay.count(false,true)+relay.count(true,true),relay.count(true,true));std::fflush(stdout);beat.again();};
 const auto fail=[&](const char* why){shot("failed",why);std::fprintf(stderr,"FAILED: %s\n",why);std::fflush(stderr);};
 if(!until([&]{return ann.shows(gap)&&bob.shows(gap);},20000)){fail("the conversation never showed on both pages");return 1;}
 shot("start","Both pages show the evening's conversation");
 QElapsedTimer clock;clock.start();QFrame* picker=nullptr;ui::SocialEmojiGrid* grid=nullptr;
 if(part=="all"||part=="reactions"){
 // ---- Reactions, first time: Bob has never reacted. He rests the pointer on Ann's message, clicks the smiling face, picks an emoji.
 bob.bring(gap);moveTo(bob.list->viewport(),bob.rowPoint(gap));pump(150);
 const QRect tool=bob.list->toolRectOf(gap,T::ToolReact);if(tool.isEmpty()){fail("no react action on the message under the pointer");return 1;}
 moveTo(bob.list->viewport(),tool.center());shot("react-hover","Bob rests the pointer on the message: its actions appear, the pointer is on the react action");
 clickAt(bob.list->viewport(),tool.center());pump(200);
 picker=bob.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;
 if(!picker||!picker->isVisible()||!grid){fail("the emoji picker did not open");return 1;}
 shot("react-picker","One click: the emoji picker is open");
 int section=-1;for(int n=0;n<grid->sections().size()&&section<0;++n)if(grid->sections()[n].cells.size()>2&&!grid->sections()[n].title.contains("frequent",Qt::CaseInsensitive))section=n;
 clock.restart();const int besideBefore=relay.count(true,false);
 clickAt(grid,grid->cellRect(section,2).center());pump(60);
 QString first;{const auto now=bob.under(gap);if(!now.isEmpty())first=now.first().id;}
 if(first.isEmpty()){fail("the emoji picked did not show under the message at once");return 1;}
 const qint64 shownMs=clock.elapsed();
 shot("react-shown",QString("Second click: the reaction is under the message on Bob's page %1 ms after the click, before anything is signed (beside the channel: %2 signed message)").arg(shownMs).arg(relay.count(true,false)-besideBefore));
 if(!until([&]{return ann.countOf(gap,first)==1;},15000)){fail("Ann never saw Bob's reaction");return 1;}
 shot("react-seen",QString("Ann's page shows it %1 ms after Bob's click (the reaction waits about a second to travel with others, then each page reads the node every two seconds)").arg(clock.elapsed()));
 // ---- Every day: Ann agrees with one click on the reaction.
 ann.bring(gap);clock.restart();clickAt(ann.list->viewport(),ann.list->reactionRectOf(gap,first).center());
 const bool annOwn=ann.countOf(gap,first)==2&&ann.mine(gap,first);
 if(!until([&]{return bob.countOf(gap,first)==2;},15000)){fail("Bob never saw Ann's reaction");return 1;}
 shot("react-daily",QString("One click on the reaction: Ann's page counts 2 at once (%1), Bob's page %2 ms later").arg(annOwn?"yes":"NO").arg(clock.elapsed()));
 // ---- Clumsy: Bob clicks his reaction twice without meaning to (taken back, put again), then picks a wrong emoji and takes it back at once.
 {const int before=relay.count(true,false);bob.bring(gap);const QPoint at=bob.list->reactionRectOf(gap,first).center();clickAt(bob.list->viewport(),at);const int between=bob.countOf(gap,first);clickAt(bob.list->viewport(),bob.list->reactionRectOf(gap,first).center());
  const int after=bob.countOf(gap,first);pump(3500);
  shot("react-twice",QString("Two clicks in a row on his own reaction: the count went 2, %1, %2; 3.5 seconds later nothing more was signed (%3 new signed message)").arg(between).arg(after).arg(relay.count(true,false)-before));
  moveTo(bob.list->viewport(),bob.rowPoint(gap));pump(100);clickAt(bob.list->viewport(),bob.list->toolRectOf(gap,T::ToolReact).center());pump(200);
  picker=bob.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker&&picker->isVisible()?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;
  if(!grid){fail("the emoji picker did not open the second time");return 1;}
  int where=-1;for(int n=0;n<grid->sections().size()&&where<0;++n)if(grid->sections()[n].cells.size()>7&&!grid->sections()[n].title.contains("frequent",Qt::CaseInsensitive))where=n;
  clickAt(grid,grid->cellRect(where,7).center());pump(60);QString wrong;for(const auto& r:bob.under(gap))if(r.id!=first)wrong=r.id;
  if(wrong.isEmpty()){fail("the second emoji did not show");return 1;}
  shot("react-wrong","Bob picked an emoji he did not mean: it is under the message on his page");
  clickAt(bob.list->viewport(),bob.list->reactionRectOf(gap,wrong).center());pump(3500);
  shot("react-undone",QString("One click on it takes it back: it is gone, and it never travelled (%1 new signed message since the two clicks; Ann's page never showed it: %2)").arg(relay.count(true,false)-before).arg(ann.countOf(gap,wrong)==0?"right":"WRONG"));}
 // ---- Unexpected: Ann keeps the reactions of the channel to the moderators, from the channel's own menu.
 {auto* rail=ann.view->findChild<QListWidget*>("pgn-social-chat-channels");QListWidgetItem* general=nullptr;if(rail)for(int r=0;r<rail->count();++r)if(rail->item(r)->data(Qt::UserRole).toString()=="global")general=rail->item(r);
  if(!general){fail("the rail has no first channel");return 1;}
  const auto settings=[&](bool only,const QString& file,const QString& said){
   rightClickAt(rail->viewport(),rail->visualItemRect(general).center());auto* menu=openMenu(ann,"pgn-social-channel-menu");auto* entry=actionOf(menu,"reacts here");
   if(!menu||!entry){fail("the channel's menu does not lead to who reacts here");return false;}
   if(only)shot("channel-menu","Right click on the channel: its menu, with the entry that leads to who writes and reacts here");
   clickAction(menu,entry);pump(300);QDialog* window=nullptr;for(auto* each:ann.view->findChildren<QDialog*>())if(each->isVisible())window=each;
   auto* few=window?window->findChild<QCheckBox*>("pgn-social-channel-react-restricted"):nullptr;auto* save=window?window->findChild<QPushButton*>("pgn-social-save-channel"):nullptr;auto* roles=window?window->findChild<QListWidget*>("pgn-social-channel-reactors"):nullptr;
   if(!few||!save||!roles){fail("the settings window has no rule about reactions");return false;}
   if(few->isChecked()!=only)few->click();pump(120);
   if(only)for(int r=0;r<roles->count();++r)if(roles->item(r)->text().contains("Moderator",Qt::CaseInsensitive)){const QRect at=roles->visualItemRect(roles->item(r));clickAt(roles->viewport(),QPoint(at.left()+12,at.center().y()));if(roles->item(r)->checkState()!=Qt::Checked)roles->item(r)->setCheckState(Qt::Checked);}
   pump(120);shot(file,said);save->click();pump(1500);window->close();pump(200);return true;};
  if(!settings(true,"channel-rule","The settings window opened on this channel: the switch is on, the moderators are ticked; next click is Save"))return 1;
  const bool closed=until([&]{moveTo(bob.list->viewport(),bob.rowPoint(gap));return bob.list->toolRectOf(gap,T::ToolReact).isEmpty();},15000);
  bob.bring(gap);moveTo(bob.list->viewport(),bob.rowPoint(gap));pump(100);
  shot("react-closed",QString("On Bob's page the react action is no longer offered on the message (%1)").arg(closed?"gone":"STILL THERE"));
  const int before=relay.count(true,false),counted=bob.countOf(gap,first);clickAt(bob.list->viewport(),bob.list->reactionRectOf(gap,first).center());pump(2500);
  shot("react-refused",QString("Bob clicks the existing reaction anyway: the count stays %1 (was %2), nothing is signed (%3), and the status line says why").arg(bob.countOf(gap,first)).arg(counted).arg(relay.count(true,false)-before));
  if(!settings(false,"channel-open","Ann opens the reactions to everyone again: the switch is off; next click is Save"))return 1;
  until([&]{moveTo(bob.list->viewport(),bob.rowPoint(gap));return !bob.list->toolRectOf(gap,T::ToolReact).isEmpty();},15000);}
 // ---- Great number: sixty members put twenty-four kinds of emoji under one message.
 {QStringList kinds;for(uint code=0x1F600;kinds.size()<24;++code)kinds<<QString::fromUcs4(reinterpret_cast<const char32_t*>(&code),1);
  const qint64 at=QDateTime::currentMSecsSinceEpoch();const int before=int(relay.rows.size());
  for(int n=0;n<60;++n){const QString who="0014"+QString("%1").arg(n+1,40,16,QChar('0'));QVector<ReactionMark> marks;for(int k=0;k<4;++k)marks.append({gap,kinds[(n+k*5)%kinds.size()],true});relay.add(eventBy(relay,who,side,chatReactionsText(marks),at+n));}
  clock.restart();const bool all=until([&]{return ann.under(gap).size()>=ChatReactionKinds&&bob.under(gap).size()>=ChatReactionKinds;},20000);const qint64 took=clock.elapsed();
  ann.bring(gap);bob.bring(gap);QString tip;const auto cells=ann.under(gap);if(cells.size()>3)tip=cells[3].label;
  shot("react-many",QString("240 reactions by 60 members, 24 kinds: %1 signed messages on the node; both pages show %2 kinds (the most a message shows) %3 ms later (%4); the names under the fourth one read: %5").arg(relay.rows.size()-before).arg(ann.under(gap).size()).arg(took).arg(all?"complete":"INCOMPLETE").arg(tip));}
 // ---- Crossing: Bob reacts to another message; Ann, an owner, takes his reaction down with a right click; then she removes the message itself.
 {const QString nice=relay.idOfText("Nice one! Audited already?");bob.bring(nice);moveTo(bob.list->viewport(),bob.rowPoint(nice));pump(100);clickAt(bob.list->viewport(),bob.list->toolRectOf(nice,T::ToolReact).center());pump(200);
  picker=bob.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker&&picker->isVisible()?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;if(!grid){fail("the emoji picker did not open the third time");return 1;}
  int where=-1;for(int n=0;n<grid->sections().size()&&where<0;++n)if(grid->sections()[n].cells.size()>4&&!grid->sections()[n].title.contains("frequent",Qt::CaseInsensitive))where=n;clickAt(grid,grid->cellRect(where,4).center());pump(60);
  QString put;{const auto now=bob.under(nice);if(!now.isEmpty())put=now.first().id;}
  if(put.isEmpty()||!until([&]{return ann.countOf(nice,put)==1;},15000)){fail("Ann never saw Bob's second reaction");return 1;}
  ann.bring(nice);rightClickAt(ann.list->viewport(),ann.list->reactionRectOf(nice,put).center());auto* menu=openMenu(ann,"pgn-social-context-0");auto* entry=actionOf(menu,"Remove the reaction of");auto* whose=openSub(menu,entry);
  if(!whose||whose->actions().isEmpty()){fail("a right click on a reaction does not offer to remove it");return 1;}
  moveTo(whose,whose->actionGeometry(whose->actions().first()).center());shot("react-remove-menu",QString("Ann right-clicks Bob's reaction: the menu names whose reaction she may take down (%1)").arg(whose->actions().first()->text()));
  clock.restart();{const QPointer<QMenu> top(menu);clickAction(whose,whose->actions().first());if(top&&top->isVisible())top->close();}
  const bool gone=until([&]{return ann.countOf(nice,put)==0&&bob.countOf(nice,put)==0;},15000);
  shot("react-removed",QString("One click on the name: the reaction is gone from both pages %1 ms later (%2)").arg(clock.elapsed()).arg(gone?"gone":"STILL THERE"));
  // Bob tries to put it back at once: nobody would count it for a minute (what he signs in the minute that follows the
  // removal is taken down with it, in case his clock runs ahead), so his page says so instead of showing it.
  const auto pick=[&]{bob.bring(nice);moveTo(bob.list->viewport(),bob.rowPoint(nice));pump(100);clickAt(bob.list->viewport(),bob.list->toolRectOf(nice,T::ToolReact).center());pump(200);
   picker=bob.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker&&picker->isVisible()?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;
   if(grid){clickAt(grid,grid->cellRect(where,4).center());pump(60);}};
  {const int signedBefore=relay.count(true,false);pick();pump(2500);
   shot("react-too-soon",QString("Bob puts it back at once: his page does not show it (count %1), nothing is signed (%2), and the status line says why").arg(bob.countOf(nice,put)).arg(relay.count(true,false)-signedBefore));}
  // A minute later he reacts again: the removal took one reaction down, it did not silence him.
  pump(59000);bob.bring(nice);moveTo(bob.list->viewport(),bob.rowPoint(nice));pump(100);clickAt(bob.list->viewport(),bob.list->toolRectOf(nice,T::ToolReact).center());pump(200);
  picker=bob.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker&&picker->isVisible()?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;
  if(grid){clickAt(grid,grid->cellRect(where,4).center());pump(60);}
  const bool again=until([&]{return ann.countOf(nice,put)==1;},15000);
  shot("react-again",QString("Bob puts the same reaction again a minute later: it counts (%1)").arg(again?"yes":"NO"));
  // The message is removed while it carries reactions.
  ann.bring(gap);rightClickAt(ann.list->viewport(),ann.rowPoint(gap));menu=openMenu(ann,"pgn-social-context-0");QAction* remove=nullptr;if(menu)for(auto* action:menu->actions())if(action->objectName()=="pgn-social-delete-message")remove=action;
  if(!remove){fail("the menu of one's own message has no delete entry");return 1;}
  clickAction(menu,remove);pump(300);auto* yes=ann.view->findChild<QPushButton*>("pgn-social-confirm-yes");if(!yes){fail("deleting a message asks nothing");return 1;}
  shot("delete-ask","Ann deletes her message, which carries twenty kinds of reactions: Horizon asks first");
  clock.restart();yes->click();const bool away=until([&]{return !ann.shows(gap)&&!bob.shows(gap);},15000);
  shot("delete-done",QString("The message and everything under it left both pages %1 ms later (%2)").arg(clock.elapsed()).arg(away?"gone":"STILL THERE"));}
 }
 if(part=="all"||part=="links")
 // ---- Link previews, first time: Bob writes a link to a video, key by key.
 {if(!bob.box->isEnabled()){fail("Bob cannot write");return 1;}
  // Nothing leaves towards the site while he writes, however long he waits: the fake site counts what it is asked.
  const int untouched=int(asked.size());typeIn(bob.box,"Look at this: "+video);pump(2500);
  auto* bar=bob.view->findChild<QWidget*>("pgn-social-link-bar");auto* words=bob.view->findChild<QLabel*>("pgn-social-link-text");
  shot("link-announced",QString("Bob typed a link and waited: a line above the box says a preview will be added (line shown: %1, it reads \"%2\"); asked of any site before sending: %3 request").arg(bar&&bar->isVisible()?"yes":"NO").arg(words?words->text():QString{}).arg(asked.size()-untouched));
  if(asked.size()!=untouched){fail("a site was asked before the message was sent");return 1;}
  if(!bar||!bar->isVisible()||!words||!words->text().contains("youtube.com")||!words->text().contains("when you send")){fail("nothing says that a preview of the real site will be added on sending");return 1;}
  const int before=relay.count(true,false);clock.restart();const QString linked=sendFrom(bob);const bool sent=!linked.isEmpty();
  const bool carded=sent&&until([&]{ann.bring(linked);return !ann.list->previewRectOf(linked).isEmpty()&&!bob.list->previewRectOf(linked).isEmpty();},20000);
  ann.bring(linked);bob.bring(linked);
  shot("link-card",QString("Enter: the message left first, the page was asked only then, and the card is on both pages %1 ms later (%2); the card travelled beside the channel (%3 signed message); the sites asked since Enter: %4").arg(clock.elapsed()).arg(carded?"card on both":"NO CARD").arg(relay.count(true,false)-before).arg(asked.mid(untouched).join(" , ")));
  if(sent&&!asked.mid(untouched).contains(video)){fail("the page of a link that was sent was never asked");return 1;}
  // Every day: Ann pastes an article whose address holds parentheses and sends at once, before its page has answered.
  const int knew=int(asked.size());typeIn(ann.box,"The definition: "+article);clock.restart();const QString defined=sendFrom(ann);const bool there=!defined.isEmpty();
  const bool late=there&&until([&]{bob.bring(defined);return !bob.list->previewRectOf(defined).isEmpty();},20000);ann.bring(defined);bob.bring(defined);
  shot("link-at-once",QString("Ann sends a link at once, without waiting: the message went first, its card followed %1 ms after Enter (%2); the whole address was asked, parentheses included (%3)").arg(clock.elapsed()).arg(late?"card on Bob's page":"NO CARD").arg(asked.mid(knew).join(" , ")));
  // Clumsy: Bob does not want the card. He clicks the cross, then sends.
  const int refusedFrom=int(asked.size());typeIn(bob.box,"Same video, no card: "+video);until([&]{return bar&&bar->isVisible()&&words&&words->text().contains("youtube.com");},8000);
  auto* cross=bob.view->findChild<QPushButton*>("pgn-social-link-drop");if(!cross){fail("the preview cannot be refused");return 1;}
  shot("link-cross","Bob is about to refuse the preview: the cross is at the right end of the line");
  cross->click();pump(150);const int besideThen=relay.count(true,false);const QString bare=sendFrom(bob);pump(4000);until([&]{return ann.shows(bare);},8000);bob.bring(bare);ann.bring(bare);
  shot("link-refused",QString("Sent after the cross: the link is there, clickable, without a card (card on Ann's page: %1; signed beside the channel since: %2; asked of the site for it: %3 request)").arg(ann.list->previewRectOf(bare).isEmpty()?"none":"A CARD").arg(relay.count(true,false)-besideThen).arg(asked.size()-refusedFrom));
  if(asked.size()!=refusedFrom){fail("a site was asked for a link whose preview was refused");return 1;}
  // A link to a site Horizon does not read: nothing is asked of anyone.
  const int quiet=int(asked.size());typeIn(bob.box,"And this one: https://example.org/page");pump(1500);
  shot("link-other-site",QString("A link to another site: no bar, and nothing was asked (%1 request)").arg(asked.size()-quiet));sendFrom(bob);
  // Unexpected: the site never answers.
  const int silentFrom=int(asked.size());typeIn(bob.box,"Waiting for "+silent);pump(1300);shot("link-silent",QString("A link to a site that will not answer: the line says a preview will be added, and nothing is asked yet (%1 request)").arg(asked.size()-silentFrom));
  clock.restart();const QString waiting=sendFrom(bob);const bool went=!waiting.isEmpty();const qint64 wentMs=clock.elapsed();pump(4500);until([&]{return ann.shows(waiting);},8000);bob.bring(waiting);ann.bring(waiting);
  shot("link-no-answer",QString("Bob did not wait: the message left %1 ms after Enter (%2); five seconds later there is no card and nothing else changed").arg(wentMs).arg(went?"sent":"NOT SENT"));
  // Great number: forty messages with a card each arrive at once.
  LinkPreview told;told.url=video;told.title="A record prime gap, explained";told.description="How a gap of merit 41 was found and checked twice.";told.site="YouTube";told.jpeg=ui::link_page::small(pngOf(drawn(640,360,2)));
  const QString carried=preview::encode(told);const qint64 at=QDateTime::currentMSecsSinceEpoch();QString last;
  for(int n=0;n<40;++n){const QString who="0014"+QString("%1").arg(n+1,40,16,QChar('0'));const auto said=eventBy(relay,who,"global",QString("Video %1: %2").arg(n+1).arg(video),at+n*2);relay.add(said);relay.add(eventBy(relay,who,side,carried,at+n*2+1,{idOf(said)}));last=idOf(said);}
  clock.restart();const bool shown=until([&]{return ann.shows(last)&&!ann.list->previewRectOf(last).isEmpty()&&bob.shows(last)&&!bob.list->previewRectOf(last).isEmpty();},30000);const qint64 took=clock.elapsed();
  qint64 painted=0;for(int n=0;n<10;++n){ann.list->verticalScrollBar()->setValue(ann.list->verticalScrollBar()->maximum()*n/9);QElapsedTimer paint;paint.start();ann.view->grab();painted+=paint.elapsed();pump(1);}   // one drawing at a time: ten in a row would be the trial's own doing, not the page'sann.bring(last);bob.bring(last);
  shot("link-many",QString("Forty messages with a card each: both pages show them %1 ms later (%2); drawing Ann's whole page ten times while going through them took %3 ms").arg(took).arg(shown?"complete":"INCOMPLETE").arg(painted));
  // Crossing: Ann reacts to a message that carries a card, then Bob removes his own first message: its card leaves with it.
  ann.bring(last);moveTo(ann.list->viewport(),ann.rowPoint(last));pump(100);clickAt(ann.list->viewport(),ann.list->toolRectOf(last,T::ToolReact).center());pump(200);
  picker=ann.view->findChild<QFrame*>("pgn-social-emoji-picker");grid=picker&&picker->isVisible()?static_cast<ui::SocialEmojiGrid*>(picker->findChild<QWidget*>("pgn-social-emoji-grid")):nullptr;
  if(grid){int where=-1;for(int n=0;n<grid->sections().size()&&where<0;++n)if(grid->sections()[n].cells.size()>1&&!grid->sections()[n].title.contains("frequent",Qt::CaseInsensitive))where=n;clickAt(grid,grid->cellRect(where,1).center());pump(60);}
  const bool both=until([&]{return !bob.under(last).isEmpty();},15000);ann.bring(last);bob.bring(last);
  shot("link-and-reaction",QString("A reaction on a message that carries a card: the card, then the reaction under it, on both pages (%1)").arg(both?"yes":"NO"));
  bob.bring(linked);rightClickAt(bob.list->viewport(),bob.rowPoint(linked));auto* menu=openMenu(bob,"pgn-social-context-0");QAction* remove=nullptr;if(menu)for(auto* action:menu->actions())if(action->objectName()=="pgn-social-delete-message")remove=action;
  if(remove){clickAction(menu,remove);pump(300);if(auto* yes=bob.view->findChild<QPushButton*>("pgn-social-confirm-yes"))yes->click();}
  const bool away=remove&&until([&]{return !ann.shows(linked)&&!bob.shows(linked);},15000);
  shot("link-deleted",QString("Bob deletes his first message with a link: the message and its card left both pages (%1)").arg(away?"gone":"STILL THERE"));}
 // ---- Channels, moderation, roles: what an owner does, and what the member sees of it.
 if(part=="all"||part=="manage"){
  auto* rail=ann.view->findChild<QListWidget*>("pgn-social-chat-channels");auto* bobRail=bob.view->findChild<QListWidget*>("pgn-social-chat-channels");if(!rail||!bobRail){fail("a page has no list of channels");return 1;}
  auto* bobTitle=bob.view->findChild<QLabel*>("pgn-social-global-channel");auto* bobWhy=bob.view->findChild<QLabel*>("pgn-social-send-reason-0");auto* bobSend=bob.view->findChild<QPushButton*>("pgn-social-send-0");
  const auto ids=[](QListWidget* list){QStringList all;for(int r=0;r<list->count();++r)if(const auto id=list->item(r)->data(Qt::UserRole).toString();!id.isEmpty())all<<id;return all;};
  const auto itemOf=[](QListWidget* list,const QString& id)->QListWidgetItem*{for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id)return list->item(r);return nullptr;};
  const auto railMenu=[&](const Person& who,QListWidget* list,const QString& id)->QMenu*{auto* item=itemOf(list,id);if(!item)return nullptr;list->scrollToItem(item);pump(40);rightClickAt(list->viewport(),list->visualItemRect(item).center());return openMenu(who,"pgn-social-channel-menu");};
  const auto goTo=[&](QListWidget* list,const QString& id){auto* item=itemOf(list,id);if(!item)return;list->scrollToItem(item);pump(40);clickAt(list->viewport(),list->visualItemRect(item).center());pump(700);};
  const auto messageMenu=[&](const Person& who,const QString& id)->QMenu*{who.bring(id);rightClickAt(who.list->viewport(),who.rowPoint(id));return openMenu(who,"pgn-social-context-0");};
  const auto subOf=[&](QMenu* from,const char* name)->QMenu*{auto* sub=from?from->findChild<QMenu*>(name):nullptr;return sub?openSub(from,sub->menuAction()):nullptr;};
  const auto named=[](QMenu* from,const char* name)->QAction*{if(from)for(auto* action:from->actions())if(action->objectName()==name)return action;return nullptr;};
  // The small window that asks a name: the text is typed key by key over the one selected, the button is clicked.
  const auto answer=[&](const Person& who,const QString& text,const QString& file,const QString& said)->bool{
   pump(250);auto* ask=who.view->findChild<QInputDialog*>("pgn-social-ask");auto* line=ask?ask->findChild<QLineEdit*>():nullptr;auto* go=ask?ask->findChild<QPushButton*>("pgn-social-ask-go"):nullptr;if(!line||!go)return false;
   line->setFocus(Qt::OtherFocusReason);pressKey(line,Qt::Key_A,Qt::ControlModifier);typeIn(line,text);if(!file.isEmpty())shot(file,said);clickAt(go,go->rect().center());pump(200);return true;};
  // -- Channels, first time: Ann creates one.
  const QStringList before=ids(bobRail);auto* menu=railMenu(ann,rail,"global");auto* entry=actionOf(menu,"New channel");if(!entry){fail("the channel's menu does not offer a new channel");return 1;}
  shot("channel-menu","Ann right-clicks a channel: what she may do about the channels");
  clock.restart();clickAction(menu,entry);if(!answer(ann,"records","channel-name","The window asks the name; Ann typed it; next click is Create")){fail("no window asks the name of the new channel");return 1;}
  QString made;const bool created=until([&]{for(const auto& id:ids(bobRail))if(!before.contains(id))made=id;return !made.isEmpty()&&itemOf(rail,made);},15000);
  shot("channel-created",QString("The channel is in both lists %1 ms after Ann chose New channel, typing included (%2)").arg(clock.elapsed()).arg(created?"yes":"NO"));if(!created)return 1;
  // -- Every day: Bob goes there and writes; Ann renames the channel while he reads it.
  goTo(bobRail,made);typeIn(bob.box,"First message in the new channel");sendFrom(bob);pump(2500);
  menu=railMenu(ann,rail,made);entry=actionOf(menu,"Rename");if(!entry){fail("the channel's menu does not offer to rename");return 1;}
  clock.restart();clickAction(menu,entry);if(!answer(ann,"merit-talk","channel-rename","Rename: the old name was selected, Ann typed the new one over it; next click is Save")){fail("no window to rename the channel");return 1;}
  const bool renamed=until([&]{return bobTitle&&bobTitle->text().contains("merit-talk");},15000);
  shot("channel-renamed",QString("Bob, who is reading that channel, sees its new name %1 ms later (%2; his title reads \"%3\")").arg(clock.elapsed()).arg(renamed?"yes":"NO").arg(bobTitle?bobTitle->text():QString{}));
  // -- Clumsy: Ann asks to delete the channel without meaning it, and cancels.
  menu=railMenu(ann,rail,made);entry=actionOf(menu,"Delete channel");if(!entry){fail("the channel's menu does not offer to delete");return 1;}clickAction(menu,entry);pump(300);
  {auto* box=ann.view->findChild<QMessageBox*>("pgn-social-confirm");if(!box){fail("deleting a channel asks nothing");return 1;}
   shot("channel-delete-ask","Delete channel: Horizon asks first, and says what deleting does and does not do");
   if(auto* no=box->button(QMessageBox::Cancel))clickAt(no,no->rect().center());pump(1500);}
  shot("channel-delete-cancelled",QString("Cancel: the channel is still in both lists (%1)").arg(itemOf(rail,made)&&itemOf(bobRail,made)?"yes":"NO"));
  // -- Unexpected: Bob, a plain member, right-clicks a channel.
  {const QPointer<QMenu> his(railMenu(bob,bobRail,made));QStringList offered;if(his)for(auto* action:his->actions())if(!action->isSeparator())offered<<action->text();
   shot("channel-member-menu",QString("Bob is a plain member: his menu on a channel offers only: %1").arg(offered.join(" / ")));if(his)his->close();pump(100);}
  // -- Great number: Ann creates channels, one after the other, until the chat holds as many as it allows.
  {int more=0;qint64 slowest=0;clock.restart();
   for(int n=0;n<60;++n){QElapsedTimer one;one.start();const int had=int(ids(rail).size());const QPointer<QMenu> now(railMenu(ann,rail,"global"));auto* create=actionOf(now,"New channel");if(!create||!create->isEnabled()){if(now)now->close();pump(60);break;}
    clickAction(now,create);if(!answer(ann,QString("room-%1").arg(n+1),{},{}))break;if(!until([&]{return ids(rail).size()>had;},15000))break;++more;slowest=qMax(slowest,one.elapsed());}
   const qint64 took=clock.elapsed();const QPointer<QMenu> last(railMenu(ann,rail,"global"));auto* create=actionOf(last,"New channel");
   shot("channel-full",QString("%1 more channels created by the same gestures in %2 s (the slowest took %3 ms); the list holds %4 lines; the entry to create one more is now %5 and says: \"%6\"").arg(more).arg(took/1000).arg(slowest).arg(ids(rail).size()).arg(create&&!create->isEnabled()?"greyed":"STILL OFFERED").arg(create?create->toolTip():QString{}));if(last)last->close();pump(100);}
  // -- Crossing: Ann deletes the channel Bob is reading.
  menu=railMenu(ann,rail,made);entry=actionOf(menu,"Delete channel");if(!entry){fail("the channel can no longer be deleted");return 1;}clickAction(menu,entry);pump(300);
  {auto* yes=ann.view->findChild<QPushButton*>("pgn-social-confirm-yes");if(!yes){fail("deleting a channel asks nothing the second time");return 1;}
   clock.restart();clickAt(yes,yes->rect().center());const bool left=until([&]{return !itemOf(rail,made)&&!itemOf(bobRail,made);},15000);pump(600);
   shot("channel-deleted",QString("Ann deletes the channel Bob is reading: it left both lists %1 ms later (%2); Bob's page now shows \"%3\"").arg(clock.elapsed()).arg(left?"gone":"STILL THERE").arg(bobTitle?bobTitle->text():QString{}));}
  // ---- Moderation. Bob goes back to the first channel and writes.
  goTo(bobRail,"global");goTo(rail,"global");typeIn(bob.box,"Hello, Bob here.");const QString hello=sendFrom(bob);
  if(hello.isEmpty()||!until([&]{return ann.shows(hello)&&bob.shows(hello);},15000)){fail("Bob's message never reached Ann");return 1;}
  // First time: Ann times Bob out for a minute, from his message.
  menu=messageMenu(ann,hello);{auto* quiet=subOf(menu,"pgn-social-timeout-menu");auto* minute=actionOf(quiet,"60 seconds");if(!minute){fail("the menu of a member's message does not offer a timeout");return 1;}
   moveTo(quiet,quiet->actionGeometry(minute).center());shot("timeout-menu","Ann right-clicks Bob's message: the menu, and the lengths of a timeout");
   clock.restart();const QPointer<QMenu> top(menu);clickAction(quiet,minute);if(top&&top->isVisible())top->close();}
  const bool silenced=until([&]{return bobWhy&&bobWhy->text().contains("timed out",Qt::CaseInsensitive);},15000);typeIn(bob.box,"Can I still write?");pump(200);
  shot("timeout-done",QString("Bob's page says why he cannot write %1 ms after Ann's click (%2): \"%3\"; he typed a sentence anyway: the Send button is %4").arg(clock.elapsed()).arg(silenced?"told":"NOT TOLD").arg(bobWhy?bobWhy->text():QString{}).arg(bobSend&&!bobSend->isEnabled()?"greyed":"STILL ACTIVE"));
  {const int had=relay.count(false,false);pressKey(bob.box,Qt::Key_Return);pump(2500);const QString nice=relay.idOfText("Nice one! Audited already?");bob.bring(nice);moveTo(bob.list->viewport(),bob.rowPoint(nice));pump(120);
   shot("timeout-tries",QString("Bob presses Enter anyway: nothing leaves (%1 new message on the node), his sentence stays in the box (\"%2\"); the react action on a message is %3").arg(relay.count(false,false)-had).arg(bob.box->toPlainText()).arg(bob.list->toolRectOf(nice,T::ToolReact).isEmpty()?"not offered":"STILL OFFERED"));}
  // Every day: Ann ends the timeout.
  menu=messageMenu(ann,hello);entry=actionOf(menu,"End timeout");if(!entry){fail("the menu does not offer to end the timeout");return 1;}clock.restart();clickAction(menu,entry);
  {const bool freed=until([&]{return bobSend&&bobSend->isEnabled();},15000);
   shot("timeout-ended",QString("End timeout, one right click and one click: Bob may send again %1 ms later (%2), and the sentence he had typed is still there").arg(clock.elapsed()).arg(freed?"yes":"NO"));}
  const QString second=sendFrom(bob);until([&]{return ann.shows(second);},15000);
  // Clumsy: Ann opens the ban by mistake and cancels.
  menu=messageMenu(ann,hello);entry=named(menu,"pgn-social-ban-member");if(!entry){fail("the menu does not offer to ban");return 1;}clickAction(menu,entry);pump(300);
  {auto* box=ann.view->findChild<QMessageBox*>("pgn-social-confirm");if(!box){fail("banning asks nothing");return 1;}
   shot("ban-ask","Ban: Horizon asks first, says what a ban does, and offers to delete the member's messages too");
   if(auto* no=box->button(QMessageBox::Cancel))clickAt(no,no->rect().center());pump(1500);
   shot("ban-cancelled",QString("Cancel: nothing happened to Bob (his page still invites him to write: \"%1\")").arg(bobWhy?bobWhy->text():QString{}));}
  // Crossing: Ann gives Bob the role Moderator; Bob then deletes someone else's message.
  {const QString chen=relay.idOfText("Good evening. Anyone mining tonight?");
   {const QPointer<QMenu> his(messageMenu(bob,chen));const bool could=named(his,"pgn-social-delete-message");shot("role-before",QString("Before: Bob's menu on Chen's message %1").arg(could?"ALREADY OFFERS to delete it":"does not offer to delete it"));if(his)his->close();pump(100);}
   menu=messageMenu(ann,hello);auto* roles=subOf(menu,"pgn-social-roles-menu");auto* moderator=actionOf(roles,"Moderator");if(!moderator){fail("the menu does not offer to give the role Moderator");return 1;}
   moveTo(roles,roles->actionGeometry(moderator).center());shot("role-menu","Ann right-clicks Bob's message: Roles, then the role to give");
   clock.restart();{const QPointer<QMenu> top(menu);clickAction(roles,moderator);if(top&&top->isVisible())top->close();}
   QPointer<QMenu> his;const bool can=until([&]{if(his)his->close();pump(60);his=messageMenu(bob,chen);return named(his,"pgn-social-delete-message")!=nullptr;},20000);const qint64 took=clock.elapsed();
   shot("role-given",QString("Bob's menu on Chen's message now offers to delete it (%1), %2 ms after Ann's click at most").arg(can?"yes":"NO").arg(took));
   if(can){clickAction(his,named(his,"pgn-social-delete-message"));pump(300);if(auto* yes=bob.view->findChild<QPushButton*>("pgn-social-confirm-yes")){clock.restart();clickAt(yes,yes->rect().center());}
    const bool gone=until([&]{return !ann.shows(chen)&&!bob.shows(chen);},15000);shot("role-used",QString("Bob, now a moderator, deletes Chen's message: it left both pages %1 ms later (%2)").arg(clock.elapsed()).arg(gone?"gone":"STILL THERE"));}
   else if(his)his->close();}
  // Great number: thirty more messages by Bob, then Ann bans him and deletes everything he wrote in one gesture.
  {const qint64 at=QDateTime::currentMSecsSinceEpoch();QString last;for(int n=0;n<30;++n){const auto said=eventBy(relay,bobId,"global",QString("Line %1 of a long speech").arg(n+1),at+n);relay.add(said);last=idOf(said);}
   until([&]{return ann.shows(last);},20000);
   menu=messageMenu(ann,last);entry=named(menu,"pgn-social-ban-member");if(!entry){fail("the menu on Bob's last message does not offer to ban");return 1;}clickAction(menu,entry);pump(300);
   auto* purge=ann.view->findChild<QCheckBox*>("pgn-social-ban-purge");auto* yes=ann.view->findChild<QPushButton*>("pgn-social-confirm-yes");if(!purge||!yes){fail("the ban window has no switch to delete the messages");return 1;}
   clickAt(purge,QPoint(14,purge->height()/2));if(!purge->isChecked())purge->setChecked(true);pump(100);shot("ban-with-messages","Ban, with the switch on: also delete all of Bob's messages; next click is Ban");
   const auto ofBob=[&](const Person& who){int n=0;for(int r=0;r<who.list->count();++r)if(T::row(who.list->model()->index(r,0)).authorId==bobId)++n;return n;};
   const int shownBefore=ofBob(ann);clock.restart();clickAt(yes,yes->rect().center());const bool wiped=until([&]{return ofBob(ann)==0;},20000);const qint64 took=clock.elapsed();until([&]{return bobWhy&&bobWhy->text().contains("ban",Qt::CaseInsensitive);},10000);
   int listed=0;if(auto* column=ann.view->findChild<QListWidget*>("pgn-social-chat-members"))for(int r=0;r<column->count();++r)if(column->item(r)->data(Qt::UserRole).toString()==bobId)++listed;
   shot("ban-done",QString("One click: the %1 messages of Bob left Ann's page %2 ms later (%3); Bob's page tells him: \"%4\"; in Ann's column of members Bob is %5").arg(shownBefore).arg(took).arg(wiped?"all gone":"SOME REMAIN").arg(bobWhy?bobWhy->text():QString{}).arg(listed?"STILL LISTED under his role":"no longer listed"));
   // And back: the ban is lifted and the messages restored from the settings window, page Bans & timeouts.
   if(auto* open=ann.view->findChild<QPushButton*>("pgn-social-open-access")){clickAt(open,open->rect().center());pump(600);
    QDialog* window=ann.view->findChild<QDialog*>("pgn-social-access-dialog");auto* nav=window?window->findChild<QListWidget*>("pgn-social-settings-nav"):nullptr;
    if(nav){shot("settings-roles","The Chat settings window, as it opens: the roles");
     for(int r=1;r<nav->count();++r){clickAt(nav->viewport(),nav->visualItemRect(nav->item(r)).center());pump(300);shot(QString("settings-page-%1").arg(r),QString("One click on \"%1\" in the list at the left").arg(nav->item(r)->text()));}
     for(int r=0;r<nav->count();++r)if(nav->item(r)->text().startsWith("Bans")){clickAt(nav->viewport(),nav->visualItemRect(nav->item(r)).center());pump(300);}
     auto* lift=window->findChild<QPushButton*>("pgn-social-lift");
     if(auto* table=window->findChild<QTableWidget*>("pgn-social-sanctions");table&&table->rowCount()>0){clickAt(table->viewport(),table->visualItemRect(table->item(0,0)).center());pump(200);shot("ban-line","The page lists the bans and timeouts in force; Ann clicked Bob's line; next click is Lift");}
     if(lift&&lift->isVisible()&&lift->isEnabled()){clock.restart();clickAt(lift,lift->rect().center());const bool back=until([&]{return bobWhy&&!bobWhy->text().contains("ban",Qt::CaseInsensitive);},15000);
      shot("ban-lifted",QString("Lift, on the page Bans & timeouts: Bob may write again %1 ms later (%2); his page says: \"%3\"").arg(clock.elapsed()).arg(back?"yes":"NO").arg(bobWhy?bobWhy->text():QString{}));}
     else shot("ban-lift-missing","The page Bans & timeouts shows no active Lift button for Bob (NOT PLAYED)");
     if(auto* close=window->findChild<QPushButton*>("pgn-social-settings-close"))clickAt(close,close->rect().center());pump(300);}}
  }
 }
 // ---- A small window, then a large one: the same conversation on a page of 720 by 480 and on one of 1500 by 940.
 if(part=="all"||part=="sizes"){
  const auto fits=[](const Person& who){QStringList out;   // what sticks out of the page, if anything
   for(const char* name:{"pgn-social-chat-channels","pgn-social-send-0","pgn-social-global-channel"})if(auto* w=who.view->findChild<QWidget*>(name);w&&w->isVisible()){
    const QRect at(w->mapTo(who.view,QPoint(0,0)),w->size());if(!who.view->rect().contains(at))out<<name;}
   return out.isEmpty()?QString("everything stays inside the page"):"OUT OF THE PAGE: "+out.join(", ");};
  const auto lounge=[&](const Person& who){auto* rail=who.view->findChild<QListWidget*>("pgn-social-chat-channels");if(!rail)return;
   for(int r=0;r<rail->count();++r)if(rail->item(r)->data(Qt::UserRole).toString()=="lounge"){rail->scrollToItem(rail->item(r));pump(40);clickAt(rail->viewport(),rail->visualItemRect(rail->item(r)).center());pump(900);return;}};
  ann.view->resize(720,480);bob.view->resize(1500,940);pump(400);
  typeIn(bob.box,"A long sentence, to see how a page of any size folds it: the gap that ticket 512 gave has a merit of 31.4, it was audited twice by two other miners, and the video that explains how such a gap is found and checked is here: "+video);pump(1200);
  const QString longOne=sendFrom(bob);const bool carded=!longOne.isEmpty()&&until([&]{ann.bring(longOne);bob.bring(longOne);return !ann.list->previewRectOf(longOne).isEmpty()&&!bob.list->previewRectOf(longOne).isEmpty();},20000);
  shot("sizes-small-large",QString("Ann's page is 720 by 480, Bob's 1500 by 940: the long message and its card are on both (%1). Small page: %2. Large page: %3").arg(carded?"yes":"NO").arg(fits(ann)).arg(fits(bob)));
  lounge(ann);lounge(bob);
  shot("sizes-empty",QString("Both open a channel where nobody wrote yet: what an empty channel says. Small page: %1. Large page: %2").arg(fits(ann)).arg(fits(bob)));
  ann.view->resize(1500,940);bob.view->resize(720,480);pump(600);
  shot("sizes-swapped",QString("The pages swap sizes while the empty channel is shown. Large page: %1. Small page: %2").arg(fits(ann)).arg(fits(bob)));
 }
 std::printf("LONGEST %lld ms: the longest the two pages worked in a row without answering, in the whole trial (before step %d)\n",static_cast<long long>(beat.ever),beat.everStep);
 std::printf("DONE %d steps; the node holds %d messages, %d decisions, %d signed messages beside the channels, %d receipts of which %d for what is beside\n",step,relay.count(false,false),relay.decisions(),relay.count(true,false),relay.count(false,true)+relay.count(true,true),relay.count(true,true));
 ann.service->stop();bob.service->stop();delete ann.view;delete bob.view;delete ann.service;delete bob.service;return 0;
}
