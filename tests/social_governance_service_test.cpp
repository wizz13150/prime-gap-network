#undef NDEBUG
// The chat's rights, through the service the interface talks to: decisions signed, read back from the node, judged,
// kept on disk, and what the reader is shown afterwards. The node and the wallet are fakes; nothing leaves this test.
#include "social/social_core_service.h"
#include "social/social_governance.h"
#include "social/social_signing_contract.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <functional>
using namespace pgn::social;
namespace {
int checks=0;
QString lastReason;   // what the service answered to the last decision, said when a check fails
void expect(bool good,const char* why){++checks;if(!good){std::fprintf(stderr,"FAILED after %d checks: %s (last answer: %s)\n",checks,why,qPrintable(lastReason));std::fflush(stderr);std::exit(1);}}
QString signature(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toBase64());}
QString digest(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
bool waitFor(std::function<bool()> condition,int ms=6000){QElapsedTimer clock;clock.start();while(!condition()&&clock.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(4);}return condition();}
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
};
// A message as another Horizon would sign it: an ordinary one, or a decision when the channel is the decisions' one.
int counter=0;
QByteArray eventBy(const Node& node,const QString& who,const QString& channel,const QString& text,qint64 at=QDateTime::currentMSecsSinceEpoch()){
 QJsonObject b{{"v",1},{"genesis",node.genesis},{"origin","pgn-social://"+node.genesis},{"sender_script",who},{"signing_address","fixture-"+who.right(4)},{"device",QString(32,who.at(4))},{"channel",channel},{"created_ms",at},
               {"nonce",digest(QByteArray::number(++counter))},{"kind","chat"},{"bbcode_b64",QString::fromLatin1(text.toUtf8().toBase64())},{"parents",QJsonArray{}}};
 b.insert("event_id",digest("PGN/SOCIAL/EVENT-ID/1\n"+canonical(b)));return "PGN/SOCIAL/EVENT/1\n"+canonical(b);
}
QString idOf(const QByteArray& message){return QJsonDocument::fromJson(message.mid(message.indexOf('\n')+1)).object().value("event_id").toString();}
QByteArray decisionBy(const Node& node,const QString& who,const QJsonArray& ops,qint64 at=QDateTime::currentMSecsSinceEpoch()){return eventBy(node,who,gov::channelId(),gov::encode(ops,{},0,0,0),at);}
Snapshot chat(CoreSocialService& service,const Identity& identity,const QString& channel={}){
 Snapshot out;ReadRequest request{Section::Chat,identity};request.channel=channel;service.services().read(request,[&](Snapshot s,QString){out=std::move(s);});return out;
}
bool shown(const Snapshot& s,const QString& id){for(const auto& e:s.entries)if(e.id==id)return true;return false;}
GovernResult govern(CoreSocialService& service,const Identity& identity,const QJsonArray& ops,bool preview=false){
 static int n=0;GovernResult out;bool answered=false;
 const auto id=QString("00000000-0000-4000-8000-%1").arg(++n,12,10,QChar('0'));
 service.services().govern({identity,id,ops,preview},[&](GovernResult r){out=std::move(r);answered=true;});
 expect(waitFor([&]{return answered;}),"A decision got no answer");lastReason=QString("%1 / %2 / lost %3").arg(out.accepted?"accepted":"refused",out.reason,out.lost.join(","));return out;
}
}
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);QTemporaryDir temp;expect(temp.isValid(),"No temporary folder");Node node;
 const QString owner="0014"+QString(40,'a'),og="0014"+QString(40,'b'),stranger="0014"+QString(40,'c'),moderator="0014"+QString(40,'d');
 CoreSocialContext context{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};context.owners={owner};context.decisionsFile=temp.filePath("chat/decisions.json");
 const auto me=context.identity;const auto now=[]{return QDateTime::currentMSecsSinceEpoch();};
 QString first,second,late,quiet;
 {
  CoreSocialService service(context,node.crypto(),node.rpc(),temp.filePath("outbox.json"));service.start();
  expect(waitFor([&]{return chat(service,me).authenticated;}),"The chat did not open");
  auto s=chat(service,me);
  expect(s.governance&&s.governance->owner(owner)&&!s.governance->owner(og),"The owner written in Horizon is not the root of trust");
  expect(s.channels&&s.channels->size()==shippedChannels().size(),"The channels shipped with Horizon are not the starting point");
  expect(s.chatSend&&s.chatSend->allowed,"An owner cannot write");

  // A rehearsal signs nothing and sends nothing.
  gov::Role yellow{"og","OG","#f2c94c",50,{},true};
  // Until the decisions kept on this computer are read, the service says so and decides nothing.
  const int before=node.submitted;GovernResult answer;
  expect(waitFor([&]{answer=govern(service,me,{gov::ops::role(yellow)},true);return answer.accepted||!answer.reason.contains("still being read");}),"The chat's rules are never read");
  expect(answer.accepted&&answer.lost.isEmpty()&&node.submitted==before,"A rehearsal signed or sent something");
  expect(!chat(service,me).governance->roles.contains("og"),"A rehearsal changed the chat");

  // The owner creates the yellow role of the example and gives it; this node reads the decision back and applies it.
  answer=govern(service,me,{gov::ops::role(yellow),gov::ops::grant(og,"og")});
  expect(answer.accepted&&node.submitted>before,"An owner's decision was refused");
  expect(waitFor([&]{const auto g=chat(service,me).governance;return g->roles.contains("og")&&g->grants.value(og).contains("og");}),"A signed decision was not applied");
  expect(chat(service,me).governance->color(og)=="#f2c94c","The role's colour is not the member's");

  // Decisions never show among the messages, and never count as unread.
  const auto one=eventBy(node,og,"global","first message"),two=eventBy(node,og,"global","second message");first=idOf(one);second=idOf(two);node.add(one);node.add(two);
  expect(waitFor([&]{return shown(chat(service,me),second);}),"A member's message did not arrive");
  s=chat(service,me);expect(s.entries.size()==2,"A decision is shown as a message");
  for(const auto& e:s.entries)expect(e.nameColor=="#f2c94c","A name does not take the colour of its role");
  bool listed=false;for(const auto& person:s.people)listed|=person.id==og;expect(listed,"Someone who wrote is missing from the people the settings may name");
  for(const auto& channel:*s.channels)expect(channel.id!=gov::channelId(),"The decisions' channel is shown in the rail");

  // Removing a message: every Horizon of this version stops showing it.
  expect(govern(service,me,{gov::ops::removeMessage(first)}).accepted,"An owner cannot remove a message");
  expect(waitFor([&]{return !shown(chat(service,me),first);})&&shown(chat(service,me),second),"A removed message is still shown, or another one left with it");

  // Pinning.
  expect(govern(service,me,{gov::ops::pin("global",second,true)}).accepted,"An owner cannot pin");
  expect(waitFor([&]{for(const auto& e:chat(service,me).entries)if(e.id==second&&e.pinned)return true;return false;}),"A pinned message does not show as pinned");

  // Someone without any right signs decisions: nobody applies them, whatever they say.
  node.add(decisionBy(node,stranger,{gov::ops::grant(stranger,"administrator")}));node.add(decisionBy(node,stranger,{gov::ops::ban(owner,"mine now",now())}));node.add(decisionBy(node,stranger,{gov::ops::removeMessage(second)}));
  // A text that is not a decision at all, in the decisions' channel.
  node.add(eventBy(node,stranger,gov::channelId(),"hello, is this thing on?"));
  expect(waitFor([&]{return chat(service,me).governance->log.size()>=5;}),"Refused decisions leave no trace in the log");
  s=chat(service,me);expect(!s.governance->banned(owner)&&s.governance->rolesOf(stranger).isEmpty()&&shown(s,second),"A decision signed without the right was applied");
  bool refusedLine=false;for(const auto& line:s.governance->log)refusedLine|=!line.applied&&line.author==stranger;expect(refusedLine,"The log does not say a decision was refused");

  // A moderator sanctions someone below; the owner then takes the role back: the sanction stays, under the owner's name.
  expect(govern(service,me,{gov::ops::grant(moderator,"moderator")}).accepted,"An owner cannot name a moderator");
  expect(waitFor([&]{return chat(service,me).governance->has(moderator,gov::perm::Ban);}),"A moderator did not get the right to ban");
  node.add(decisionBy(node,moderator,{gov::ops::ban(stranger,"spam",now())},now()+5));
  expect(waitFor([&]{return chat(service,me).governance->banned(stranger);}),"A moderator's ban was not applied");
  // A moderator does not reach an owner, nor a role above the moderator's.
  node.add(decisionBy(node,moderator,{gov::ops::ban(owner,"coup",now())},now()+6));node.add(decisionBy(node,moderator,{gov::ops::grant(moderator,"administrator")},now()+7));
  answer=govern(service,me,{gov::ops::revoke(moderator,"moderator")},true);
  expect(answer.accepted&&answer.lost.isEmpty(),"An owner cannot keep what a removed moderator decided");
  expect(govern(service,me,{gov::ops::revoke(moderator,"moderator")}).accepted,"An owner cannot take a role back");
  expect(waitFor([&]{return !chat(service,me).governance->has(moderator,gov::perm::Ban);}),"A role taken back still gives its rights");
  s=chat(service,me);expect(s.governance->banned(stranger)&&s.governance->bans.value(stranger).by==owner,"The ban of a removed moderator was lost instead of taken over");
  expect(!s.governance->banned(owner)&&!s.governance->has(moderator,gov::perm::Admin),"A moderator reached above their place");
  // What the removed moderator signs afterwards counts for nothing.
  node.add(decisionBy(node,moderator,{gov::ops::lift(stranger,true)},now()+9));
  const auto third=eventBy(node,og,"global","third message");node.add(third);
  expect(waitFor([&]{return shown(chat(service,me),idOf(third));}),"A later message did not arrive");
  expect(chat(service,me).governance->banned(stranger),"A right that was taken back was still honoured");

  // A ban stops a member from now on: what they wrote before stays, what they send afterwards is hidden.
  expect(govern(service,me,{gov::ops::ban(og,"test",now())}).accepted,"An owner cannot ban");
  expect(waitFor([&]{return chat(service,me).governance->banned(og);}),"A ban was not applied");
  const auto outlaw=eventBy(node,og,"global","written while banned",now()+40);node.add(outlaw);
  const auto witness=eventBy(node,moderator,"global","witness",now()+45);node.add(witness);
  expect(waitFor([&]{return shown(chat(service,me),idOf(witness));}),"A later message did not arrive");
  s=chat(service,me);expect(shown(s,second)&&shown(s,idOf(third))&&!shown(s,idOf(outlaw)),"A ban hides what was written before it, or shows what is written during it");
  // The box ticked when banning: everything they wrote is removed, and stays removed when the ban is lifted.
  expect(govern(service,me,{gov::ops::wipe(og,now())}).accepted,"An owner cannot remove a banned member's messages");
  expect(waitFor([&]{const auto v=chat(service,me);return !shown(v,second)&&!shown(v,idOf(third));}),"The messages of a member were not removed with the ban");
  expect(govern(service,me,{gov::ops::lift(og,true)}).accepted,"An owner cannot lift a ban");
  expect(waitFor([&]{return !chat(service,me).governance->banned(og);})&&!shown(chat(service,me),second),"Lifting a ban brought back messages that were deleted");
  // A slip can be taken back.
  expect(govern(service,me,{gov::ops::restore(og)}).accepted,"Removed messages cannot be restored");
  expect(waitFor([&]{return shown(chat(service,me),second);})&&!shown(chat(service,me),first),"Restoring a member's messages did not bring them back, or brought back one that was removed apart");
  // Nobody removes the messages of someone above: a stranger's request counts for nothing.
  node.add(decisionBy(node,stranger,{gov::ops::wipe(og,now())},now()+47));
  // One's own removal can be taken back too.
  expect(govern(service,me,{gov::ops::removeMessage(idOf(third))}).accepted&&waitFor([&]{return !shown(chat(service,me),idOf(third));}),"A message cannot be removed");
  expect(govern(service,me,{gov::ops::restoreMessage(idOf(third))}).accepted&&waitFor([&]{return shown(chat(service,me),idOf(third));}),"A removal cannot be taken back");
  expect(shown(chat(service,me),second),"A request signed without the right removed a member's messages");

  // A timeout hides what is written while it lasts, and only that.
  const auto t0=now();expect(govern(service,me,{gov::ops::timeout(og,t0,t0+3600000)}).accepted,"An owner cannot time someone out");
  expect(waitFor([&]{return chat(service,me).governance->muted(og,now());}),"A timeout was not applied");
  const auto hushed=eventBy(node,og,"global","written while timed out",now()+50);quiet=idOf(hushed);node.add(hushed);
  const auto marker=eventBy(node,moderator,"global","marker",now()+60);node.add(marker);
  expect(waitFor([&]{return shown(chat(service,me),idOf(marker));}),"A later message did not arrive");
  s=chat(service,me);expect(!shown(s,quiet)&&shown(s,second),"A timeout hides the wrong messages");

  // Channels: created, renamed, restricted to chosen roles, deleted.
  gov::Room mersenne=gov::newRoom(*s.governance,"mersenne",{});expect(mersenne.id=="mersenne","A channel's id is not read from its name");
  expect(govern(service,me,{gov::ops::category({"guests","Guests",10}),gov::ops::room(mersenne)}).accepted,"An owner cannot create a channel");
  expect(waitFor([&]{const auto v=chat(service,me);for(const auto& c:*v.channels)if(c.id=="mersenne")return true;return false;}),"A created channel is not in the rail");
  bool sent=false;service.services().sendChat({me,"mersenne","77777777-7777-4777-8777-777777777777","hello mersenne"},[&](SendResult r){sent=r.outcome==SendOutcome::Posted||r.outcome==SendOutcome::Accepted;});
  expect(sent,"Nobody can write in a created channel");
  mersenne.name="mersenne-forum";mersenne.category="guests";mersenne.rules.insert("everyone",gov::Rule{{},{gov::perm::Send}});mersenne.rules.insert("og",gov::Rule{{gov::perm::Send},{}});mersenne.rulesSince=now();
  expect(govern(service,me,{gov::ops::room(mersenne)}).accepted,"An owner cannot restrict a channel");
  expect(waitFor([&]{const auto g=chat(service,me).governance;return g->rooms.value("mersenne").name=="mersenne-forum";}),"A renamed channel kept its old name");
  s=chat(service,me,"mersenne");bool grouped=false;for(const auto& c:*s.channels)grouped|=c.id=="mersenne"&&c.category=="Guests";expect(grouped,"A channel is not shown under its category");
  expect(s.governance->allowedIn(og,"mersenne",gov::perm::Send)&&!s.governance->allowedIn(moderator,"mersenne",gov::perm::Send)&&s.governance->allowedIn(owner,"mersenne",gov::perm::Send),"The write rule of a channel is not the one decided");
  const auto intruder=eventBy(node,moderator,"mersenne","not for me",now()+80);node.add(intruder);
  const auto afterwards=eventBy(node,owner,"mersenne","owner speaking",now()+90);node.add(afterwards);
  expect(waitFor([&]{return shown(chat(service,me,"mersenne"),idOf(afterwards));}),"A message in a restricted channel did not arrive");
  expect(!shown(chat(service,me,"mersenne"),idOf(intruder)),"A message written against a channel's rule is shown");
  // A channel deleted by mistake comes back as it was.
  expect(govern(service,me,{gov::ops::removeRoom("support")}).accepted&&waitFor([&]{return !chat(service,me).governance->rooms.contains("support");}),"An owner cannot delete a channel");
  s=chat(service,me);expect(s.governance->removedRooms.contains("support")&&s.governance->removedRooms.value("support").name=="support","A deleted channel is not remembered");
  expect(govern(service,me,{gov::ops::room(s.governance->removedRooms.value("support"))}).accepted&&waitFor([&]{const auto g=chat(service,me).governance;return g->rooms.contains("support")&&!g->removedRooms.contains("support");}),"A deleted channel cannot be restored");
  expect(govern(service,me,{gov::ops::removeRoom("lounge")}).accepted,"An owner cannot delete a channel");
  expect(waitFor([&]{const auto v=chat(service,me);for(const auto& c:*v.channels)if(c.id=="lounge")return false;return true;}),"A deleted channel is still in the rail");

  // A badly formed decision is refused before anything is signed.
  const int submittedBefore=node.submitted;
  expect(!govern(service,me,{QJsonObject{{"t","role"},{"id","Bad Id!"}}}).accepted&&node.submitted==submittedBefore,"A badly formed decision was signed");
  expect(waitFor([&]{return QFile::exists(context.decisionsFile);}),"The decisions are not kept on disk");
  late=idOf(afterwards);service.stop();
 }
 // The same history read by someone who holds no right: what is offered, what is refused, and why.
 {
  auto mine=context;mine.identity.subject=moderator;mine.address="fixture-dddd";mine.device=QString(32,'d');mine.decisionsFile=temp.filePath("moderator/decisions.json");
  CoreSocialService service(mine,node.crypto(),node.rpc(),temp.filePath("moderator-outbox.json"));service.start();
  expect(waitFor([&]{const auto v=chat(service,mine.identity);return v.authenticated&&v.governance&&v.governance->roles.contains("og")&&!v.governance->rooms.contains("lounge");}),"A newcomer does not rebuild the chat from the signed history");
  auto s=chat(service,mine.identity);
  expect(!shown(s,first)&&shown(s,second)&&!shown(s,quiet),"Two Horizons do not show the same messages");
  const int before=node.submitted;const auto refusal=govern(service,mine.identity,{gov::ops::role({"mine","Mine","",40,{},false})});
  expect(!refusal.accepted&&!refusal.reason.isEmpty()&&node.submitted==before,"Someone without the right could sign a decision");
  // Their own message: they may remove it; another's: not.
  const auto own=eventBy(node,moderator,"global","my own words",now()+100);node.add(own);
  expect(waitFor([&]{return shown(chat(service,mine.identity),idOf(own));}),"One's own message did not arrive");
  expect(govern(service,mine.identity,{gov::ops::removeMessage(idOf(own))}).accepted,"Someone cannot remove their own message");
  expect(waitFor([&]{return !shown(chat(service,mine.identity),idOf(own));}),"One's own removed message is still shown");
  expect(govern(service,mine.identity,{gov::ops::removeMessage(second)}).accepted,"A removal request must be signable: it is judged where it is shown");
  QCoreApplication::processEvents();waitFor([]{return false;},2600);
  expect(shown(chat(service,mine.identity),second),"Someone without the right removed another member's message");
  // The restricted channel says why they cannot write there.
  s=chat(service,mine.identity,"mersenne");expect(s.chatSend&&!s.chatSend->allowed&&!s.chatSend->reason.isEmpty(),"A channel closed to someone does not say so");
  const int sentBefore=node.submitted;bool rejected=false;QString why;service.services().sendChat({mine.identity,"mersenne","88888888-8888-4888-8888-888888888888","let me in"},[&](SendResult r){rejected=r.outcome==SendOutcome::Rejected;why=r.reason;});
  expect(rejected&&!why.isEmpty()&&node.submitted==sentBefore,"A message that every Horizon would hide was sent anyway");
  service.stop();
 }
 // Restart with a node that has forgotten everything: the decisions kept on disk are checked again and applied.
 {
  Node empty;empty.generation=QString(64,'e');
  CoreSocialService service(context,empty.crypto(),empty.rpc(),temp.filePath("outbox-2.json"));service.start();
  expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->roles.contains("og")&&v.governance->banned(stranger)&&v.governance->rooms.contains("mersenne")&&!v.governance->rooms.contains("lounge");}),
         "The decisions kept on disk were not applied after a restart");
  service.stop();
 }
 // The file on disk is not trusted: a decision whose signature does not hold is ignored.
 {
  QFile f(context.decisionsFile);expect(f.open(QIODevice::ReadOnly),"No decisions file");auto root=QJsonDocument::fromJson(f.readAll()).object();f.close();
  const auto forged=decisionBy(node,owner,{gov::ops::grant(stranger,"administrator"),gov::ops::lift(stranger,true)},now()+500);
  auto list=root.value("decisions").toArray();list.append(QJsonObject{{"message",QString::fromUtf8(forged)},{"signature","not-a-signature"}});root.insert("decisions",list);
  expect(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"Decisions file not writable");f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));f.close();
  Node empty;empty.generation=QString(64,'9');
  CoreSocialService service(context,empty.crypto(),empty.rpc(),temp.filePath("outbox-3.json"));service.start();
  expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->roles.contains("og");}),"The decisions were not read again");
  waitFor([]{return false;},600);
  const auto g=chat(service,me).governance;expect(g->banned(stranger)&&g->rolesOf(stranger).isEmpty(),"A decision with a false signature, written in the file, was applied");
  service.stop();
 }
 // No owner written in Horizon: nobody can change roles or channels; everyone still removes their own messages.
 {
  Node fresh;auto none=context;none.owners.clear();none.decisionsFile.clear();
  CoreSocialService service(none,fresh.crypto(),fresh.rpc(),temp.filePath("outbox-4.json"));service.start();
  expect(waitFor([&]{return chat(service,me).authenticated;}),"The chat did not open without owners");
  expect(!govern(service,me,{gov::ops::role({"og","OG","#f2c94c",50,{},true})}).accepted,"Without owners, someone could still create a role");
  const auto word=eventBy(fresh,owner,"global","mine");fresh.add(word);
  expect(waitFor([&]{return shown(chat(service,me),idOf(word));}),"A message did not arrive");
  expect(govern(service,me,{gov::ops::removeMessage(idOf(word))}).accepted&&waitFor([&]{return !shown(chat(service,me),idOf(word));}),"Without owners, one's own message cannot be removed");
  service.stop();
 }
 Q_UNUSED(late);
 std::printf("social governance service: %d checks passed\n",checks);return 0;
}
