#undef NDEBUG
// The chat's rights, through the service the interface talks to: decisions signed, read back from the node, judged,
// kept on disk, and what the reader is shown afterwards. The node and the wallet are fakes; nothing leaves this test.
#include "social/social_core_service.h"
#include "social/social_governance.h"
#include "social/social_faces.h"
#include "social/social_link_preview.h"
#include <QBuffer>
#include <QImage>
#include "social/social_signing_contract.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <functional>
#include <memory>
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
QByteArray eventBy(const Node& node,const QString& who,const QString& channel,const QString& text,qint64 at=QDateTime::currentMSecsSinceEpoch(),const QStringList& parents={}){
 QJsonObject b{{"v",1},{"genesis",node.genesis},{"origin","pgn-social://"+node.genesis},{"sender_script",who},{"signing_address","fixture-"+who.right(4)},{"device",QString(32,who.at(4))},{"channel",channel},{"created_ms",at},
               {"nonce",digest(QByteArray::number(++counter))},{"kind","chat"},{"bbcode_b64",QString::fromLatin1(text.toUtf8().toBase64())},{"parents",QJsonArray::fromStringList(parents)}};
 b.insert("event_id",digest("PGN/SOCIAL/EVENT-ID/1\n"+canonical(b)));return "PGN/SOCIAL/EVENT/1\n"+canonical(b);
}
QString idOf(const QByteArray& message){return QJsonDocument::fromJson(message.mid(message.indexOf('\n')+1)).object().value("event_id").toString();}
QByteArray decisionBy(const Node& node,const QString& who,const QJsonArray& ops,qint64 at=QDateTime::currentMSecsSinceEpoch()){return eventBy(node,who,gov::channelId(),gov::encode(ops,{},0,0,0),at);}
// A page of a channel. The answer may come a moment later, when the service first reads its history from the disk.
Snapshot chat(CoreSocialService& service,const Identity& identity,const QString& channel={},const QString& cursor={},int limit=100,bool newer=false){
 auto out=std::make_shared<Snapshot>();auto answered=std::make_shared<bool>(false);ReadRequest request{Section::Chat,identity};request.channel=channel;request.cursor=cursor;request.limit=limit;request.newer=newer;
 service.services().read(request,[out,answered](Snapshot s,QString){*out=std::move(s);*answered=true;});
 waitFor([answered]{return *answered;},4000);return *out;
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
 // The trials name their own owners: the miners written in Horizon (social_owners.h) are not part of them.
 CoreSocialContext context{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};context.owners={owner};context.ownerMiners.clear();context.decisionsFile=temp.filePath("chat/decisions.json");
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
  expect(waitFor([&]{return sent;}),"Nobody can write in a created channel");   // answered once the message is safe on disk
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
  expect(waitFor([&]{return rejected;})&&!why.isEmpty()&&node.submitted==sentBefore,"A message that every Horizon would hide was sent anyway");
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
 // ---- Two owners out of three set the third aside. Their votes outlive an owner's picture of the rules and a
 //      restart; what the owner set aside signs afterwards counts for nothing. ----
 {
  Node fresh;QTemporaryDir place;expect(place.isValid(),"No folder for the owners");
  auto trio=context;trio.owners={owner,og,moderator};trio.decisionsFile=place.filePath("trio/decisions.json");const QString thief=moderator;
  {
   CoreSocialService service(trio,fresh.crypto(),fresh.rpc(),place.filePath("outbox.json"));service.start();
   expect(waitFor([&]{return chat(service,me).authenticated;}),"The chat did not open for the three owners");
   const auto rules=[&]{return chat(service,me).governance;};
   fresh.add(decisionBy(fresh,thief,{gov::ops::role({"mine","Mine","#ff0000",150,gov::administratorPermissions(),false}),gov::ops::grant(stranger,"mine")},now()));
   expect(waitFor([&]{return rules()->roles.contains("mine")&&!rules()->rolesOf(stranger).isEmpty();}),"An owner's decision did not arrive");
   GovernResult vote;expect(waitFor([&]{vote=govern(service,me,{gov::ops::oust(thief,now()-3600000)},true);return vote.accepted||!vote.reason.contains("still being read");})&&vote.accepted,"An owner cannot vote about another owner");
   expect(govern(service,me,{gov::ops::oust(thief,now()-3600000)}).accepted,"An owner's vote was refused");
   expect(waitFor([&]{return rules()->votes.size()==1;})&&rules()->owner(thief)&&rules()->roles.contains("mine"),"One vote alone set an owner aside");
   expect(!govern(service,me,{gov::ops::oust(owner,now())}).accepted&&!govern(service,me,{gov::ops::oust(stranger,now())}).accepted,"A vote about oneself or about a member was signed");
   // The second owner's vote, from their own Horizon.
   fresh.add(decisionBy(fresh,og,{gov::ops::oust(thief,now()-1800000)},now()));
   expect(waitFor([&]{const auto g=rules();return !g->owner(thief)&&g->ousted.contains(thief)&&!g->roles.contains("mine")&&g->rolesOf(stranger).isEmpty();}),"Two owners did not set the third aside, or what it signed since the date given still counts");
   // Whatever it signs now is nobody's.
   fresh.add(decisionBy(fresh,thief,{gov::ops::grant(stranger,"administrator"),gov::ops::oust(owner,now())},now()+5));
   waitFor([]{return false;},600);expect(rules()->rolesOf(stranger).isEmpty()&&rules()->owner(owner)&&rules()->votes.size()==2,"An owner set aside still decides");
   // Another computer of mine: one side alone links nothing; both do. It gives no right, and nobody links themselves.
   expect(govern(service,me,{gov::ops::same(stranger)}).accepted,"A computer cannot be named as mine");
   expect(waitFor([&]{return rules()->link(owner,stranger)!=nullptr;})&&rules()->together.isEmpty(),"One side alone links two computers");
   fresh.add(decisionBy(fresh,stranger,{gov::ops::same(owner)},now()));
   expect(waitFor([&]{return rules()->together.value(owner).contains(stranger);})&&!rules()->owner(stranger)&&rules()->rolesOf(stranger).isEmpty(),"Two computers that each name the other are not linked, or one received a right");
   expect(!govern(service,me,{gov::ops::same(owner)}).accepted,"A computer was linked to itself");
   // Another owner's picture of the rules, dated after the votes: the older decisions are forgotten, not the votes.
   const auto at=now();const auto cut=gov::parts(gov::pictureOps(*rules(),at));expect(!cut.isEmpty(),"No picture of the rules to send");
   for(int i=0;i<cut.size();++i)fresh.add(eventBy(fresh,og,gov::channelId(),gov::encode(cut[i],"pz",cut.size(),i,at),at+i));
   expect(waitFor([&]{return rules()->snapshotAt==at;}),"An owner's picture of the rules was not applied");
   waitFor([]{return false;},300);expect(!rules()->owner(thief)&&rules()->ousted.contains(thief)&&rules()->votes.size()==2,"A picture of the rules brought back the owner set aside");
   expect(rules()->together.value(owner).contains(stranger),"A picture of the rules unlinked two computers of one person");
   service.stop();
  }
  // Restart on a node that has forgotten everything: the votes kept on disk still hold.
  {
   Node empty;empty.generation=QString(64,'6');
   CoreSocialService service(trio,empty.crypto(),empty.rpc(),place.filePath("outbox-2.json"));service.start();
   const bool held=waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->ousted.contains(thief)&&!v.governance->owner(thief);});
   if(!held){const auto v=chat(service,me);QFile f(place.filePath("trio/decisions.json"));const bool open=f.open(QIODevice::ReadOnly);const auto root=QJsonDocument::fromJson(f.readAll()).object();QStringList kinds;
    for(const auto row:root.value("decisions").toArray()){const auto body=QString::fromUtf8(QByteArray::fromBase64(row.toObject().value("message").toString().section("bbcode_b64=",1).section('\n',0,0).toLatin1()));kinds<<body.left(60).replace('\n',' ');}
    std::fprintf(stderr,"restart: authenticated=%d governance=%d votes=%d ousted=%d snapshotAt=%lld file=%d rows=%d\n%s\n",int(v.authenticated),int(bool(v.governance)),v.governance?int(v.governance->votes.size()):-1,v.governance?int(v.governance->ousted.size()):-1,
     v.governance?(long long)v.governance->snapshotAt:-1LL,int(open),int(root.value("decisions").toArray().size()),qPrintable(kinds.join("\n")));}
   expect(held,"The votes about an owner were lost with a restart");
   // Withdrawn: the owner is back.
   GovernResult back;expect(waitFor([&]{back=govern(service,me,{gov::ops::unoust(thief)},true);return back.accepted||!back.reason.contains("still being read");})&&govern(service,me,{gov::ops::unoust(thief)}).accepted,"A vote cannot be withdrawn");
   expect(waitFor([&]{const auto g=chat(service,me).governance;return g->owner(thief)&&g->ousted.isEmpty();}),"A withdrawn vote still sets the owner aside");
   expect(chat(service,me).governance->together.value(owner).contains(stranger),"A restart forgot that two computers are one person's");
   service.stop();
  }
 }
 // ---- Owners are miners. Horizon names a miner by a script it mines with; the chain's registry says which chat
 //      codes sign for that miner today, and those are the owners. A renewed code stops being one. ----
 {
  expect(chatOwnerMiners().size()==3&&chatOwners().isEmpty(),"Horizon ships with three owner miners and no owner code of its own");
  for(const auto& script:chatOwnerMiners())expect(gov::memberText(script)&&script.startsWith("0014")&&script.size()==44,"An owner miner is not written as a mining script");
  for(auto it=chatOwnerCodes().cbegin();it!=chatOwnerCodes().cend();++it)expect(gov::memberText(it.key())&&it.key().size()==44&&chatOwnerMiners().contains(it.value())&&!chatOwnerMiners().contains(it.key()),"An owner's chat code speaks for nobody");
  Node fresh;QTemporaryDir place;expect(place.isValid(),"No folder for the owner miners");
  const QString anchor="0014"+QString(40,'e'),renewed="0014"+QString(40,'f'),miner=QString(64,'1'),another=QString(64,'2');
  auto mined=context;mined.owners.clear();mined.ownerMiners={anchor};mined.decisionsFile=place.filePath("miners/decisions.json");
  // What the node lists for each miner: the codes that sign for it today. The owner miner has no public name here:
  // its codes are read all the same.
  QHash<QString,QStringList> registry{{miner,{anchor,owner}},{another,{stranger}}};bool listed=true;int asked=0;
  const auto ranking=[&](ReadRequest request,Services::Reply done){
   ++asked;if(!listed){done({},"Core RPC read failed (1): the node is not there");return;}
   Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="Trial registry";s.observedUtc=QDateTime::currentDateTimeUtc();
   const Provenance from{request.identity.genesis,"Trial registry",QDateTime::currentDateTimeUtc(),true};
   for(auto it=registry.cbegin();it!=registry.cend();++it){Miner m;m.id=it.key();m.name="Miner "+it.key().left(4);
    PublicIdentity p;p.operatorId=it.key();p.displayName=it.key()==miner?QString{}:QString("Somebody");p.signingScripts=*it;p.aliasesComplete=true;p.provenance=from;m.publicIdentity=p;s.miners.append(m);}
   LeaderboardPeriod period;period.anchor=QString(64,'c');period.height=10;period.total=s.miners.size();s.leaderboardPeriod=period;done(s,{});
  };
  // Asked until the service has finished reading its files; the answer it then gives is the one that counts.
  const auto asks=[&](CoreSocialService& service,const Identity& who,const QJsonArray& ops){
   GovernResult out;waitFor([&]{out=govern(service,who,ops,true);return out.accepted||!out.reason.contains("still being read");});return out;};
  {
   CoreSocialService service(mined,fresh.crypto(),fresh.rpc(),place.filePath("outbox.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(owner);}),"The chat code the chain lists for an owner miner is not an owner");
   const auto g=chat(service,me).governance;
   expect(asked>0&&g->owner(anchor)&&g->ownerOf(owner)==anchor&&!g->owner(stranger)&&!g->owner(og),"The owners are not exactly the codes of the miner written in Horizon");
   expect(asks(service,me,{gov::ops::role({"og","OG","#f2c94c",50,{},true})}).accepted&&govern(service,me,{gov::ops::role({"og","OG","#f2c94c",50,{},true})}).accepted,"An owner miner's chat code cannot decide");
   expect(waitFor([&]{return chat(service,me).governance->roles.contains("og");}),"An owner miner's decision is not applied");
   service.stop();
  }
  // A computer of the owner that never mined: its code, written in Horizon, decides as the same person
  // once the chain has named the owners, and never before: known alone, it would judge the decisions of the others.
  {
   auto second=mined;second.decisionsFile=place.filePath("second/decisions.json");second.ownerCodes={{owner,anchor},{stranger,QString("0014")+QString(40,'9')}};
   listed=false;registry[miner]={anchor};const int before=asked;
   {CoreSocialService service(second,fresh.crypto(),fresh.rpc(),place.filePath("outbox-early.json"));service.leaderboard=ranking;service.start();
    expect(waitFor([&]{const auto v=chat(service,me);return asked>before&&v.authenticated&&v.governance;})&&!chat(service,me).governance->owner(owner),"A written code decides before the chain has named the owners");
    service.stop();}
   listed=true;
   CoreSocialService service(second,fresh.crypto(),fresh.rpc(),place.filePath("outbox-second.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(owner);}),"The code of an owner's other computer is not an owner");
   const auto g=chat(service,me).governance;
   expect(g->ownerOf(owner)==anchor&&!g->owner(stranger),"A written code has a voice of its own, or speaks for a miner that is no owner");
   expect(asks(service,me,{gov::ops::role({"team","Team","#f2c94c",50,{},true})}).accepted,"An owner's other computer cannot manage the roles");
   service.stop();
  }
  {
   auto second=mined;second.decisionsFile=place.filePath("third/decisions.json");second.ownerCodes={{owner,anchor}};
   CoreSocialService service(second,fresh.crypto(),fresh.rpc(),place.filePath("outbox-third.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(anchor);})&&chat(service,me).governance->owner(owner),"The chain's list takes the owner's other computer away");
   registry[miner]={anchor,owner};
   service.stop();
  }
  // Horizon starts while the node cannot say who the miners are: the owners known last time still hold.
  {
   listed=false;
   CoreSocialService service(mined,fresh.crypto(),fresh.rpc(),place.filePath("outbox.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(owner)&&v.governance->roles.contains("og");}),"Without the registry, the owners known last time are forgotten");
   service.stop();
  }
  // The miner renews its chat code: the old one is nobody's, and what it decided waits for its owner's word.
  {
   listed=true;registry[miner]={anchor,renewed};
   CoreSocialService service(mined,fresh.crypto(),fresh.rpc(),place.filePath("outbox.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&!v.governance->owner(owner)&&v.governance->owner(renewed);}),"A renewed chat code still speaks for the owner miner");
   expect(waitFor([&]{return !chat(service,me).governance->roles.contains("og");}),"What a code no longer listed had decided still holds without its owner's word");
   expect(!asks(service,me,{gov::ops::role({"mine","Mine","#ff0000",150,gov::administratorPermissions(),false})}).accepted
          &&!govern(service,me,{gov::ops::role({"mine","Mine","#ff0000",150,gov::administratorPermissions(),false})}).accepted,"A chat code the miner renewed still decides");
   service.stop();
  }
  // The owner, with the new code, says which code was theirs and until when: what it had decided is in force again.
  {
   auto heir=mined;heir.identity.subject=renewed;heir.address="fixture-ffff";heir.device=QString(32,'f');const auto mineNow=heir.identity;
   CoreSocialService service(heir,fresh.crypto(),fresh.rpc(),place.filePath("outbox-heir.json"));service.leaderboard=ranking;service.start();
   expect(waitFor([&]{const auto v=chat(service,mineNow);return v.authenticated&&v.governance&&v.governance->owner(renewed);}),"The new chat code of the owner miner is not an owner");
   expect(asks(service,mineNow,{gov::ops::heir(owner,now())}).accepted&&govern(service,mineNow,{gov::ops::heir(owner,now())}).accepted,"An owner cannot say which code was theirs");
   expect(waitFor([&]{const auto g=chat(service,mineNow).governance;return g->roles.contains("og")&&!g->owner(owner);}),"What the old code had decided is not taken over by the new one");
   service.stop();
  }
  // More miners in the ranking than the registry of names reads (500): the owners are found all the same, by the
  // identity written in Horizon, and a code that two miners claim speaks for neither.
  {
   QTemporaryDir room;expect(room.isValid(),"No folder for the crowded ranking");
   auto crowded=mined;crowded.decisionsFile=room.filePath("decisions.json");int pagesAsked=0;bool claimedTwice=false;
   const auto wide=[&](ReadRequest request,Services::Reply done){
    ++pagesAsked;const int total=620,first=request.cursor.toInt(),last=qMin(total,first+qMax(1,request.limit));
    Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="Trial registry";s.observedUtc=QDateTime::currentDateTimeUtc();
    const Provenance from{request.identity.genesis,"Trial registry",QDateTime::currentDateTimeUtc(),true};
    for(int i=first;i<last;++i){Miner m;m.id=QString("%1").arg(i+16,64,16,QChar('0'));m.name=QString("Miner %1").arg(i);
     PublicIdentity p;p.operatorId=m.id;p.displayName="Somebody";p.aliasesComplete=true;p.provenance=from;
     p.signingScripts=i==580?QStringList{anchor,owner}:i==610&&claimedTwice?QStringList{owner}:QStringList{"0014"+QString("%1").arg(i+16,40,16,QChar('0'))};
     if(i==42)p.aliasesComplete=false;   // one miner whose list of codes is not complete stops nothing
     m.publicIdentity=p;s.miners.append(m);}
    if(last<total)s.nextCursor=QString::number(last);
    LeaderboardPeriod period;period.anchor=QString(64,'c');period.height=10;period.total=total;s.leaderboardPeriod=period;done(s,{});};
   {Node other;CoreSocialService service(crowded,other.crypto(),other.rpc(),room.filePath("outbox.json"));service.leaderboard=wide;service.start();
    expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(owner)&&v.governance->ownerOf(owner)==anchor;},40000),"With more miners than the registry of names reads, the owners written in Horizon are not found");
    expect(pagesAsked>=7&&!chat(service,me).governance->owner(stranger)&&!chat(service,me).governance->owner("0014"+QString("%1").arg(16,40,16,QChar('0'))),"The owners of a crowded ranking are not exactly the codes of the miner written in Horizon");
    service.stop();}
   claimedTwice=true;QTemporaryDir second;expect(second.isValid(),"No second folder for the crowded ranking");crowded.decisionsFile=second.filePath("decisions.json");
   {Node other;CoreSocialService service(crowded,other.crypto(),other.rpc(),second.filePath("outbox.json"));service.leaderboard=wide;service.start();
    expect(waitFor([&]{const auto v=chat(service,me);return v.authenticated&&v.governance&&v.governance->owner(anchor);},40000),"The owner miner of a crowded ranking is not found when one of its codes is disputed");
    expect(!chat(service,me).governance->owner(owner),"A chat code that two miners claim speaks for an owner");
    service.stop();}
  }
 }
 // ---- Profile pictures: chosen from a file, signed, carried by the node, kept on disk, read back from there. ----
 {
  Node fresh;QTemporaryDir place;expect(place.isValid(),"No folder for the pictures");
  auto a=context;a.decisionsFile=place.filePath("a/decisions.json");
  auto b=context;b.identity.subject=og;b.address="fixture-bbbb";b.device=QString(32,'b');b.decisionsFile=place.filePath("b/decisions.json");
  const auto drawn=[](int w,int h,int tint){QImage image(w,h,QImage::Format_RGB32);for(int y=0;y<h;++y)for(int x=0;x<w;++x)image.setPixel(x,y,qRgb((x*3+tint)%256,(y*2)%256,(x+y+tint)%256));return image;};
  expect(drawn(640,400,0).save(place.filePath("photo.png"))&&drawn(300,500,90).save(place.filePath("second.png")),"The trial photos could not be written");
  {QFile junk(place.filePath("notes.png"));expect(junk.open(QIODevice::WriteOnly)&&junk.write("this is not a picture")>0,"No junk file");}
  const auto pictures=[&]{int n=0;for(const auto& row:fresh.rows)if(row.toObject().value("canonical_message").toString().contains("\"channel\":\""+faces::channelId()+"\""))++n;return n;};
  const auto faceOf=[&](CoreSocialService& service,const Identity& identity,const QString& member){const auto s=chat(service,identity);return s.faces?s.faces->value(member):Face{};};
  const auto choose=[&](CoreSocialService& service,const Identity& identity,const QString& file,bool remove=false){
   // Asked again only while the service says it is still starting; never twice once it has answered for good.
   static int n=0;FaceResult out;QElapsedTimer clock;clock.start();
   for(;;){bool answered=false;service.services().setFace({identity,QString("11111111-1111-4111-8111-%1").arg(++n,12,10,QChar('0')),file,remove},[&](FaceResult r){out=std::move(r);answered=true;});
    expect(waitFor([&]{return answered;},20000),"A profile picture got no answer");
    if(out.accepted||!(out.reason.contains("still being read")||out.reason.contains("not connected"))||clock.elapsed()>6000)break;
    waitFor([]{return false;},30);}
   lastReason=out.reason;return out;};
  {
   CoreSocialService one(a,fresh.crypto(),fresh.rpc(),place.filePath("outbox-a.json")),two(b,fresh.crypto(),fresh.rpc(),place.filePath("outbox-b.json"));one.start();two.start();
   expect(waitFor([&]{return chat(one,a.identity).authenticated&&chat(two,b.identity).authenticated;}),"The chat did not open for the pictures");
   // A file that is not a picture: refused with a reason, nothing signed.
   auto answer=choose(one,a.identity,place.filePath("notes.png"));
   expect(!answer.accepted&&!answer.reason.isEmpty()&&pictures()==0,"A file that is not a picture was sent as a profile picture");
   // A photo far larger than a thumbnail: cut to a square, reduced, and sent in a few messages.
   answer=choose(one,a.identity,place.filePath("photo.png"));
   expect(answer.accepted,"A profile picture was refused");
   const auto mine=faceOf(one,a.identity,owner);
   expect(!mine.jpeg.isEmpty()&&mine.jpeg.size()<=faces::MaxBytes&&faces::checked(mine.jpeg).size()==QSize(faces::Side,faces::Side),"The profile picture is not a small square of the expected size");
   const int sent=pictures();expect(sent>=1&&sent<=faces::MaxParts,"A profile picture took more messages than allowed");
   // The other Horizon, another member: the same picture, and no message shown in any conversation.
   expect(waitFor([&]{return faceOf(two,b.identity,owner).jpeg==mine.jpeg;}),"The profile picture did not reach another Horizon");
   expect(chat(two,b.identity).entries.isEmpty()&&chat(two,b.identity).channels->size()==shippedChannels().size(),"A profile picture shows as a message or as a channel");
   // Read again from the node: the picture is not sent a second time by anyone.
   waitFor([]{return false;},400);expect(pictures()==sent,"A profile picture travelled again though nothing changed");
   // A second computer of the same identity: it shows the picture chosen on the first one.
   auto twin=a;twin.device=QString(32,'9');twin.decisionsFile=place.filePath("twin/decisions.json");
   CoreSocialService other(twin,fresh.crypto(),fresh.rpc(),place.filePath("outbox-twin.json"));other.start();
   expect(waitFor([&]{return faceOf(other,twin.identity,owner).jpeg==mine.jpeg;}),"Another computer of the same identity does not show its picture");
   // Changed on the second computer: the first one follows, whatever picture it had.
   answer=choose(other,twin.identity,place.filePath("second.png"));expect(answer.accepted,"The picture could not be changed from the second computer");
   const auto changed=faceOf(other,twin.identity,owner);expect(!changed.jpeg.isEmpty()&&changed.jpeg!=mine.jpeg,"The second picture is the first one");
   expect(waitFor([&]{return faceOf(one,a.identity,owner).jpeg==changed.jpeg&&faceOf(two,b.identity,owner).jpeg==changed.jpeg;}),"A changed picture did not replace the old one everywhere");
   other.stop();
   // What a stranger's Horizon may send: nonsense, a picture of another size, pieces that do not fit. None is shown.
   const auto send=[&](const QString& who,const QStringList& texts,qint64 at){for(int i=0;i<texts.size();++i)fresh.add(eventBy(fresh,who,faces::channelId(),texts[i],at+i));};
   const auto jpegOf=[&](const QImage& image){QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"jpeg",60);return bytes;};
   send(stranger,{"{\"v\":1,\"id\":\"zz\"}","hello","[b]picture[/b]"},now());
   send(stranger,faces::encode(jpegOf(drawn(64,64,5)),"00000000000000a1"),now()+10);
   {QByteArray png;QBuffer buffer(&png);buffer.open(QIODevice::WriteOnly);drawn(faces::Side,faces::Side,7).save(&buffer,"png");
    QStringList forged;const auto base=png.left(6000).toBase64();forged<<QString("{\"d\":\"%1\",\"i\":0,\"id\":\"00000000000000a2\",\"n\":1,\"v\":1}").arg(QString::fromLatin1(base.left(faces::ChunkChars)));send(stranger,forged,now()+20);}
   {// A picture rich enough to need two messages, with its last one missing.
    QImage rich(faces::Side,faces::Side,QImage::Format_RGB32);for(int y=0;y<faces::Side;++y)for(int x=0;x<faces::Side;++x)rich.setPixel(x,y,qRgb((x*37+y*91)%256,(x*x+y*17)%256,(x*y+9)%256));
    QStringList cut;for(int quality=30;quality<=95&&cut.size()<2;quality+=5){QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);rich.save(&buffer,"jpeg",quality);if(bytes.size()<=faces::MaxBytes)cut=faces::encode(bytes,"00000000000000a3");}
    expect(cut.size()>=2,"The trial picture fits one message: nothing to cut");cut.removeLast();send(stranger,cut,now()+30);}
   waitFor([]{return false;},700);
   expect(faceOf(two,b.identity,stranger).jpeg.isEmpty()&&faceOf(one,a.identity,stranger).jpeg.isEmpty(),"A malformed profile picture is shown");
   // And a well-formed one, as another Horizon signs it, is.
   const auto good=jpegOf(drawn(faces::Side,faces::Side,40));send(stranger,faces::encode(good,"00000000000000a4"),now()+40);
   expect(waitFor([&]{return faceOf(two,b.identity,stranger).jpeg==good;}),"A member's picture, sent by their own Horizon, is not shown");
   // An older picture arriving late does not replace a newer one.
   send(stranger,faces::encode(jpegOf(drawn(faces::Side,faces::Side,80)),"00000000000000a5"),now()-600000);
   waitFor([]{return false;},500);expect(faceOf(two,b.identity,stranger).jpeg==good,"An older picture replaced a newer one");
   // Another member's picture, to stay.
   const auto kept=jpegOf(drawn(faces::Side,faces::Side,120));send(moderator,faces::encode(kept,"00000000000000a6"),now()+50);
   expect(waitFor([&]{return faceOf(two,b.identity,moderator).jpeg==kept;}),"A second member's picture is not shown");
   const auto onDisk=[&](const QByteArray& jpeg){QFile f(place.filePath("b/chat-pictures.json"));return f.open(QIODevice::ReadOnly)&&f.readAll().contains(jpeg.toBase64());};
   expect(waitFor([&]{return onDisk(good)&&onDisk(kept);}),"The pictures are not kept on this computer's disk");
   // The owner takes the stranger's picture down: every Horizon deletes it, memory and disk, and does not fetch it
   // again from the node, which still carries it.
   const auto published=faceOf(two,b.identity,stranger).time;
   expect(!govern(two,b.identity,{gov::ops::removeFace(stranger,now())}).accepted,"A plain member took a picture down");
   expect(govern(one,a.identity,{gov::ops::removeFace(stranger,now())}).accepted,"An owner cannot take a member's picture down");
   expect(waitFor([&]{const auto g=chat(two,b.identity).governance;return g&&!g->faceShown(stranger,published)&&g->faceShown(stranger,now()+100000);}),"A picture taken down still shows on another Horizon");
   expect(waitFor([&]{return faceOf(two,b.identity,stranger).jpeg.isEmpty()&&faceOf(one,a.identity,stranger).jpeg.isEmpty()&&!onDisk(good);}),"A picture taken down stays in memory or on the disk");
   expect(faceOf(two,b.identity,moderator).jpeg==kept&&onDisk(kept),"Taking one picture down deleted another one");
   // A Horizon that starts and reads everything again from the node does not bring it back.
   {auto late=b;late.device=QString(32,'8');late.decisionsFile=place.filePath("late/decisions.json");
    const auto kept2=[&]{QFile f(place.filePath("late/chat-pictures.json"));return f.open(QIODevice::ReadOnly)&&f.readAll().contains(good.toBase64());};
    // Not even for a moment (24 Dec 2026): the node gives the picture before the decision that takes it down, and
    // the rules are computed at the end of each page only. Each time this Horizon says something changed, what it
    // shows and what it wrote are looked at: the picture must never be there. (The page is asked for without waiting:
    // the service answers a plain page in the same call.)
    bool flashed=false;
    CoreSocialService third(late,fresh.crypto(),fresh.rpc(),place.filePath("outbox-late.json"));
    third.changed=[&]{ReadRequest request{Section::Chat,late.identity};request.limit=100;
     third.services().read(request,[&](Snapshot s,QString){if(s.faces&&!s.faces->value(stranger).jpeg.isEmpty())flashed=true;});
     if(kept2())flashed=true;};
    third.start();
    expect(waitFor([&]{const auto v=chat(third,late.identity);return v.governance&&v.governance->faceless.contains(stranger)&&faceOf(third,late.identity,moderator).jpeg==kept;}),"A Horizon that starts does not receive the pictures and the rules");
    expect(waitFor([&]{return faceOf(third,late.identity,stranger).jpeg.isEmpty()&&!kept2();}),"A Horizon that starts keeps a picture that was taken down");
    waitFor([]{return false;},400);expect(faceOf(third,late.identity,stranger).jpeg.isEmpty()&&!kept2(),"A picture that was taken down came back from the node");
    expect(!flashed,"A picture that was taken down was shown or written for a moment on a Horizon that starts");
    third.changed={};
    third.stop();}
   // The picture they publish afterwards is theirs to show.
   const auto next=jpegOf(drawn(faces::Side,faces::Side,200));send(stranger,faces::encode(next,"00000000000000a7"),now()+2000);
   expect(waitFor([&]{return faceOf(two,b.identity,stranger).jpeg==next;}),"After a picture was taken down, the member's next one is not shown");
   // A banned member has no picture any more, on any disk.
   expect(govern(one,a.identity,{gov::ops::ban(stranger,"trial",now())}).accepted,"An owner cannot ban");
   expect(waitFor([&]{return faceOf(two,b.identity,stranger).jpeg.isEmpty()&&!onDisk(next);}),"A banned member's picture stays in memory or on the disk");
   // A member changes picture while a decision of the same page is still to be judged: the picture already shown
   // stays until the new one is judged. Never an empty moment between the two (24 Dec 2026). Each time this Horizon
   // says something changed, what it shows for this member is looked at.
   {const auto newer=jpegOf(drawn(faces::Side,faces::Side,160));bool blank=false,other=false;
    two.changed=[&]{ReadRequest request{Section::Chat,b.identity};request.limit=100;
     two.services().read(request,[&](Snapshot s,QString){if(!s.faces)return;const auto face=s.faces->value(moderator).jpeg;
      if(face.isEmpty())blank=true;else if(face!=kept&&face!=newer)other=true;});};
    send(moderator,faces::encode(newer,"00000000000000a8"),now()+3000);
    fresh.add(decisionBy(fresh,owner,{gov::ops::role({"shade","Shade","#808080",10,{},false})},now()));
    expect(waitFor([&]{return faceOf(two,b.identity,moderator).jpeg==newer;}),"A member's new picture is not shown");
    two.changed={};
    expect(!blank,"Between a member's two pictures there was a moment without any");
    expect(!other,"Between a member's two pictures another one was shown");
    expect(waitFor([&]{return onDisk(newer)&&!onDisk(kept);}),"The new picture did not take the place of the older one on the disk");}
   one.stop();two.stop();
  }
  // Restart on a node that has forgotten everything: the pictures come from this computer's disk.
  {
   Node empty;empty.generation=QString(64,'7');
   CoreSocialService again(b,empty.crypto(),empty.rpc(),place.filePath("outbox-b2.json"));again.start();
   expect(waitFor([&]{return chat(again,b.identity).authenticated&&!faceOf(again,b.identity,owner).jpeg.isEmpty()&&!faceOf(again,b.identity,moderator).jpeg.isEmpty();}),"The pictures kept on disk were not read after a restart");
   expect(faceOf(again,b.identity,stranger).jpeg.isEmpty(),"A deleted picture came back from the disk");
   expect(empty.rows.isEmpty(),"Reading the pictures from the disk sent something");
   again.stop();
  }
  // The file on disk is not trusted either: bytes that are not a picture of the expected shape are left out.
  {
   QFile f(place.filePath("b/chat-pictures.json"));expect(f.open(QIODevice::ReadOnly),"No pictures file");auto root=QJsonDocument::fromJson(f.readAll()).object();f.close();
   auto list=root.value("pictures").toArray();list.append(QJsonObject{{"m","0014"+QString(40,'e')},{"t",double(now())},{"id","00000000000000b1"},{"d",QString::fromLatin1(QByteArray("not a picture").toBase64())}});root.insert("pictures",list);
   expect(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"Pictures file not writable");f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));f.close();
   Node empty;empty.generation=QString(64,'8');
   CoreSocialService again(b,empty.crypto(),empty.rpc(),place.filePath("outbox-b3.json"));again.start();
   expect(waitFor([&]{return chat(again,b.identity).authenticated&&!faceOf(again,b.identity,owner).jpeg.isEmpty();}),"The pictures were not read again");
   expect(faceOf(again,b.identity,"0014"+QString(40,'e')).jpeg.isEmpty(),"Bytes written in the pictures file were shown without being checked");
   // Removing one's picture: one small message, and the picture is gone from this computer too.
   const auto answer=choose(again,b.identity,{},true);expect(answer.accepted,"Removing a picture one never had is refused");
   again.stop();
  }
  {
   // The owner removes theirs: gone for them and for the others.
   CoreSocialService one(a,fresh.crypto(),fresh.rpc(),place.filePath("outbox-a2.json")),two(b,fresh.crypto(),fresh.rpc(),place.filePath("outbox-b4.json"));one.start();two.start();
   expect(waitFor([&]{return chat(one,a.identity).authenticated&&!faceOf(two,b.identity,owner).jpeg.isEmpty();}),"The owner's picture was lost");
   const int before=pictures();expect(choose(one,a.identity,{},true).accepted&&pictures()==before+1,"Removing one's picture is refused, or takes more than one message");
   expect(waitFor([&]{return faceOf(two,b.identity,owner).jpeg.isEmpty()&&faceOf(one,a.identity,owner).jpeg.isEmpty();}),"A removed profile picture still shows");
   one.stop();two.stop();
  }
 }
 // ---- The archive of the conversations: what this Horizon verified is kept on this computer, read back from there
 // when the node no longer has it, checked again, and erased when a moderator removes it. ----
 {
  QTemporaryDir place;expect(place.isValid(),"No temporary folder for the archive");
  const QString file=place.filePath("chat/chat-history.jsonl");
  const auto lines=[&file]{QFile f(file);QList<QByteArray> out;if(f.open(QIODevice::ReadOnly))for(const auto& line:f.readAll().split('\n'))if(!line.isEmpty())out<<line;return out;};
  const auto onDisk=[&lines](const QString& id){for(const auto& line:lines())if(line.contains(id.toLatin1()))return true;return false;};
  CoreSocialContext keeper{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};keeper.owners={owner};keeper.ownerMiners.clear();keeper.decisionsFile=place.filePath("chat/decisions.json");
  const auto base=now()-600000;QStringList quiet5;QString removedId;
  {
   Node relay;CoreSocialService service(keeper,relay.crypto(),relay.rpc(),place.filePath("outbox-1.json"));service.start();
   expect(waitFor([&]{return chat(service,keeper.identity).authenticated;}),"The chat did not open for the archive");
   for(int i=0;i<5;++i){const auto m=eventBy(relay,og,"mining",QString("quiet %1").arg(i),base+i);quiet5<<idOf(m);relay.add(m);}
   expect(waitFor([&]{return chat(service,keeper.identity,"mining").entries.size()==5;}),"The messages of a quiet channel did not arrive");
   expect(waitFor([&]{return lines().size()==5;}),"A verified message is not written on this computer");
   // A decision is not a conversation: it has its own file.
   expect(govern(service,keeper.identity,{gov::ops::grant(moderator,"moderator")}).accepted&&waitFor([&]{return chat(service,keeper.identity).governance->has(moderator,gov::perm::Ban);}),"A decision was refused beside the archive");
   expect(lines().size()==5,"A decision was written among the conversations");
   // A busy channel pushes the quiet one out of the node's memory and out of this service's: its history stays.
   for(int i=0;i<1100;++i)relay.add(eventBy(relay,stranger,"global",QString("busy %1").arg(i),base+1000+i));
   expect(waitFor([&]{const auto s=chat(service,keeper.identity);return !s.entries.isEmpty()&&s.entries.last().body=="busy 1099";},60000),"A busy channel did not arrive whole");
   expect(waitFor([&]{return lines().size()==1105;},20000),"The busy channel is not whole on this computer");
   auto s=chat(service,keeper.identity,"mining");
   expect(s.entries.size()==5&&s.entries.first().id==quiet5.first()&&s.entries.last().id==quiet5.last(),"A quiet channel lost its history when another one filled the memory");
   // Going back in the busy channel: every message once, oldest last, to the very first one.
   QStringList seen;QString cursor;int pages=0;
   do{s=chat(service,keeper.identity,"global",cursor);for(int i=s.entries.size()-1;i>=0;--i)seen<<s.entries[i].body;cursor=s.nextCursor;++pages;}while(!cursor.isEmpty()&&pages<40);
   bool whole=seen.size()==1100;for(int i=0;whole&&i<seen.size();++i)whole=seen[i]==QString("busy %1").arg(1099-i);
   expect(whole&&pages==11,"Going back in a long channel skips, repeats or stops before its first message");
   // Coming down again from far back: the page after a message, to the latest one.
   {const auto first=chat(service,keeper.identity,"global",{},100);QString at;for(int back=0;back<3;++back){const auto page=chat(service,keeper.identity,"global",at.isEmpty()?first.nextCursor:at);at=page.nextCursor;}
    // `at` is the oldest message of the third page back: "busy 700".
    auto next=chat(service,keeper.identity,"global",at,100,true);
    expect(next.entries.size()==100&&next.entries.first().body=="busy 701"&&next.entries.last().body=="busy 800"&&next.newerRemain&&next.nextCursor.isEmpty(),"The page after a message is not the hundred messages that follow it");
    next=chat(service,keeper.identity,"global",next.entries.last().id,100,true);
    expect(next.entries.size()==100&&next.entries.first().body=="busy 801"&&next.entries.last().body=="busy 900"&&next.newerRemain,"Coming down a second page skips or repeats");
    const auto last=chat(service,keeper.identity,"global",first.entries[first.entries.size()-41].id,100,true);
    expect(last.entries.size()==40&&last.entries.last().body=="busy 1099"&&!last.newerRemain,"The last page forward does not end on the latest message, or says more remains");
    const auto none=chat(service,keeper.identity,"global",first.entries.last().id,100,true);
    expect(none.entries.isEmpty()&&!none.newerRemain,"After the latest message there is something");
    const auto lost=chat(service,keeper.identity,"global",QString(64,'f'),100,true);
    expect(lost.entries.isEmpty()&&!lost.newerRemain,"A message this node does not hold has a page after it");}
   // Removing a message erases it from this computer too, and nothing else.
   // Another program reads the file at that moment (an antivirus, a backup): Windows then refuses to write it again.
   // The erasure is not forgotten: it is asked again and done once the file is free.
   removedId=quiet5[2];
   {QFile reader(file);expect(reader.open(QIODevice::ReadOnly),"The test cannot hold the archive open");
    expect(govern(service,keeper.identity,{gov::ops::removeMessage(removedId)}).accepted,"An owner cannot remove an archived message");
    waitFor([]{return false;},1500);
    const bool still=reader.seek(0)&&reader.readAll().contains(removedId.toLatin1());
    s=chat(service,keeper.identity,"mining");expect(!shown(s,removedId),"A removed message is shown while its erasure from the disk waits");
#ifdef Q_OS_WIN
    expect(still,"The test no longer holds the archive against being written again");
#else
    (void)still;
#endif
   }
   expect(waitFor([&]{return !onDisk(removedId);},20000),"A removed message stays written on this computer");
   expect(lines().size()==1104&&onDisk(quiet5[1])&&onDisk(quiet5[3]),"Erasing one message erased others");
   s=chat(service,keeper.identity,"mining");expect(s.entries.size()==4&&!shown(s,removedId),"A removed message comes back from the disk");
   service.stop();
  }
  // Someone edits the file: a message whose signature no longer fits is not shown; a line cut short is dropped.
  {auto all=lines();int at=-1;for(int i=0;i<all.size();++i)if(all[i].contains(quiet5[4].toLatin1()))at=i;expect(at>=0,"The last quiet message is not on the disk");
   auto forged=QJsonDocument::fromJson(all[at]).object();forged.insert("s",signature("something else"));all[at]=QJsonDocument(forged).toJson(QJsonDocument::Compact);
   QFile f(file);expect(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"The archive cannot be rewritten by the test");for(const auto& line:all){f.write(line);f.write("\n");}f.write("{\"m\":\"PGN/SOCIAL/EVENT/1");}
  {
   // The node restarted and remembers nothing: the conversations come from this computer.
   Node relay;relay.generation=QString(64,'d');CoreSocialService service(keeper,relay.crypto(),relay.rpc(),place.filePath("outbox-2.json"));service.start();
   expect(waitFor([&]{return chat(service,keeper.identity).authenticated;}),"The chat did not open on an empty node");
   Snapshot s;expect(waitFor([&]{s=chat(service,keeper.identity,"mining");return s.entries.size()==3;}),"The history kept on this computer is not shown when the node has forgotten it");
   expect(s.entries[0].id==quiet5[0]&&s.entries[1].id==quiet5[1]&&s.entries[2].id==quiet5[3]&&s.entries[0].body=="quiet 0","What comes back from the disk is not what was written, in its order");
   expect(!shown(s,quiet5[4]),"A message whose signature does not fit was shown from the disk");
   expect(!shown(s,removedId),"A removed message came back after a restart");
   s=chat(service,keeper.identity,"global");expect(s.entries.size()==100&&s.entries.last().body=="busy 1099"&&!s.nextCursor.isEmpty(),"A long channel does not open on its latest messages from the disk");
   expect(waitFor([&]{const auto all=lines();return all.size()==1104&&all.last().endsWith('}');}),"A line cut short stays in the file");
   // A new message joins what was kept.
   const auto fresh=eventBy(relay,og,"mining","after the restart");relay.add(fresh);
   expect(waitFor([&]{const auto page=chat(service,keeper.identity,"mining");return page.entries.size()==4&&page.entries.last().id==idOf(fresh);}),"A new message does not follow the history kept on this computer");
   expect(waitFor([&]{return lines().size()==1105;}),"A new message is not added to the history kept");
   service.stop();
  }
 }
 // Reactions under a message: written beside the channel, several in one signed message; counted for each emoji
 // from each member's latest word, never listed as messages, never unread, and no reader signs a receipt for them; a
 // banned member's count for nothing; the reader's own are told apart; a moderator takes down someone else's.
 {Node relay;QTemporaryDir place;expect(place.isValid(),"No folder for the reactions");
  const QString ann="0014"+QString(40,'a'),bob="0014"+QString(40,'b'),cat="0014"+QString(40,'c');
  CoreSocialContext reader{{relay.genesis,ann},"fixture-A",QString(32,'a'),"global","Isolated test"};reader.owners={ann};reader.ownerMiners.clear();reader.decisionsFile=place.filePath("chat/decisions.json");
  const qint64 t=QDateTime::currentMSecsSinceEpoch()-600000;const QString up=QString::fromUtf8("\U0001F44D"),fire=QString::fromUtf8("\U0001F525"),side=chatSideChannel("global");
  const auto first=eventBy(relay,bob,"global","A new maximal gap",t),second=eventBy(relay,cat,"global","Well done",t+1000);relay.add(first);relay.add(second);
  const QString target=idOf(first),other=idOf(second);
  const auto marks=[](std::initializer_list<ReactionMark> list){return chatReactionsText(QVector<ReactionMark>(list));};
  relay.add(eventBy(relay,bob,side,marks({{target,up,true}}),t+2000));
  // Five reactions in one signed message; on the second message one is added and taken back: the last word wins.
  relay.add(eventBy(relay,cat,side,marks({{target,up,true},{target,fire,true},{target,":gap:",true},{other,fire,true},{other,fire,false}}),t+3000));
  const auto words=eventBy(relay,cat,"global",marks({{target,up,true}}),t+6000);relay.add(words);          // written in the channel itself: an ordinary message
  relay.add(eventBy(relay,bob,side,marks({{target,fire,true}})+" hello",t+7000));                           // not only reactions: nothing of it counts
  relay.add(eventBy(relay,bob,side,"Just words beside the channel",t+7500));
  // Dated two minutes before the message it is put on (a way to slip under a ban or a rule decided since): not counted.
  relay.add(eventBy(relay,cat,side,marks({{target,QString::fromUtf8("\u2B50"),true}}),t-120000));
  expect(chatReactionText(up)&&chatReactionText(":gap:")&&!chatReactionText("hello")&&!chatReactionText(up+" x")&&!chatReactionText(":Gap:")&&!chatReactionText("")&&!chatReactionText("[b]")&&!chatReactionText(QString::fromUtf8("\u00e9t\u00e9")),"What may be a reaction is not told from words");
  {const auto read=chatReactions(marks({{target,up,true},{other,":gap:",false}}));
   expect(read.size()==2&&read[0].message==target&&read[0].emoji==up&&read[0].on&&read[1].message==other&&read[1].emoji==":gap:"&&!read[1].on,"Reactions written together do not read back as they were");
   QVector<ReactionMark> many;for(int n=0;n<ChatReactionMarks;++n)many.append({target,up.repeated(16),true});   // the longest a reaction may be
   expect(chatReactionsText(many).size()<=4000&&chatReactions(chatReactionsText(many)).size()==ChatReactionMarks,"As many reactions as one message may hold do not fit in it");
   many.append({target,up,true});
   expect(chatReactions(chatReactionsText(many)).isEmpty()&&chatReactions(chatReactMark()).isEmpty()&&chatReactions(chatReactMark()+"+"+up+"@short").isEmpty()&&chatReactions(chatReactMark()+up+"@"+target).isEmpty()&&chatReactions("+"+up+"@"+target).isEmpty(),"A message that is not only reactions reads as reactions");}
  CoreSocialService service(reader,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
  expect(waitFor([&]{return chat(service,reader.identity).entries.size()==3;},8000),"Reactions are listed as messages, or a message of the channel that looks like reactions is hidden");
  const auto under=[](const Snapshot& snap,const QString& id){for(const auto& e:snap.entries)if(e.id==id)return e.reactions.value_or(QVector<Reaction>{});return QVector<Reaction>{};};
  expect(waitFor([&]{return under(chat(service,reader.identity),target).size()==3;},8000),"Reactions written beside the channel are not under their message");
  auto s=chat(service,reader.identity);auto list=under(s,target);
  expect(list.size()==3&&list[0].id==up&&list[0].count==QString("2")&&!list[0].selected&&list[1].id==fire&&list[1].count==QString("1")&&list[2].id==":gap:","Reactions are not counted per emoji, in the order they came (those signed together: in the order they were clicked)");
  expect(list.size()==3&&list[0].label.contains(", ")&&!list[0].label.contains("You")&&list[0].who==QStringList{bob,cat}&&list[0].names.size()==2&&under(s,other).isEmpty()&&shown(s,idOf(words)),"Who reacted is not told, or a reaction taken back in the same message counts");
  expect(s.chatReact&&s.chatReact->allowed,"An owner cannot react");
  // Unread: the three messages count; nothing written beside the channel does.
  {ReadRequest request{Section::Chat,reader.identity};request.channel="mining";request.readMarks.insert("global",t-1);Snapshot seen;bool answered=false;
   service.services().read(request,[&](Snapshot got,QString){seen=std::move(got);answered=true;});waitFor([&]{return answered;},4000);
   int waiting=-1;if(seen.channels)for(const auto& room:*seen.channels)if(room.id=="global")waiting=room.unread;
   expect(waiting==3,"Reactions count as unread messages");}
  // Receipts: one for each message of the channel, none for what is written beside it.
  const auto receipts=[&relay,&side](bool beside){int n=0;for(const auto& r:relay.rows){const auto m=r.toObject().value("canonical_message").toString().toUtf8();if(!m.startsWith("PGN/SOCIAL/RECEIPT/1\n"))continue;
    const bool there=QJsonDocument::fromJson(m.mid(m.indexOf('\n')+1)).object().value("channel").toString()==side;if(there==beside)++n;}return n;};
  expect(waitFor([&]{return receipts(false)==3;},15000),"A message of the channel gets no reader's receipt");
  QThread::msleep(200);QCoreApplication::processEvents();expect(receipts(true)==0,"A reader signs a receipt for reactions: each one would take two places of a relay");
  // The reader reacts, as the screen does: one signed message beside the channel.
  const auto send=[&](const QString& text,const QString& request){auto sent=std::make_shared<bool>(false);service.services().sendChat({reader.identity,"global",request,text,{},true},[sent](SendResult r){if(r.outcome==SendOutcome::Posted||r.outcome==SendOutcome::Accepted)*sent=true;});return waitFor([sent]{return *sent;},8000);};
  expect(send(marks({{target,up,true}}),"11111111-1111-4111-8111-111111111111"),"A reaction cannot be sent");
  expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return !now.isEmpty()&&now[0].count==QString("3")&&now[0].selected;},8000),"The reader's reaction is not counted or not told apart");
  list=under(chat(service,reader.identity),target);expect(!list.isEmpty()&&list[0].label.contains("You")&&chat(service,reader.identity).entries.size()==3,"The reader is not named among those who reacted, or the reaction became a message");
  {bool there=false;for(const auto& r:relay.rows){const auto m=r.toObject().value("canonical_message").toString().toUtf8();const auto o=QJsonDocument::fromJson(m.mid(m.indexOf('\n')+1)).object();there|=o.value("sender_script").toString()==ann&&o.value("channel").toString()==side&&o.value("parents").toArray().isEmpty();}
   expect(there,"The reader's reaction is not written beside the channel");}
  // Beside a channel, only reactions and previews: words are refused there before anything is signed.
  {const int before=relay.submitted;bool refused=false;service.services().sendChat({reader.identity,"global","33333333-3333-4333-8333-333333333333","Hidden words",{},true},[&](SendResult r){refused=r.outcome==SendOutcome::Rejected;});
   expect(waitFor([&]{return refused;},4000)&&relay.submitted==before,"Words can be sent beside a channel, where nobody reads them");}
  // Taking it back: the latest word of a member on an emoji is the one that counts.
  QThread::msleep(5);expect(send(marks({{target,up,false}}),"22222222-2222-4222-8222-222222222222"),"A reaction cannot be taken back");
  expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return !now.isEmpty()&&now[0].count==QString("2")&&!now[0].selected;},8000),"A reaction taken back still counts");
  relay.add(eventBy(relay,cat,side,marks({{target,fire,false}}),QDateTime::currentMSecsSinceEpoch()));
  expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return now.size()==2&&now[0].id==up&&now[1].id==":gap:";},15000),"An emoji nobody keeps stays under the message");
  // A moderator takes down someone else's reaction: no Horizon counts it any more. The member may react again later.
  {const qint64 at=QDateTime::currentMSecsSinceEpoch();
   expect(!govern(service,reader.identity,{gov::ops::removeReaction(target,ann,up,at)}).accepted,"One's own reaction is removed by a decision instead of a click");
   expect(govern(service,reader.identity,{gov::ops::removeReaction(target,bob,up,at)}).accepted,"An owner cannot remove a member's reaction");
   expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return now.size()==2&&now[0].id==up&&now[0].count==QString("1")&&now[0].who==QStringList{cat}&&now[1].id==":gap:";},15000),"A reaction a moderator removed still counts, or the reactions changed places");
   QThread::msleep(20);relay.add(eventBy(relay,bob,side,marks({{target,up,true}}),QDateTime::currentMSecsSinceEpoch()));
   expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return !now.isEmpty()&&now[0].id==up&&now[0].count==QString("2");},15000),"A member whose reaction was removed cannot react again");}
  // A member banned with their messages deleted: their reactions go with them.
  {const qint64 at=QDateTime::currentMSecsSinceEpoch();expect(govern(service,reader.identity,{gov::ops::ban(cat,{},at),gov::ops::wipe(cat,at)}).accepted,"An owner cannot ban");}
  expect(waitFor([&]{const auto now=under(chat(service,reader.identity),target);return now.size()==1&&now[0].id==up&&now[0].count==QString("1");},8000),"The reactions of a member whose messages were deleted still count");
  // The right to react, set for a channel: from then on only the roles named there react; what was there stays.
  {auto room=chat(service,reader.identity).governance->rooms.value("global");const qint64 at=QDateTime::currentMSecsSinceEpoch();
   room.rules.insert("everyone",gov::Rule{{},{gov::perm::React}});room.reactSince=at;
   expect(govern(service,reader.identity,{gov::ops::room(room)}).accepted,"An owner cannot keep the reactions of a channel to some roles");
   const QString star=QString::fromUtf8("\u2B50");
   QThread::msleep(20);relay.add(eventBy(relay,bob,side,marks({{target,star,true}}),QDateTime::currentMSecsSinceEpoch()));
   const auto after=eventBy(relay,bob,"global","Still writing",QDateTime::currentMSecsSinceEpoch());relay.add(after);
   expect(waitFor([&]{return shown(chat(service,reader.identity),idOf(after));},8000),"A channel closed to reactions is closed to messages too");
   QThread::msleep(300);QCoreApplication::processEvents();auto now=chat(service,reader.identity);auto left=under(now,target);
   expect(left.size()==1&&left[0].id==up&&left[0].count==QString("1")&&left[0].who==QStringList{bob},"A reaction made where its author may not react counts, or the ones made before the rule left");
   expect(now.chatReact&&now.chatReact->allowed&&now.chatSend&&now.chatSend->allowed,"An owner no longer reacts where reactions are kept to some roles");
   // The owner still reacts there, and it counts.
   relay.add(eventBy(relay,ann,side,marks({{target,star,true}}),QDateTime::currentMSecsSinceEpoch()));
   expect(waitFor([&]{const auto got=under(chat(service,reader.identity),target);return got.size()==2&&got[1].id==star&&got[1].selected;},8000),"An owner's reaction does not count where reactions are kept to some roles");}
  // More kinds than a message may hold: the first ones stay.
  {const qint64 at=QDateTime::currentMSecsSinceEpoch();QVector<ReactionMark> kinds;int n=0;
   for(uint code=0x1F600;n<ChatReactionKinds+5;++code,++n)kinds.append({target,QString::fromUcs4(reinterpret_cast<const char32_t*>(&code),1),true});
   relay.add(eventBy(relay,ann,side,chatReactionsText(kinds),at));
   expect(waitFor([&]{const auto got=under(chat(service,reader.identity),target);return got.size()==ChatReactionKinds&&got[0].id==up;},8000),"A message holds more kinds of reactions than it may, or the first ones left");}
  // Two clocks that disagree by half a minute: a reaction dated a little before its message still counts.
  {relay.add(eventBy(relay,ann,side,marks({{target,":gap:",true}}),t-30000));   // a kind the reader never used: the oldest date puts it first
   expect(waitFor([&]{const auto got=under(chat(service,reader.identity),target);return !got.isEmpty()&&got[0].id==":gap:"&&got[0].selected;},8000),"A reaction dated half a minute before its message, as a clock that runs behind dates it, is not counted");}
  service.stop();
 }
 // Reactions in number: 3000 reactions by 75 members are 75 signed messages beside the channel, no receipt, and no
 // message of the channel leaves this Horizon. (One signed message and one receipt each, as first written, were
 // 6000 places on a relay that keeps 2000 for all channels together.)
 {Node relay;QTemporaryDir place;expect(place.isValid(),"No folder for the many reactions");
  const QString ann="0014"+QString(40,'a'),bob="0014"+QString(40,'b');
  CoreSocialContext reader{{relay.genesis,ann},"fixture-A",QString(32,'a'),"global","Isolated test"};reader.owners={ann};reader.ownerMiners.clear();reader.decisionsFile=place.filePath("chat/decisions.json");
  const qint64 t=QDateTime::currentMSecsSinceEpoch()-900000;const QString up=QString::fromUtf8("\U0001F44D"),side=chatSideChannel("global");
  QStringList ids;for(int n=0;n<400;++n){const auto m=eventBy(relay,bob,"global",QString("Message %1").arg(n),t+n);relay.add(m);ids<<idOf(m);}
  for(int member=0;member<75;++member){const QString who="0014"+QString("%1").arg(member+1,40,16,QChar('0'));QVector<ReactionMark> run;
   for(int k=0;k<ChatReactionMarks;++k)run.append({ids[(member*ChatReactionMarks+k)%ids.size()],up,true});
   relay.add(eventBy(relay,who,side,chatReactionsText(run),t+1000+member));}
  CoreSocialService service(reader,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
  const auto all=[&]{int messages=0,reactions=0;QString cursor;
   for(int page=0;page<8;++page){const auto got=chat(service,reader.identity,"global",cursor,100);messages+=int(got.entries.size());
    for(const auto& e:got.entries)if(e.reactions)for(const auto& r:*e.reactions)reactions+=r.count.value_or("0").toInt();
    if(got.nextCursor.isEmpty())break;cursor=got.nextCursor;}
   return QPair<int,int>{messages,reactions};};
  expect(waitFor([&]{return all()==QPair<int,int>{400,3000};},40000),"After 3000 reactions a message is missing, or reactions are");
  int besideRows=0,besideReceipts=0;for(const auto& r:relay.rows){const auto m=r.toObject().value("canonical_message").toString().toUtf8();
   if(QJsonDocument::fromJson(m.mid(m.indexOf('\n')+1)).object().value("channel").toString()!=side)continue;if(m.startsWith("PGN/SOCIAL/RECEIPT/1\n"))++besideReceipts;else ++besideRows;}
  expect(besideRows==75&&besideReceipts==0,"3000 reactions take more than 75 places of a relay");
  // How long the interface waits for one read of that channel (the read is answered on its thread): the shortest of twenty.
  {qint64 best=-1;for(int n=0;n<20;++n){QElapsedTimer one;one.start();const auto got=chat(service,reader.identity,"global",{},100);const qint64 took=one.nsecsElapsed()/1000;if(got.entries.size()==100&&(best<0||took<best))best=took;}
   std::printf("MEASURE one read of a channel of 400 messages under 3000 reactions: %lld microseconds\n",static_cast<long long>(best));std::fflush(stdout);
   expect(best>=0&&best<100000,"Reading a channel under 3000 reactions holds the interface more than a tenth of a second");}
  service.stop();
 }
 // Link previews: the title, the description and a small picture a member's own Horizon read for a link of theirs.
 // The card holds only for the message's author, for a link the message shows, and never counts as a message.
 {Node relay;QTemporaryDir place;expect(place.isValid(),"No folder for the previews");
  const QString ann="0014"+QString(40,'a'),bob="0014"+QString(40,'b'),cat="0014"+QString(40,'c');
  CoreSocialContext reader{{relay.genesis,ann},"fixture-A",QString(32,'a'),"global","Isolated test"};reader.owners={ann};reader.ownerMiners.clear();reader.decisionsFile=place.filePath("chat/decisions.json");
  const qint64 t=QDateTime::currentMSecsSinceEpoch()-1500000;const QString link="https://www.youtube.com/watch?v=abc123",side=chatSideChannel("global");
  LinkPreview told;told.url=link;told.title="A record prime gap, explained";told.description="How the gap of merit 41 was found and checked.";told.site="YouTube";told.jpeg=QByteArray("\xff\xd8\xff\xe0",4)+QByteArray(900,'x');
  const QString carried=preview::encode(told);const auto back=preview::decode(carried);
  expect(!carried.isEmpty()&&carried.size()<=4000&&back&&back->url==link&&back->title==told.title&&back->description==told.description&&back->site==told.site&&back->jpeg==told.jpeg,"A preview does not come back as it was written");
  {auto odd=told;odd.url="http://www.youtube.com/watch?v=abc123";expect(preview::encode(odd).isEmpty(),"A preview was written for a link that is not https");
   odd=told;odd.url="https://user:secret@example.org/";expect(preview::encode(odd).isEmpty(),"A preview was written for a link that holds a password");
   odd=told;odd.url="https://localhost/";expect(preview::encode(odd).isEmpty(),"A preview was written for a link to this computer");
   odd=told;odd.title=QString(QChar(0x202e))+"evil"+QChar('\n')+"line";const auto clean=preview::decode(preview::encode(odd));expect(clean&&clean->title=="evil line","A title keeps characters that reorder or break the line");
   odd=told;odd.title=QString(500,'t');odd.description=QString(2000,'d');odd.jpeg=QByteArray("\xff\xd8\xff\xe0",4)+QByteArray(2396,'y');const auto big=preview::encode(odd);const auto fitted=preview::decode(big);
   expect(!big.isEmpty()&&big.size()<=4000&&fitted&&fitted->title.size()<=preview::MaxTitle&&fitted->jpeg.size()==2400,"A long preview does not fit in one message");
   odd=told;odd.jpeg=QByteArray(500,'z');const auto plainOne=preview::decode(preview::encode(odd));expect(plainOne&&plainOne->jpeg.isEmpty(),"Bytes that are no JPEG picture travel in a preview");
   expect(!preview::decode(chatPreviewMark()+QString::fromLatin1(QByteArray("{\"u\":1,\"t\":\"x\"}").toBase64()))&&!preview::decode(chatPreviewMark()+QString::fromLatin1(QByteArray("[1,2]").toBase64()))&&!preview::decode(chatPreviewMark()+"not base64 !")&&!preview::decode("hello"),"Damaged previews are read");
   expect(preview::holds("see "+link+" now",link)&&preview::holds("[url="+link+"]video[/url]",link)&&!preview::holds("see "+link+"extra",link)&&!preview::holds("nothing",link)&&preview::firstLink("a http://x.org b "+link+" c")==link&&preview::firstLink("no link").isEmpty(),"A link is not found in its message as a whole");
   expect(preview::holds("Watch "+link+".",link)&&preview::holds("("+link+"), right?",link)&&preview::firstLink("So ("+link+"), right?")==link&&!preview::holds("Watch "+link+".",link+"."),"A link is not cut as the conversation shows it");}
  const auto first=eventBy(relay,bob,"global","Look at this: "+link,t),second=eventBy(relay,cat,"global","No link in this one",t+1000),third=eventBy(relay,cat,"global","Mine: "+link,t+1500);relay.add(first);relay.add(second);relay.add(third);
  relay.add(eventBy(relay,bob,side,carried,t+2000,{idOf(first)}));     // by the author, for the link shown, beside the channel: holds
  relay.add(eventBy(relay,bob,side,carried,t+2500,{idOf(third)}));     // under someone else's message: nothing
  relay.add(eventBy(relay,cat,side,carried,t+3000,{idOf(second)}));    // the message shows no such link: nothing
  auto other=told;other.title="Something else entirely";relay.add(eventBy(relay,cat,side,preview::encode(other),t+3500,{idOf(first)}));   // someone else's words under bob's message: nothing
  relay.add(eventBy(relay,cat,side,carried,t+1500+11*60*1000,{idOf(third)}));   // by the author, but long after the message: a card is not changed days later
  const auto noise=eventBy(relay,cat,"global",chatPreviewMark()+"bm90IGEgcHJldmlldw==",t+4000,{idOf(first)});relay.add(noise);   // the mark without a preview: an ordinary message, seen by all
  CoreSocialService service(reader,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
  expect(waitFor([&]{return chat(service,reader.identity).entries.size()==4;},8000),"Previews are listed as messages, or a message that only bears their mark is hidden");
  {bool seen=false;for(const auto& e:chat(service,reader.identity).entries)seen|=e.id==idOf(noise);expect(seen,"A message that bears the mark of a preview without being one is hidden from everyone");}
  const auto under=[](const Snapshot& snap,const QString& id){for(const auto& e:snap.entries)if(e.id==id)return e.preview;return std::optional<LinkPreview>{};};
  auto s=chat(service,reader.identity);const auto shownCard=under(s,idOf(first));
  expect(shownCard&&shownCard->title==told.title&&shownCard->jpeg==told.jpeg&&!shownCard->id.isEmpty(),"The preview sent by a message's author is not under it, or someone else's words replaced it");
  expect(!under(s,idOf(second))&&!under(s,idOf(third)),"A preview holds for a link its message does not show, or under someone else's message");
  {ReadRequest request{Section::Chat,reader.identity};request.channel="mining";request.readMarks.insert("global",t-1);Snapshot seen;bool answered=false;
   service.services().read(request,[&](Snapshot got,QString){seen=std::move(got);answered=true;});waitFor([&]{return answered;},4000);
   int waiting=-1;if(seen.channels)for(const auto& room:*seen.channels)if(room.id=="global")waiting=room.unread;
   expect(waiting==4,"Previews count as unread messages");}
  // The author corrects the message and takes the link away: the card goes with it.
  relay.add(eventBy(relay,bob,"global",chatEditMark()+"Never mind",QDateTime::currentMSecsSinceEpoch(),{idOf(first)}));
  expect(waitFor([&]{const auto now=chat(service,reader.identity);for(const auto& e:now.entries)if(e.id==idOf(first))return e.edited&&!e.preview;return false;},8000),"A card stays under a message that no longer shows its link");
  service.stop();
 }
 Q_UNUSED(late);
 // ---- The search goes through the whole history kept on this computer, not only through the messages on screen:
 // latest first, whatever the case, in one channel, fifty at most, and never what the rules hide. ----
 {
  QTemporaryDir place;expect(place.isValid(),"No temporary folder for the search");
  const QString file=place.filePath("chat/chat-history.jsonl");
  const auto kept=[&file]{QFile f(file);return f.open(QIODevice::ReadOnly)?int(f.readAll().count('\n')):0;};
  CoreSocialContext keeper{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};keeper.owners={owner};keeper.ownerMiners.clear();keeper.decisionsFile=place.filePath("chat/decisions.json");
  Node relay;CoreSocialService service(keeper,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
  expect(waitFor([&]{return chat(service,keeper.identity).authenticated;}),"The chat did not open for the search");
  expect(bool(service.services().searchChat),"The service offers no search of the history kept on this computer");
  // The service says so while it reads its file, or writes it again: the search is then asked again, as the page does.
  const auto search=[&](const QString& channel,const QString& text,int limit=50){
   ChatSearchResult out;
   for(int tries=0;tries<200;++tries){
    auto got=std::make_shared<ChatSearchResult>();auto answered=std::make_shared<int>(0);
    service.services().searchChat({channel,text,limit},[got,answered](ChatSearchResult result){*got=std::move(result);++*answered;});
    expect(waitFor([answered]{return *answered>0;},8000)&&*answered==1,"A search is not answered, or is answered twice");
    out=*got;if(out.error.isEmpty())break;waitFor([]{return false;},50);}
   return out;};
  const auto base=now()-600000;QStringList fillers;
  const auto needle=eventBy(relay,og,"mining","The Twin Prime gap of block 7",base),plain=eventBy(relay,og,"mining","nothing to see",base+1),elsewhere=eventBy(relay,og,"global","twin prime, in another channel",base+2);
  const auto slip=eventBy(relay,og,"mining","a tpyo here",base+3);
  relay.add(needle);relay.add(plain);relay.add(elsewhere);relay.add(slip);
  relay.add(eventBy(relay,og,"mining",chatEditMark()+"a corrected twin prime",base+4,{idOf(slip)}));
  for(int i=0;i<60;++i){const auto m=eventBy(relay,stranger,"mining",QString("filler twin prime %1").arg(i),base+100+i);fillers<<idOf(m);relay.add(m);}
  expect(waitFor([&]{return kept()==65;},30000),"The messages to search were not written on this computer");
  auto found=search("mining","twin prime");
  expect(found.error.isEmpty()&&found.hits.size()==50&&found.more,"A search does not stop at fifty messages, or does not say that older ones may match");
  expect(found.hits.first().id==fillers[59]&&found.hits.first().authorId==stranger&&!found.hits.first().author.isEmpty()&&found.hits.first().excerpt=="filler twin prime 59"
      &&found.hits.first().createdUtc.toMSecsSinceEpoch()==base+159&&found.hits.last().id==fillers[10],"The messages found are not the latest ones first, with their author, their date and their text");
  found=search("mining","TWIN PRIME GAP");
  expect(found.hits.size()==1&&found.hits[0].id==idOf(needle)&&found.hits[0].authorId==og&&found.hits[0].excerpt=="The Twin Prime gap of block 7"&&!found.more,"An old message is not found whatever the case of the words, or is found with others");
  found=search("mining","filler",3);
  expect(found.hits.size()==3&&found.more&&found.hits[0].id==fillers[59]&&found.hits[2].id==fillers[57],"A search does not stop at the number of messages asked");
  found=search("mining","filler twin prime 5");
  expect(found.hits.size()==11&&!found.more,"A search that reached the first message of the channel says that more may match");
  found=search("global","twin prime");
  expect(found.hits.size()==1&&found.hits[0].id==idOf(elsewhere),"A search leaves its channel, or misses the message of another one");
  // A corrected message is found by what it says now, under the message itself; a correction is never a result.
  found=search("mining","corrected twin");
  expect(found.hits.size()==1&&found.hits[0].id==idOf(slip)&&found.hits[0].excerpt=="a corrected twin prime","A corrected message is not found by its latest text");
  expect(search("mining","tpyo").hits.isEmpty(),"A corrected message is still found by words it no longer shows");
  // A later "correction" signed by someone else takes nothing from the author's own.
  relay.add(eventBy(relay,stranger,"mining",chatEditMark()+"words of somebody else",base+5,{idOf(slip)}));
  expect(waitFor([&]{return kept()==66;},30000),"The correction signed by someone else was not written on this computer");
  found=search("mining","corrected twin");
  expect(found.hits.size()==1&&found.hits[0].id==idOf(slip)&&search("mining","words of somebody else").hits.isEmpty(),"A correction signed by someone else hides the author's own from the search, or is found as the message");
  expect(search("mining","   ").hits.isEmpty()&&search("mining","no such words anywhere").hits.isEmpty(),"A search with nothing to find found something");
  // What an owner removed is never found again; the others still are.
  expect(govern(service,keeper.identity,{gov::ops::removeMessage(idOf(needle))}).accepted,"An owner cannot remove a message kept on this computer");
  expect(waitFor([&]{return search("mining","twin prime gap").hits.isEmpty();},20000),"A removed message is still found by the search");
  found=search("mining","nothing to see");expect(found.hits.size()==1&&found.hits[0].id==idOf(plain),"Removing one message hid another one from the search");
  service.stop();
 }
 // ---- A removed message takes its correction with it, on the screen and in the file kept on this computer, and
 // the correction never comes back alone: it holds the whole corrected text of the message. ----
 {
  QTemporaryDir place;expect(place.isValid(),"No temporary folder for the removed correction");
  const QString file=place.filePath("chat/chat-history.jsonl");
  const auto holds=[&file](const QString& words){QFile f(file);return f.open(QIODevice::ReadOnly)&&f.readAll().contains(words.toUtf8().toBase64());};
  CoreSocialContext keeper{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};keeper.owners={owner};keeper.ownerMiners.clear();keeper.decisionsFile=place.filePath("chat/decisions.json");
  const auto base=QDateTime::currentMSecsSinceEpoch()-600000;const QString corrected=chatEditMark()+"my corrected secret words";
  Node relay;
  const auto first=eventBy(relay,og,"mining","my first words",base),fix=eventBy(relay,og,"mining",corrected,base+1,{idOf(first)}),other=eventBy(relay,og,"mining","still here",base+2);
  {CoreSocialService service(keeper,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
   expect(waitFor([&]{return chat(service,keeper.identity).authenticated;}),"The chat did not open for the removed correction");
   relay.add(first);relay.add(fix);relay.add(other);
   expect(waitFor([&]{return holds("my first words")&&holds(corrected)&&holds("still here");},30000),"A message and its correction were not written on this computer");
   expect(govern(service,keeper.identity,{gov::ops::removeMessage(idOf(first))}).accepted,"An owner cannot remove a corrected message");
   expect(waitFor([&]{return !holds("my first words")&&!holds(corrected)&&holds("still here");},20000),"The correction of a removed message stays in the file kept on this computer, with the whole text of the message");
   service.stop();}
  // Another day: the relay has forgotten the message itself and still hands out its correction.
  Node later;later.add(fix);later.add(other);
  CoreSocialService again(keeper,later.crypto(),later.rpc(),place.filePath("outbox-2.json"));again.start();
  expect(waitFor([&]{return shown(chat(again,keeper.identity,"mining"),idOf(other));},20000),"The chat did not read the relay again");
  const auto alone=[&]{const auto page=chat(again,keeper.identity,"mining");for(const auto& e:page.entries)if(e.id==idOf(fix)||e.body.contains("corrected secret"))return true;return false;};
  expect(waitFor([&]{return !alone();},20000),"The correction of a removed message shows alone once this computer no longer holds the message");
  waitFor([]{return false;},1500);
  expect(!alone(),"The correction of a removed message came back on the screen a moment later");
  expect(waitFor([&]{return !holds(corrected);},20000),"The correction of a removed message is written again on this computer when a relay hands it out");
  again.stop();
 }
 // ---- The file kept on this computer never passes its limit: the limit holds at every message added, in weight
 // too, and it is the oldest messages that leave. ----
 {
  QTemporaryDir place;expect(place.isValid(),"No temporary folder for the weight of the history");
  const QString file=place.filePath("chat/chat-history.jsonl");
  const auto holds=[&file](const QString& words){QFile f(file);return f.open(QIODevice::ReadOnly)&&f.readAll().contains(words.toUtf8().toBase64());};
  CoreSocialContext keeper{{node.genesis,owner},"fixture-A",QString(32,'a'),"global","Isolated test"};keeper.owners={owner};keeper.ownerMiners.clear();keeper.decisionsFile=place.filePath("chat/decisions.json");
  keeper.historyBytes=24000;
  Node relay;CoreSocialService service(keeper,relay.crypto(),relay.rpc(),place.filePath("outbox.json"));service.start();
  expect(waitFor([&]{return chat(service,keeper.identity).authenticated;}),"The chat did not open for the weight of the history");
  const auto base=QDateTime::currentMSecsSinceEpoch()-600000;const auto words=[](int n){return QString("weighty message %1 ").arg(n)+QString(300,'x');};
  for(int n=0;n<30;++n)relay.add(eventBy(relay,og,"mining",words(n),base+n));
  expect(waitFor([&]{return holds(words(29));},30000),"The first heavy messages were not written on this computer");
  for(int n=30;n<90;++n)relay.add(eventBy(relay,og,"mining",words(n),base+n));
  // The file is watched by its size alone: a program that opens it again and again keeps Windows from replacing it
  // (the service then tries again a moment later, which this trial must not prevent).
  const auto shown=[&](int n){const auto page=chat(service,keeper.identity,"mining");for(const auto& e:page.entries)if(e.body.startsWith(QString("weighty message %1 ").arg(n)))return true;return false;};
  expect(waitFor([&]{return shown(89);},40000),"The last heavy messages were not read");
  expect(waitFor([&]{QFileInfo info(file);info.refresh();return info.size()>0&&info.size()<=24000;},40000),"The file kept on this computer passes its limit of weight while messages arrive");
  waitFor([]{return false;},800);
  expect(QFileInfo(file).size()<=24000&&holds(words(89))&&holds(words(80))&&!holds(words(0))&&!holds(words(20)),"Past its limit of weight, the file does not let its oldest messages go, or loses the latest");
  const auto page=chat(service,keeper.identity,"mining");bool latest=false;for(const auto& e:page.entries)latest|=e.body.startsWith("weighty message 89 ");
  expect(latest,"The latest message is no longer shown once the file has let its oldest messages go");
  service.stop();
 }
 std::printf("social governance service: %d checks passed\n",checks);return 0;
}
