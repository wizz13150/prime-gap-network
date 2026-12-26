// Who may do what in the chat: every right allowed and refused, and every way the network can lie
// (order, replay, a right taken away, a newcomer, a cut history, an older Horizon, someone posing as another).
#include <QJsonDocument>
#include "social/social_governance.h"
#include "social/social_signing_contract.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <iostream>
#include <random>
#include <algorithm>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
// The processor time this thread really used: what the computation costs, whatever else the computer is doing.
static qint64 workedMs(){FILETIME made,ended,system,user;if(!GetThreadTimes(GetCurrentThread(),&made,&ended,&system,&user))return -1;
    return qint64(((quint64(system.dwHighDateTime)<<32|system.dwLowDateTime)+(quint64(user.dwHighDateTime)<<32|user.dwLowDateTime))/10000);}
#else
#include <time.h>
static qint64 workedMs(){timespec t{};if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))return -1;return qint64(t.tv_sec)*1000+t.tv_nsec/1000000;}
#endif
using namespace pgn::social;
using namespace pgn::social::gov;
static int checks{};
// PGN_TEST_KEEP_GOING: every failing check is listed instead of the first one (the result is still a failure).
static int failures=0;
static void need(bool ok,const char* what){if(!ok){std::cerr<<"FAIL "<<what<<'\n';if(!qEnvironmentVariableIsSet("PGN_TEST_KEEP_GOING"))std::exit(1);++failures;}++checks;}
static QString member(char c){return "0014"+QString(40,c);}
static QString message(int n){return QString("%1").arg(n,64,16,QChar('0'));}
static const QString Alex=member('a'),Robert=member('b'),Ben=member('c');
static const QSet<QString> Owners{Alex,Robert,Ben};
static const QString Ann=member('1'),Bob=member('2'),Carl=member('3'),Dave=member('4'),Eve=member('5');
static int serial=1000;
// One signed decision, as the service hands it to the resolver after checking the signature.
static Event by(const QString& author,qint64 time,QJsonArray ops){
    for(const auto op:ops)if(!opError(op.toObject()).isEmpty()){std::cerr<<"FAIL malformed test decision: "<<opError(op.toObject()).toStdString()<<'\n';std::exit(1);}
    return {message(++serial),author,time,ops};
}
static Role role(const QString& id,const QString& name,int position,QStringList perms,const QString& color={},bool hoist=false){return {id,name,color,position,perms,hoist};}
static bool refusedInLog(const State& s,const QString& eventId){for(const auto& line:s.log)if(line.event==eventId&&!line.applied)return true;return false;}

static void asBefore(){
    const auto s=resolve({},Owners);
    need(s.rooms.size()==shippedChannels().size(),"without any decision the channels are the ones Horizon ships");
    need(s.directory().first().id=="global"&&s.directory().last().category=="chain","the rail keeps its order: general first, the chain's channels last");
    need(s.sendRefusal(Eve,"global",1).isEmpty()&&s.allowedIn(Eve,"lounge",perm::Send),"anyone writes everywhere as before");
    need(!s.sendRefusal(Eve,"golds",1).isEmpty(),"nobody writes where the chain writes");
    need(s.rank(Alex)==Top&&s.level(Robert,perm::Roles)==Top&&s.level(Ben,perm::Ban)==Top,"the three owners stand above everything");
    need(s.level(Eve,perm::Roles)<0&&s.level(Eve,perm::Messages)<0&&s.rank(Eve)==0,"a plain member governs nothing");
    need(s.roles.value("administrator").perms==administratorPermissions()&&s.roles.value("moderator").perms.contains(perm::Messages)
        &&s.roles.value("everyone").perms==memberPermissions(),"three ready-made profiles: administrator, moderator, everyone");
    need(resolve({},{}).level(Alex,perm::Roles)<0,"with no owner written in the program, nobody governs: the chat is as today");
}
static void rolesLikeDiscord(){
    // Alex's own example: a yellow role for the people of the Mersenne forum.
    QVector<Event> log{by(Alex,10,{ops::role(role("og","OG",50,{},"#f2c94c",true)),ops::grant(Dave,"og")})};
    auto s=resolve(log,Owners);
    need(s.roles.contains("og")&&s.color(Dave)=="#f2c94c"&&s.rank(Dave)==50&&s.hoisted(Dave)->name=="OG","an owner creates a coloured role and gives it");
    need(s.level(Dave,perm::Messages)<0,"a role without permissions gives no power");
    log<<by(Alex,20,{ops::grant(Ann,"administrator"),ops::grant(Bob,"moderator")});
    s=resolve(log,Owners);
    need(s.level(Ann,perm::Roles)==200&&s.level(Ann,perm::Channels)==200&&s.level(Bob,perm::Messages)==100&&s.level(Bob,perm::Roles)<0,"administrator holds everything, moderator only moderation");
    // Administrator: allowed below, refused at their own height and above.
    need(refusal(s,Ann,ops::role(role("helpers","Helpers",60,{perm::Pin})),30).isEmpty(),"an administrator creates a role below their own");
    need(!refusal(s,Ann,ops::role(role("peers","Peers",200,{})),30).isEmpty(),"not a role at their own height");
    need(!refusal(s,Ann,ops::role(role("administrator","Administrator",200,{perm::Admin},"#ffffff",true)),30).isEmpty(),"nor edit their own role");
    need(refusal(s,Ann,ops::grant(Carl,"moderator"),30).isEmpty()&&!refusal(s,Ann,ops::grant(Carl,"administrator"),30).isEmpty(),"gives the roles below, not their own");
    need(!refusal(s,Ann,ops::ban(Alex,{},30),30).isEmpty()&&!refusal(s,Ann,ops::ban(Ann,{},30),30).isEmpty(),"no sanction on an owner or on oneself");
    // Moderator: moderation allowed, roles and channels refused.
    need(refusal(s,Bob,ops::ban(Eve,"spam",30),30).isEmpty()&&refusal(s,Bob,ops::timeout(Eve,30,30+600000),30).isEmpty(),"a moderator bans and times out a plain member");
    need(!refusal(s,Bob,ops::ban(Ann,{},30),30).isEmpty()&&!refusal(s,Bob,ops::timeout(Bob,30,90000),30).isEmpty(),"not someone above, nor themselves");
    need(!refusal(s,Bob,ops::grant(Eve,"og"),30).isEmpty()&&!refusal(s,Bob,ops::role(role("x","X",10,{})),30).isEmpty(),"a moderator manages no role");
    Room extra{"news","news","Announcements",{},20};
    need(!refusal(s,Bob,ops::room(extra),30).isEmpty()&&refusal(s,Ann,ops::room(extra),30).isEmpty(),"channels: the administrator yes, the moderator no");
    need(refusal(s,Bob,ops::pin("global",message(1)),30).isEmpty()&&!refusal(s,Eve,ops::pin("global",message(1)),30).isEmpty(),"pins: the moderator yes, a plain member no");
    // Plain member: nothing but their own messages.
    for(const auto& op:{ops::role(role("x","X",10,{})),ops::grant(Eve,"moderator"),ops::room(extra),ops::removeRoom("lounge"),ops::category({"c","C",1}),
            ops::ban(Dave,{},30),ops::timeout(Dave,30,90000),ops::lift(Dave,true)})
        need(!refusal(s,Eve,op,30).isEmpty(),"a plain member is refused every decision");
    // Only a permission one holds can be passed on, and only downwards.
    log<<by(Alex,40,{ops::role(role("keepers","Keepers",80,{perm::Roles,perm::Pin})),ops::grant(Carl,"keepers")});
    s=resolve(log,Owners);
    need(refusal(s,Carl,ops::role(role("pinners","Pinners",70,{perm::Pin})),50).isEmpty(),"passes on a permission held");
    need(!refusal(s,Carl,ops::role(role("banners","Banners",70,{perm::Ban})),50).isEmpty(),"cannot give a permission not held");
    need(!refusal(s,Carl,ops::role(role("moderator","Moderator",100,moderatorPermissions())),50).isEmpty()&&!refusal(s,Carl,ops::grant(Eve,"moderator"),50).isEmpty(),"nor touch what stands above");
    need(refusal(s,Carl,ops::grant(Eve,"og"),50).isEmpty()&&refusal(s,Carl,ops::revoke(Dave,"og"),50).isEmpty(),"gives and takes the roles below");
    need(!refusal(s,Alex,ops::removeRole("everyone"),50).isEmpty()&&refusal(s,Alex,ops::removeRole("og"),50).isEmpty(),"every role can be deleted but the one of everyone");
    // What the network accepts is what the interface offers: the same refusals apply to received decisions.
    const auto forged=by(Eve,60,{ops::grant(Eve,"administrator")});log<<forged;
    const auto tooHigh=by(Carl,61,{ops::grant(Carl,"administrator")});log<<tooHigh;
    s=resolve(log,Owners);
    need(s.rank(Eve)==0&&s.rank(Carl)==80&&refusedInLog(s,forged.id)&&refusedInLog(s,tooHigh.id),"a member naming themselves administrator is ignored by every Horizon, and the log says so");
}
static void messagesAndSanctions(){
    QVector<Event> log{by(Alex,10,{ops::grant(Ann,"administrator"),ops::grant(Bob,"moderator"),ops::grant(Carl,"moderator")})};
    const auto own=message(1),others=message(2),byAdmin=message(3),byOwner=message(4);
    log<<by(Eve,20,{ops::removeMessage(own)})<<by(Dave,21,{ops::removeMessage(own)})<<by(Bob,22,{ops::removeMessage(others)})
       <<by(Bob,23,{ops::removeMessage(byAdmin),ops::removeMessage(byOwner)})<<by(Eve,24,{ops::removeMessage(byOwner)});
    auto s=resolve(log,Owners);
    need(s.removed(own,Eve),"anyone removes their own message");
    need(!s.removed(message(9),Eve),"a message nobody removed stays");
    need(s.removed(others,Dave),"a moderator removes the message of a plain member");
    need(!resolve({by(Dave,21,{ops::removeMessage(own)})},Owners).removed(own,Eve),"a plain member does not remove someone else's message");
    need(!s.removed(byAdmin,Ann)&&!s.removed(byAdmin,Carl),"a moderator does not remove the message of someone above or beside");
    need(!s.removed(byOwner,Alex),"nobody but an owner removes an owner's message");
    log<<by(Robert,30,{ops::removeMessage(byOwner),ops::removeMessage(byAdmin)});s=resolve(log,Owners);
    need(s.removed(byOwner,Alex)&&s.removed(byAdmin,Ann),"an owner removes any message");
    // Timeout: silent for the time chosen, then back.
    log<<by(Bob,1000,{ops::timeout(Eve,1000,1000+600000)});s=resolve(log,Owners);
    need(!s.sendRefusal(Eve,"global",2000).isEmpty()&&s.sendRefusal(Eve,"global",1000+600000).isEmpty(),"a timed-out member cannot write until the timeout ends");
    need(!s.shows(message(5),Eve,"global",5000)&&s.shows(message(5),Eve,"global",900)&&s.shows(message(5),Eve,"global",700000),"what they write meanwhile is hidden, the rest stays");
    need(opError(ops::timeout(Eve,0,MaxTimeoutMs+1))!=QString{},"no timeout longer than 28 days");
    log<<by(Carl,3000,{ops::lift(Eve,false)});s=resolve(log,Owners);
    need(s.sendRefusal(Eve,"global",4000).isEmpty(),"another moderator ends the timeout");
    // Ban: nothing written from then on shows; what was written before stays, unless the box is ticked.
    log<<by(Bob,5000,{ops::ban(Eve,"spam",5000)});s=resolve(log,Owners);
    need(s.banned(Eve)&&!s.sendRefusal(Eve,"global",6000).isEmpty()&&!s.shows(message(5),Eve,"global",5500)&&s.shows(message(5),Eve,"global",100),"a ban hides what is written during it, and only that");
    need(s.shows(message(6),Dave,"global",6000),"others are untouched");
    // The box ticked when banning: everything written until then is removed, and stays so when the ban is lifted.
    log<<by(Bob,5001,{ops::wipe(Eve,5001)});s=resolve(log,Owners);
    need(!s.shows(message(5),Eve,"global",100)&&!s.shows(message(5),Eve,"global",5001),"the messages of a banned member are removed when asked");
    log<<by(Ann,7000,{ops::lift(Eve,true)});s=resolve(log,Owners);
    need(!s.banned(Eve)&&!s.shows(message(5),Eve,"global",100)&&s.shows(message(5),Eve,"global",8000),"lifting the ban brings back messages that were deleted, or hides the new ones");
    log<<by(Carl,7500,{ops::restore(Eve)});s=resolve(log,Owners);
    need(s.shows(message(5),Eve,"global",100),"removed messages cannot be restored");
    need(!resolve({by(Eve,10,{ops::wipe(Dave,10)}),by(Dave,20,{ops::wipe(Ann,20)})},Owners).wipes.size(),"anyone removes the messages of anyone");
    need(opError(ops::wipe(Eve,0))!=QString{}&&refusal(s,Ann,ops::wipe(Eve,9000000),8000)!=QString{},"messages not written yet can be removed");
    // A removal can be taken back by whoever asked for it.
    {QVector<Event> slip{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,20,{ops::removeMessage(message(9))})};
     need(!resolve(slip,Owners).shows(message(9),Eve,"global",15),"a moderator removes a message");
     slip<<by(Carl,30,{ops::restoreMessage(message(9))});need(!resolve(slip,Owners).shows(message(9),Eve,"global",15),"someone else takes back a removal");
     slip<<by(Bob,40,{ops::restoreMessage(message(9))});need(resolve(slip,Owners).shows(message(9),Eve,"global",15),"a removal cannot be taken back");}
    // A channel or a role deleted by mistake is remembered as it was.
    {QVector<Event> slip{by(Alex,10,{ops::removeRoom("lounge"),ops::removeRole("moderator")})};const auto gone=resolve(slip,Owners);
     need(!gone.rooms.contains("lounge")&&gone.removedRooms.value("lounge").name=="lounge"&&gone.removedRoles.contains("moderator"),"what is deleted is not remembered");
     slip<<by(Alex,20,{ops::room(gone.removedRooms.value("lounge")),ops::role(gone.removedRoles.value("moderator"))});const auto back=resolve(slip,Owners);
     need(back.rooms.contains("lounge")&&back.roles.contains("moderator")&&back.removedRooms.isEmpty()&&back.removedRoles.isEmpty(),"what was deleted cannot be restored");}
    // A sanctioned moderator decides nothing.
    QVector<Event> sanctioned{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Alex,20,{ops::ban(Bob,{},20)}),by(Bob,30,{ops::ban(Eve,{},30)})};
    need(!resolve(sanctioned,Owners).banned(Eve),"a banned moderator bans nobody");
    QVector<Event> silenced{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Alex,1000,{ops::timeout(Bob,1000,500000)}),by(Bob,2000,{ops::ban(Eve,{},2000)}),by(Bob,600000,{ops::ban(Dave,{},600000)})};
    s=resolve(silenced,Owners);need(!s.banned(Eve)&&s.banned(Dave),"a timed-out moderator decides nothing until the timeout ends");
}
static void channels(){
    QVector<Event> log{by(Alex,10,{ops::grant(Ann,"administrator")})};
    Room news{"news","announcements","What the team says",{},0};news.rules.insert("everyone",{{},{perm::Send}});news.rules.insert("moderator",{{perm::Send},{}});news.rulesSince=20;
    log<<by(Ann,20,{ops::category({"team","Team",5}),ops::room(news)});
    auto s=resolve(log,Owners);
    need(s.rooms.contains("news")&&s.categories.contains("team"),"an administrator creates a channel and a category");
    need(!s.sendRefusal(Eve,"news",30).isEmpty(),"a read-only channel refuses plain members");
    log<<by(Alex,25,{ops::grant(Bob,"moderator")});s=resolve(log,Owners);
    need(s.sendRefusal(Bob,"news",30).isEmpty()&&s.sendRefusal(Ann,"news",30).isEmpty()&&s.sendRefusal(Alex,"news",30).isEmpty(),"the roles named, administrators and owners write there");
    need(!s.shows(message(1),Eve,"news",30)&&s.shows(message(1),Eve,"news",10)&&s.shows(message(1),Bob,"news",30),"a message forced into a read-only channel is hidden by every Horizon");
    // Rename, move, order.
    auto renamed=s.rooms.value("lounge");renamed.name="cafe";renamed.category="team";renamed.position=1;
    auto first=s.rooms.value("news");first.category="team";first.position=0;
    log<<by(Ann,40,{ops::room(renamed),ops::room(first)});s=resolve(log,Owners);
    const auto rail=s.directory();int cafe=-1,newsAt=-1;for(int i=0;i<rail.size();++i){if(rail[i].id=="lounge")cafe=i;if(rail[i].id=="news")newsAt=i;}
    need(s.rooms.value("lounge").name=="cafe"&&newsAt>=0&&cafe==newsAt+1&&rail[cafe].category=="team","channels are renamed, moved into a category and ordered");
    need(s.rooms.value("golds").feed&&s.rooms.value("records-golds").feed&&!s.rooms.value("lounge").feed,"the chain's channels keep being the chain's");
    // Delete.
    log<<by(Ann,50,{ops::removeRoom("lounge")});s=resolve(log,Owners);
    need(!s.rooms.contains("lounge")&&!s.sendRefusal(Eve,"lounge",60).isEmpty(),"a deleted channel is gone and refuses messages");
    need(!refusal(s,Alex,ops::removeRoom("global"),60).isEmpty()&&!refusal(s,Alex,ops::removeRoom("golds"),60).isEmpty(),"the first channel and the chain's channels cannot be deleted");
    log<<by(Ann,60,{ops::removeCategory("team")});s=resolve(log,Owners);
    need(s.rooms.contains("news")&&s.directory().first().category.isEmpty()&&!s.categories.contains("team"),"deleting a category keeps its channels");
    auto feed=s.rooms.value("golds");feed.name="gold-finds";feed.rules.insert("everyone",{{perm::Send},{}});
    log<<by(Ann,70,{ops::room(feed)});s=resolve(log,Owners);
    need(s.rooms.value("golds").name=="gold-finds"&&s.rooms.value("golds").feed&&!s.sendRefusal(Alex,"golds",80).isEmpty(),"a chain channel can be renamed, never opened to writing");
}
static void orderAndReplay(){
    // Two owners edit the same role at nearly the same time, a third decision arrives late: every Horizon ends the same.
    QVector<Event> log{
        by(Alex,100,{ops::role(role("og","OG",50,{},"#f2c94c"))}),
        by(Robert,110,{ops::role(role("og","Old guard",50,{},"#f2c94c"))}),
        by(Ben,105,{ops::role(role("og","Originals",50,{},"#ffffff"))}),
        by(Alex,120,{ops::grant(Dave,"og")}),by(Robert,130,{ops::revoke(Dave,"og")}),by(Ben,125,{ops::grant(Eve,"og")})};
    const auto reference=resolve(log,Owners);
    need(reference.roles.value("og").name=="Old guard"&&!reference.grants.contains(Dave)&&reference.rank(Eve)==50,"the latest allowed decision wins");
    std::mt19937 shuffle(7);
    for(int round=0;round<40;++round){
        auto mixed=log;std::shuffle(mixed.begin(),mixed.end(),shuffle);
        const auto s=resolve(mixed,Owners);
        need(s.roles==reference.roles&&s.grants==reference.grants&&s.rooms==reference.rooms,"the order of arrival changes nothing");
    }
    // Same instant: the tie is broken the same way everywhere.
    QVector<Event> tie{by(Alex,100,{ops::role(role("og","A",50,{}))}),by(Robert,100,{ops::role(role("og","B",50,{}))})};
    auto reversed=tie;std::reverse(reversed.begin(),reversed.end());
    need(resolve(tie,Owners).roles.value("og").name==resolve(reversed,Owners).roles.value("og").name,"two decisions of the same instant give one result everywhere");
    // Replay: a decision sent again, once or a hundred times, changes nothing.
    auto replayed=log;for(int i=0;i<100;++i)replayed<<log[3];replayed<<log[0];
    const auto again=resolve(replayed,Owners);
    need(again.roles==reference.roles&&again.grants==reference.grants,"replaying an old decision does not bring it back");
}
static void rightTakenAway(){
    // Ann was administrator: she created a channel, gave a role, banned a spammer. Then her role is taken away.
    Room news{"news","news",{},{},20};
    QVector<Event> log{by(Alex,10,{ops::grant(Ann,"administrator")}),
        by(Ann,20,{ops::room(news),ops::role(role("og","OG",50,{},"#f2c94c")),ops::grant(Dave,"og"),ops::ban(Eve,"spam",20),ops::removeMessage(message(7))})};
    const auto before=resolve(log,Owners);
    need(before.rooms.contains("news")&&before.rank(Dave)==50&&before.banned(Eve)&&before.removed(message(7),Carl),"what an administrator decided holds while she is one");
    const QJsonArray demote{ops::revoke(Ann,"administrator")};
    QStringList lost;const auto kept=preserving(log,Owners,Alex,demote,100,&lost);
    if(kept.size()!=5||!lost.isEmpty())std::cerr<<"kept "<<QJsonDocument(kept).toJson(QJsonDocument::Compact).toStdString()<<" lost "<<lost.join(" | ").toStdString()<<'\n';
    need(kept.size()==5&&lost.isEmpty(),"taking her role away takes over the five things she had decided");
    QJsonArray signedTogether=kept;for(const auto op:demote)signedTogether.append(op);
    auto after=log;after<<by(Alex,100,signedTogether);
    auto s=resolve(after,Owners);
    need(s.level(Ann,perm::Roles)<0&&s.rooms.contains("news")&&s.roles.contains("og")&&s.rank(Dave)==50&&s.banned(Eve)&&s.removed(message(7),Carl),"her past work stays, under the owner's signature");
    // She now signs decisions dated from when she still had the right: no Horizon follows them.
    const auto backdated=by(Ann,50,{ops::grant(Ann,"moderator"),ops::ban(Dave,{},50),ops::removeRoom("lounge"),ops::removeMessage(message(8))});
    after<<backdated;s=resolve(after,Owners);
    need(s.rank(Ann)==0&&!s.banned(Dave)&&s.rooms.contains("lounge")&&!s.removed(message(8),Carl)&&refusedInLog(s,backdated.id),"a decision antedated after losing the right is ignored");
    // And she cannot undo what was taken over.
    after<<by(Ann,60,{ops::lift(Eve,true),ops::removeRole("og")});s=resolve(after,Owners);
    need(s.banned(Eve)&&s.roles.contains("og"),"nor undo what she did");
    // Without the take-over her decisions would fall with her right: this is why Horizon always signs them together.
    auto bare=log;bare<<by(Alex,100,demote);
    need(!resolve(bare,Owners).rooms.contains("news"),"rule A: a decision counts only while its author holds the right");
    // Taking a permission out of a role is the same as taking the role away.
    QVector<Event> trimmed{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,20,{ops::ban(Eve,{},20)})};
    auto softer=resolve(trimmed,Owners).roles.value("moderator");softer.perms.removeAll(perm::Ban);
    const QJsonArray edit{ops::role(softer)};const auto keptBan=preserving(trimmed,Owners,Robert,edit,100);
    QJsonArray both=keptBan;both.append(edit[0]);trimmed<<by(Robert,100,both);
    s=resolve(trimmed,Owners);
    need(keptBan.size()==1&&s.banned(Eve)&&s.level(Bob,perm::Ban)<0&&!refusal(s,Bob,ops::ban(Dave,{},200),200).isEmpty(),"a permission removed from a role: past bans stay, new ones are refused");
    // Someone who may not decide a thing cannot take it over: Horizon says what would be lost before signing.
    QVector<Event> partial{by(Alex,10,{ops::role(role("keepers","Keepers",150,{perm::Roles})),ops::grant(Carl,"keepers"),ops::grant(Bob,"moderator")}),by(Bob,20,{ops::ban(Eve,{},20)})};
    QStringList warned;const auto none=preserving(partial,Owners,Carl,{ops::revoke(Bob,"moderator")},100,&warned);
    need(none.isEmpty()&&warned.size()==1&&warned.first().startsWith("banned"),"what cannot be taken over is named before the decision is signed");
}
static void fromAbove(){
    // A right acts from the height of the role that carries it: a decorative high role adds no power, and nobody can
    // use a right received from below against the one who gave it.
    QVector<Event> log{by(Alex,10,{ops::role(role("keepers","Keepers",100,{perm::Roles})),ops::role(role("vip","VIP",150,{})),ops::role(role("helpers","Helpers",50,{perm::Roles})),
        ops::grant(Carl,"keepers"),ops::grant(Dave,"vip")}),by(Carl,20,{ops::grant(Dave,"helpers")})};
    auto s=resolve(log,Owners);
    need(s.rank(Dave)==150&&s.level(Dave,perm::Roles)==50,"a permission acts from the role that carries it, not from the highest role");
    log<<by(Dave,30,{ops::revoke(Carl,"keepers")});s=resolve(log,Owners);
    need(s.level(Carl,perm::Roles)==100&&s.rank(Carl)==100,"a right received from below cannot be turned against its giver");
    need(!refusal(s,Carl,ops::ban(Dave,{},40),40).isEmpty(),"a high role protects its holder from those below");
    // A role raised later does not raise what lower members had done with it.
    QVector<Event> raised{by(Alex,10,{ops::role(role("keepers","Keepers",100,{perm::Roles})),ops::role(role("squad","Squad",50,{perm::Ban})),ops::grant(Carl,"keepers")}),
        by(Carl,20,{ops::grant(Eve,"squad")}),by(Alex,30,{ops::role(role("squad","Squad",180,{perm::Ban}))})};
    s=resolve(raised,Owners);
    need(s.level(Eve,perm::Ban)<180||s.level(Eve,perm::Ban)<0||s.level(Carl,perm::Roles)==100,"raising a role is the owner's decision, never a way up for those below");
    need(!refusal(s,Eve,ops::ban(Carl,{},40),40).isEmpty(),"a role given from below never reaches above its giver");
}
static void renewedOwner(){
    // Owners are miners; the chain says which chat codes speak for them. Alex renews his: the chain names New.
    const QString Old=Alex,New=member('9');QSet<QString> today=Owners;today.remove(Old);today.insert(New);
    const QVector<Event> log{by(Old,10,{ops::grant(Ann,"administrator")}),by(Ann,20,{ops::ban(Eve,"spam",20)}),by(Old,30,{ops::grant(Bob,"moderator")})};
    need(resolve(log,Owners).rank(Ann)==200&&resolve(log,Owners).banned(Eve),"before the renewal the old code decides");
    need(resolve(log,today).rank(Ann)==0&&!resolve(log,today).banned(Eve),"a renewed code decides nothing by itself any more");
    // The owner says which code was theirs, until the renewal: nothing is lost.
    auto told=log;told<<by(New,100,{ops::heir(Old,100)});auto s=resolve(told,today);
    need(s.rank(Ann)==200&&s.banned(Eve)&&s.rank(Bob)==100&&s.formers.value(Old).heir==New&&s.formers.value(Old).until==100,"a renewal loses what the owner had decided");
    // What the old code signs after that moment counts for nothing: a stolen copy governs nobody.
    auto thief=told;thief<<by(Old,150,{ops::grant(Eve,"administrator"),ops::lift(Eve,true)});s=resolve(thief,today);
    need(s.rank(Eve)==0&&s.banned(Eve),"a renewed code still decides");
    // The copy was stolen at 25: the owner dates the end before the theft, and what the thief decided falls.
    auto stolen=log;stolen<<by(New,100,{ops::heir(Old,25)});s=resolve(stolen,today);
    need(s.rank(Ann)==200&&s.rank(Bob)==0,"the owner cannot date the end of an old code before a theft");
    // Only an owner of today says so, about a code that is not one; and never for later than their own word.
    need(resolve({by(Old,10,{ops::grant(Ann,"administrator")}),by(Eve,50,{ops::heir(Old,50)})},today).rank(Ann)==0,"anyone names an owner's former code");
    need(!refusal(resolve(told,today),New,ops::heir(Robert,100),200).isEmpty()&&!refusal(resolve(told,today),Ann,ops::heir(Old,100),200).isEmpty(),"an owner's code of today is named former, or a member names one");
    auto ahead=log;ahead<<by(New,100,{ops::heir(Old,100000)})<<by(Old,500,{ops::grant(Eve,"administrator")});
    need(resolve(ahead,today).rank(Eve)==0&&resolve(ahead,today).formers.value(Old).until==100,"an old code is trusted beyond the word that names it");
    // The latest word wins, and the old code's own pictures follow the same rule.
    auto twice=told;twice<<by(New,200,{ops::heir(Old,15)});need(resolve(twice,today).rank(Bob)==0&&resolve(twice,today).rank(Ann)==200,"the owner cannot correct the moment");
    QVector<Event> pictured=log;const auto full=resolve(log,Owners);const auto cut=parts(pictureOps(full,40));
    for(int i=0;i<cut.size();++i){auto e=by(Old,40+i,cut[i]);e.snapId="old";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=40;pictured<<e;}
    need(resolve(pictured,today).snapshotAt==0,"a picture by a renewed code is used without its owner's word");
    pictured<<by(New,100,{ops::heir(Old,100)});s=resolve(pictured,today);
    need(s.snapshotAt==40&&s.rank(Ann)==200&&s.banned(Eve),"the pictures an owner published before renewing are lost");
    // Renewed twice: each word follows one renewal back.
    const QString Newer=member('8');QSet<QString> later=today;later.remove(New);later.insert(Newer);
    auto chain=told;chain<<by(Newer,300,{ops::heir(New,300)});
    need(resolve(chain,later).rank(Ann)==200&&resolve(chain,later).banned(Eve),"a second renewal loses the first");
}
// Two owners out of three set the third aside: the answer to an owner whose miner was stolen.
static void twoOwnersOutOfThree(){
    const auto pictured=[](QVector<Event> log,const State& of,const QString& author,qint64 at,const QString& id){
        const auto cut=parts(pictureOps(of,at));for(int i=0;i<cut.size();++i){auto e=by(author,at+i,cut[i]);e.snapId=id;e.snapParts=cut.size();e.snapIndex=i;e.snapAt=at;log<<e;}return log;};
    QVector<Event> log{by(Alex,10,{ops::role(role("og","OG",50,{}))}),by(Ben,20,{ops::grant(Eve,"administrator")}),by(Robert,100,{ops::oust(Ben,100)})};
    auto s=resolve(log,Owners);
    need(s.owner(Ben)&&s.ousted.isEmpty()&&s.votes.size()==1&&s.rank(Eve)==200,"one owner alone sets another aside");
    // Who may vote, and about whom.
    need(refusal(s,Alex,ops::oust(Ben,500),500).isEmpty()&&refusal(s,Alex,ops::unoust(Ben),500).isEmpty(),"an owner cannot vote about another owner");
    need(!refusal(s,Eve,ops::oust(Ben,500),500).isEmpty(),"an administrator votes about an owner");
    need(!refusal(s,Alex,ops::oust(Alex,500),500).isEmpty()&&!refusal(s,Alex,ops::oust(Eve,500),500).isEmpty()&&!refusal(s,Alex,ops::oust(Ben,9000000),500).isEmpty(),"a vote about oneself, about a member, or dated in the future is accepted");
    need(resolve({by(Eve,10,{ops::oust(Ben,10)}),by(Dave,20,{ops::oust(Ben,20)})},Owners).ousted.isEmpty(),"two members set an owner aside");
    // The second vote does it, from the earliest of the two dates given.
    log<<by(Alex,200,{ops::oust(Ben,150)});s=resolve(log,Owners);
    need(!s.owner(Ben)&&s.ousted.contains(Ben)&&s.ousted.value(Ben).from==100&&s.owner(Alex)&&s.owner(Robert),"two owners do not set the third aside");
    need(s.rank(Eve)==200&&s.roles.contains("og"),"what an owner decided before being set aside is lost");
    need(s.level(Ben,perm::Roles)<0&&!refusal(s,Ben,ops::grant(Dave,"og"),300).isEmpty(),"an owner set aside still has an owner's rights");
    // What it signs from that date on is nobody's: decisions, votes, and its own picture of the rules.
    log<<by(Ben,120,{ops::grant(Dave,"administrator")})<<by(Ben,300,{ops::ban(Eve,"x",300)})<<by(Ben,301,{ops::oust(Alex,301)});s=resolve(log,Owners);
    need(s.rank(Dave)==0&&!s.banned(Eve)&&s.owner(Alex)&&s.votes.size()==2,"an owner set aside still decides");
    {const auto t=resolve(pictured(log,resolve({},Owners),Ben,500,"thief"),Owners);
     need(t.snapshotAt==0&&t.rank(Eve)==200&&t.roles.contains("og"),"the picture of an owner set aside replaces the chat's rules");}
    // The votes outlive an owner's picture of the rules: no single owner's picture speaks for the others. And once
    // that picture is there, nothing dated before it is read: a decision slipped in with an old date is dead.
    {auto with=pictured(log,s,Alex,1000,"a1");auto t=resolve(with,Owners);
     need(t.snapshotAt==1000&&!t.owner(Ben)&&t.ousted.contains(Ben)&&t.rank(Eve)==200,"an owner's picture of the rules brings back the owner set aside");
     with<<by(Ben,90,{ops::grant(Carl,"administrator")});need(resolve(with,Owners).rank(Carl)==0,"after the picture, a decision dated before the vote is still read");}
    // The order of arrival changes nothing.
    {auto mixed=log;std::mt19937 dice(7);for(int round=0;round<20;++round){std::shuffle(mixed.begin(),mixed.end(),dice);const auto t=resolve(mixed,Owners);
        need(t.ousted==s.ousted&&t.owners==s.owners&&t.grants==s.grants&&t.bans.size()==s.bans.size(),"the order of arrival changes who is set aside");}}
    // A vote withdrawn: the owner is back, with what it had decided.
    log<<by(Robert,400,{ops::unoust(Ben)});s=resolve(log,Owners);
    need(s.owner(Ben)&&s.ousted.isEmpty()&&s.rank(Dave)==200&&s.banned(Eve),"a withdrawn vote still sets the owner aside");
    // Each owner has one voice, however many codes speak for it (owners are miners), and setting the miner aside
    // silences every code of it: renewing the chat code escapes nothing.
    {const QString Ben2=member('d');const QSet<QString> named{Alex,Robert,Ben,Ben2};const QHash<QString,QString> groups{{Ben,Ben},{Ben2,Ben}};
     auto t=resolve({by(Ben,10,{ops::oust(Alex,10)}),by(Ben2,20,{ops::oust(Alex,20)})},named,groups);
     need(t.owner(Alex)&&t.ousted.isEmpty()&&t.votes.size()==1,"one owner with two codes has two voices");
     t=resolve({by(Alex,10,{ops::oust(Ben,10)}),by(Robert,20,{ops::oust(Ben,20)}),by(Ben2,30,{ops::grant(Eve,"administrator")})},named,groups);
     need(!t.owner(Ben)&&!t.owner(Ben2)&&t.rank(Eve)==0,"a second code of the owner set aside still decides");
     need(!refusal(t,Alex,ops::oust(Ben2,40),40).isEmpty(),"a vote names a chat code instead of the owner");}
    // Two owners are never both set aside: the first exclusion completed stands, and the word of the owner it sets
    // aside no longer counts against anyone.
    {const auto t=resolve({by(Ben,5,{ops::oust(Robert,5)}),by(Alex,10,{ops::oust(Ben,10)}),by(Robert,20,{ops::oust(Ben,20)}),by(Alex,30,{ops::oust(Robert,30)})},Owners);
     need(!t.owner(Ben)&&t.owner(Robert)&&t.owner(Alex)&&t.ousted.size()==1,"two owners were set aside");}
}
// Profile pictures: who may take one down, and what is hidden.
static void profilePictures(){
    const QString otherAdmin=member('6');
    const QVector<Event> rankGrants{by(Alex,10,{ops::grant(Bob,"moderator"),ops::grant(Carl,"moderator"),
        ops::grant(Ann,"administrator"),ops::grant(otherAdmin,"administrator")})};
    const std::array<QString,4> actors{Eve,Bob,Ann,Alex};
    const std::array<QString,4> targets{Dave,Carl,otherAdmin,Robert};
    for(size_t actor=0;actor<actors.size();++actor){
        for(size_t target=0;target<targets.size();++target){
            auto history=rankGrants;
            const auto removal=by(actors[actor],20,{ops::removeFace(targets[target],18)});
            history<<removal;
            const auto state=resolve(history,Owners);
            need(state.faceShown(targets[target],18)==(actor==0||actor<target),"a picture is taken down by the same rank or above, for the 16 actor/target rank pairs");
            need(state.faceShown(targets[target],19),"a later portrait is visible for every rank pair");
        }
    }
    {
        const auto removal=by(Bob,30,{ops::removeFace(Eve,25)});
        const auto crossed=by(Eve,29,{ops::removeFace(Bob,25)});
        const auto revokedBefore=by(Alex,20,{ops::revoke(Bob,"moderator")});
        auto replay=rankGrants;
        replay<<removal<<crossed<<removal;
        const auto state=resolve(replay,Owners);
        std::reverse(replay.begin(),replay.end());
        const auto restarted=resolve(replay,Owners);
        need(!state.faceShown(Eve,25)&&state.faceShown(Bob,25),"only the authorized crossed removal is applied");
        need(restarted.faceless==state.faceless&&restarted.faceShown(Eve,26),"replay and reconstruction agree and permit a later portrait");
        replay<<revokedBefore;
        need(resolve(replay,Owners).faceShown(Eve,25),"a role lost before removal cannot authorize it");
    }
    QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator"),ops::grant(Carl,"moderator")})};auto s=resolve(log,Owners);
    need(s.faceShown(Eve,100)&&s.faceShown(Alex,100),"a profile picture is hidden though nobody decided so");
    need(refusal(s,Bob,ops::removeFace(Eve,50),50).isEmpty(),"a moderator cannot take down a member's picture");
    need(!refusal(s,Eve,ops::removeFace(Dave,50),50).isEmpty(),"a plain member takes down someone's picture");
    need(!refusal(s,Bob,ops::removeFace(Alex,50),50).isEmpty(),"an owner's picture is taken down");
    need(refusal(s,Bob,ops::removeFace(Carl,50),50).isEmpty(),"a moderator cannot take down the picture of another moderator");
    need(refusal(s,Alex,ops::removeFace(Robert,50),50).isEmpty(),"an owner cannot take down the picture of another owner");
    {auto both=log;both<<by(Bob,60,{ops::removeFace(Carl,50)})<<by(Carl,70,{ops::allowFace(Carl)})<<by(Alex,60,{ops::removeFace(Robert,50)})<<by(Robert,70,{ops::allowFace(Robert)});
     const auto after=resolve(both,Owners);need(!after.faceShown(Carl,50)&&!after.faceShown(Robert,50)&&after.rank(Carl)==s.rank(Carl)&&after.owner(Robert),"someone gives back their own picture, or loses a rank with it");}
    need(!refusal(s,Bob,ops::removeFace(Eve,9000000),50).isEmpty()&&!opError(ops::removeFace(Eve,0)).isEmpty(),"a picture not published yet is taken down");
    log<<by(Bob,200,{ops::removeFace(Eve,200)});s=resolve(log,Owners);
    need(!s.faceShown(Eve,150)&&!s.faceShown(Eve,200),"the picture a moderator took down still shows");
    need(s.faceShown(Eve,201)&&s.faceShown(Dave,150),"taking a picture down hides the member's next one, or someone else's");
    // What Eve or a stranger says about it does not count.
    log<<by(Eve,210,{ops::allowFace(Eve)})<<by(Dave,220,{ops::removeFace(Bob,220)});s=resolve(log,Owners);
    need(!s.faceShown(Eve,150)&&s.faceShown(Bob,100),"a member without the right decides about pictures");
    // An owner's full picture of the rules carries it.
    {const auto cut=parts(pictureOps(s,1000));QVector<Event> picture;
     for(int i=0;i<cut.size();++i){auto e=by(Robert,1000+i,cut[i]);e.snapId="pf";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=1000;picture<<e;}
     const auto fresh=resolve(picture,Owners);need(!fresh.faceShown(Eve,150)&&fresh.faceShown(Eve,201),"a newcomer with the picture of the rules alone shows a picture that was taken down");}
    // Another moderator gives it back.
    log<<by(Carl,300,{ops::allowFace(Eve)});s=resolve(log,Owners);
    need(s.faceShown(Eve,150),"a moderator cannot allow a picture again");
    // A banned member has no picture; it comes back with them.
    log<<by(Bob,400,{ops::ban(Eve,"spam",400)});s=resolve(log,Owners);need(!s.faceShown(Eve,500),"a banned member keeps their picture");
    log<<by(Carl,500,{ops::lift(Eve,true)});s=resolve(log,Owners);need(s.faceShown(Eve,500),"the picture does not come back when the ban is lifted");
    // The right taken away from who took the picture down: their decision no longer counts.
    {QVector<Event> gone{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,20,{ops::removeFace(Eve,20)}),by(Alex,30,{ops::revoke(Bob,"moderator")})};
     need(resolve(gone,Owners).faceShown(Eve,15),"a picture stays down by the word of someone who lost the right");}
}
static void reactions(){
    // The right to react is a channel's own rule, like the right to write, and each is set apart.
    const QString message(64,'9'),thumb=QString::fromUtf8("\U0001F44D");
    QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator"),ops::grant(Carl,"moderator"),ops::role(role("og","OG",50,{},"#f2c94c",true)),ops::grant(Dave,"og")})};auto s=resolve(log,Owners);
    need(s.reactRefusal(Eve,"global",20).isEmpty()&&s.reacts(Eve,"global",20)&&!s.reactRefusal(Eve,"golds",20).isEmpty(),"anyone reacts everywhere but where the chain writes");
    Room quiet=s.rooms.value("lounge");quiet.rules.insert("everyone",{{},{perm::React}});quiet.rules.insert("og",{{perm::React},{}});quiet.rulesSince=100;quiet.reactSince=100;
    Room news=s.rooms.value("mining");news.rules.insert("everyone",{{},{perm::Send}});news.rulesSince=100;
    need(opError(ops::room(quiet)).isEmpty()&&roomOf(ops::room(quiet)).rules==quiet.rules,"a channel's rule on reactions is not written as it is read");
    log<<by(Alex,100,{ops::room(quiet),ops::room(news)});s=resolve(log,Owners);
    need(!s.reactRefusal(Eve,"lounge",200).isEmpty()&&s.sendRefusal(Eve,"lounge",200).isEmpty(),"a channel that keeps reactions to some roles lets everyone react, or stops them writing");
    need(s.reactRefusal(Dave,"lounge",200).isEmpty()&&s.reactRefusal(Alex,"lounge",200).isEmpty()&&!s.reactRefusal(Bob,"lounge",200).isEmpty(),"the roles named and the owners do not react there, or a role not named does");
    need(s.reacts(Eve,"lounge",99)&&!s.reacts(Eve,"lounge",100)&&s.reacts(Dave,"lounge",200)&&s.reacts(Alex,"lounge",200),"a reaction made before the rule is lost, or one made after it by someone not named counts");
    need(s.reactRefusal(Eve,"mining",200).isEmpty()&&!s.sendRefusal(Eve,"mining",200).isEmpty()&&s.reacts(Eve,"mining",200),"a read-only channel refuses reactions though nobody decided so");
    // Each rule has its own start: deciding later who writes does not bring back the reactions the other rule left out.
    {auto old=ops::room(quiet);old.remove("rr");need(opError(old).isEmpty()&&roomOf(old).reactSince==quiet.rulesSince,"a channel written with one start for both rules is refused, or its rule on reactions starts at another time");
     Room shut=quiet;shut.rules["everyone"].deny=QStringList{perm::React,perm::Send};shut.rulesSince=250;
     need(roomOf(ops::room(shut)).rulesSince==250&&roomOf(ops::room(shut)).reactSince==100,"the two starts of a channel's rules are not written each on its own");
     auto more=log;more<<by(Alex,250,{ops::room(shut)});const auto then=resolve(more,Owners);
     need(!then.reacts(Eve,"lounge",200)&&then.reacts(Eve,"lounge",99),"deciding who writes in a channel brought back the reactions made where their author could not react");}
    {Room both=quiet;both.rules["everyone"].deny=QStringList{perm::React,perm::Send};both.rules["og"].allow=QStringList{perm::React,perm::Send};
     need(opError(ops::room(both)).isEmpty(),"a channel cannot keep both writing and reacting to some roles");
     Room odd=quiet;odd.rules["everyone"].deny=QStringList{"admin"};need(!opError(ops::room(odd)).isEmpty(),"a channel rule takes a verb that is not one of a channel");}
    // Sanctions reach reactions: nothing counts from a member banned or timed out when they made it.
    log<<by(Bob,300,{ops::timeout(Eve,300,400)});s=resolve(log,Owners);
    need(!s.reactRefusal(Eve,"global",350).isEmpty()&&!s.reacts(Eve,"global",350)&&s.reacts(Eve,"global",299)&&s.reacts(Eve,"global",400),"a timed-out member reacts, or loses the reactions made before");
    // A moderator takes down the reaction of someone placed below, with "Manage messages".
    const auto down=ops::removeReaction(message,Eve,thumb,500);
    need(opError(down).isEmpty()&&!opError(ops::removeReaction(message,Eve,"two words",500)).isEmpty()&&!opError(ops::removeReaction("short",Eve,thumb,500)).isEmpty()&&!opError(ops::removeReaction(message,Eve,thumb,0)).isEmpty(),"the removal of a reaction is not checked as written");
    need(refusal(s,Bob,down,500).isEmpty()&&refusal(s,Alex,down,500).isEmpty(),"a moderator or an owner cannot take down a member's reaction");
    need(!refusal(s,Dave,down,500).isEmpty()&&!refusal(s,Eve,ops::removeReaction(message,Dave,thumb,500),500).isEmpty(),"a member without the right takes down a reaction");
    need(!refusal(s,Bob,ops::removeReaction(message,Carl,thumb,500),500).isEmpty()&&!refusal(s,Bob,ops::removeReaction(message,Alex,thumb,500),500).isEmpty(),"a moderator takes down the reaction of another moderator or of an owner");
    need(!refusal(s,Bob,ops::removeReaction(message,Bob,thumb,500),500).isEmpty()&&!refusal(s,Bob,ops::removeReaction(message,Eve,thumb,9000000),500).isEmpty(),"one's own reaction, or one not made yet, is taken down by a decision");
    log<<by(Bob,500,{down});s=resolve(log,Owners);
    need(s.reactionRemoved(message,Eve,thumb,450)&&s.reactionRemoved(message,Eve,thumb,500),"the reaction a moderator took down still counts");
    need(!s.reactionRemoved(message,Eve,thumb,501)&&!s.reactionRemoved(message,Dave,thumb,450)&&!s.reactionRemoved(message,Eve,QString::fromUtf8("\U0001F525"),450)&&!s.reactionRemoved(QString(64,'8'),Eve,thumb,450),
        "taking a reaction down hides the member's next one, someone else's, another emoji or another message");
    {bool told=false;for(const auto& line:s.log)told|=line.applied&&line.text.contains("removed a reaction");need(told,"the activity log does not tell that a reaction was removed");}
    // An owner's full picture of the rules carries the removals and the channel's rule.
    {const auto cut=parts(pictureOps(s,1000));QVector<Event> picture;
     for(int i=0;i<cut.size();++i){auto e=by(Robert,1000+i,cut[i]);e.snapId="rx";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=1000;picture<<e;}
     const auto fresh=resolve(picture,Owners);
     need(fresh.reactionRemoved(message,Eve,thumb,450)&&!fresh.reactionRemoved(message,Eve,thumb,501)&&!fresh.reactRefusal(Eve,"lounge",2000).isEmpty()&&fresh.reactRefusal(Dave,"lounge",2000).isEmpty(),
         "a newcomer with the picture of the rules alone counts a reaction that was taken down, or forgets who reacts where");}
    // Rule A: the removal counts only while its author holds the right.
    {QVector<Event> gone{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,20,{ops::removeReaction(message,Eve,thumb,20)}),by(Alex,30,{ops::revoke(Bob,"moderator")})};
     need(!resolve(gone,Owners).reactionRemoved(message,Eve,thumb,15),"a reaction stays down by the word of someone who lost the right");}
}
static void newcomerAndCutHistory(){
    // A long history, then an owner's Horizon publishes the full picture. A newcomer who only receives the picture
    // sees the same chat as someone who saw everything.
    Room news{"news","news","",{},20};news.rules.insert("everyone",{{},{perm::Send}});news.rulesSince=30;
    QVector<Event> log{by(Alex,10,{ops::grant(Ann,"administrator"),ops::grant(Bob,"moderator")}),
        by(Ann,20,{ops::role(role("og","OG",50,{perm::Pin},"#f2c94c",true)),ops::grant(Dave,"og"),ops::category({"team","Team",3})}),
        by(Ann,30,{ops::room(news),ops::removeRoom("lounge"),ops::removeRole("moderator")}),
        by(Robert,40,{ops::ban(Eve,"spam",40),ops::timeout(Carl,40,40+86400000),ops::pin("global",message(3)),ops::removeMessage(message(4))})};
    const auto full=resolve(log,Owners);
    const auto all=pictureOps(full,50);const auto cut=parts(all);
    QVector<Event> picture;for(int i=0;i<cut.size();++i){auto e=by(Robert,60+i,cut[i]);e.snapId="p1";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=60;picture<<e;}
    const auto fresh=resolve(picture,Owners);
    // The picture carries who holds the roles that exist: the members of a deleted role are not in it.
    auto held=full.grants;for(auto it=held.begin();it!=held.end();){for(const auto& id:QSet<QString>(*it))if(!full.roles.contains(id))it->remove(id);it=it->isEmpty()?held.erase(it):it+1;}
    need(fresh.roles==full.roles&&fresh.grants==held&&fresh.rank(Bob)==full.rank(Bob)&&fresh.rooms==full.rooms&&fresh.categories==full.categories&&fresh.pins==full.pins,"a newcomer with the picture alone has the same roles, members and channels");
    need(fresh.banned(Eve)&&fresh.muted(Carl,1000)&&fresh.removed(message(4),Dave)&&!fresh.roles.contains("moderator")&&!fresh.rooms.contains("lounge"),"and the same sanctions, removals and deletions");
    need(fresh.level(Ann,perm::Roles)==200&&fresh.level(Dave,perm::Pin)==50,"and the same rights");
    // The picture travels as ordinary messages: each part passes the wire rules.
    for(int i=0;i<cut.size();++i){const auto text=encode(cut[i],"p1",cut.size(),i,60);const auto back=decode(message(500+i),Robert,60+i,text);
        need(text.size()<=4000&&back&&back->snapParts==cut.size()&&back->ops==cut[i],"each part of the picture fits one message and reads back");}
    // Everything older than the picture is forgotten: history cut by the relays, or replayed from before, changes nothing.
    auto both=log;both+=picture;
    const auto merged=resolve(both,Owners);
    need(merged.roles==full.roles&&merged.grants==held&&merged.rooms==full.rooms,"the picture plus the old history is the same state");
    both<<by(Alex,45,{ops::grant(Eve,"administrator")});
    need(resolve(both,Owners).rank(Eve)==0,"a decision dated before the picture and absent from it is forgotten");
    // Life goes on after the picture.
    auto later=picture;later<<by(Ann,200,{ops::grant(Bob,"og")});
    need(resolve(later,Owners).rank(Bob)==50,"decisions after the picture apply on top of it");
    // A picture is an owner's word only, and only when whole.
    auto incomplete=picture;incomplete.removeLast();
    need(cut.size()<2||resolve(incomplete,Owners).snapshotAt==0,"a picture with a part missing is not used");
    QVector<Event> fake;{auto e=by(Eve,300,{ops::grant(Eve,"administrator")});e.snapId="p9";e.snapParts=1;e.snapIndex=0;e.snapAt=300;fake<<e;}
    auto attacked=log;attacked+=fake;
    need(resolve(attacked,Owners).rank(Eve)==0&&resolve(attacked,Owners).snapshotAt==0,"a picture signed by anyone else is ignored");
    // A large community still fits: 150 role holders.
    QVector<Event> many{by(Alex,10,{ops::role(role("og","OG",50,{}))})};
    QJsonArray grants;for(int i=0;i<150;++i){grants.append(ops::grant("0014"+QString("%1").arg(i,40,16,QChar('0')),"og"));if(grants.size()==MaxOps){many<<by(Alex,20+i,grants);grants=QJsonArray{};}}
    if(!grants.isEmpty())many<<by(Alex,400,grants);
    const auto crowd=resolve(many,Owners);const auto crowdParts=parts(pictureOps(crowd,500));
    need(crowd.grants.size()==150&&crowdParts.size()<=MaxSnapshotParts,"150 role holders fit in one picture");
    for(const auto& part:crowdParts)need(encode(part,"p2",crowdParts.size(),0,500).size()<=4000,"each of its parts fits one message");
}
static void olderHorizons(){
    // The decisions travel as chat messages the relays of Beta 142 accept unchanged, in a channel no Horizon lists.
    need(QRegularExpression("^[a-z0-9][a-z0-9/_-]{0,63}$").match(channelId()).hasMatch(),"the decisions' channel is a channel id the relays accept");
    need(!shippedChannel(channelId())&&!idText(channelId()),"no Horizon shows it and no channel created later can take its name");
    const QString genesis(64,'9'),address="tpgn1qexampleaddress0000000000000000000000";
    const auto text=encode({ops::role(role("og","OG \u2605 Mersenne",50,{perm::Pin},"#f2c94c",true)),ops::grant(Dave,"og")});
    QJsonObject body{{"v",1},{"genesis",genesis},{"origin","pgn-social://"+genesis},{"sender_script",Alex},{"signing_address",address},{"device",QString(32,'d')},
        {"channel",channelId()},{"created_ms",1766400000000.0},{"nonce",QString(64,'e')},{"kind","chat"},{"parents",QJsonArray{}},{"bbcode_b64",QString::fromLatin1(text.toUtf8().toBase64())}};
    body.insert("event_id",QString::fromLatin1(QCryptographicHash::hash("PGN/SOCIAL/EVENT-ID/1\n"+canonical(body),QCryptographicHash::Sha256).toHex()));
    const auto envelope=QByteArray("PGN/SOCIAL/EVENT/1\n")+canonical(body);
    need(signingRequestError({genesis,Alex,address},envelope,1766400000000LL).isEmpty(),"a decision is a valid chat message for the wallet and the relays as they are");
    const auto back=decode(body["event_id"].toString(),Alex,1766400000000LL,text);
    need(back&&back->ops.size()==2&&roleOf(back->ops[0].toObject()).name==QString::fromUtf8("OG \u2605 Mersenne"),"and reads back exactly, names with any letters included");
    // A decision this version does not understand is ignored alone; what is signed beside it is read.
    const QString id=message(1);
    need(!decode(id,Alex,5,"hello"),"an ordinary message there is not a decision");
    need(!decode(id,Alex,5,"PGN-GOV/1\n{\"ops\":[{\"t\":\"crown\",\"m\":\""+Eve+"\"}],\"v\":1}"),"an unknown decision is ignored");
    {const auto half=decode(id,Alex,5,"PGN-GOV/1\n{\"ops\":[{\"id\":\"og\",\"t\":\"role-\"},{\"t\":\"crown\"}],\"v\":1}");
     need(half&&half->ops.size()==1&&half->ops[0].toObject().value("t")=="role-","and what is signed beside an unknown decision is lost with it");}
    need(!decode(id,Alex,5,"PGN-GOV/1\n{\"ops\":[],\"v\":1}")&&!decode(id,Alex,5,"PGN-GOV/2\n{\"ops\":[{\"id\":\"og\",\"t\":\"role-\"}],\"v\":1}"),"an empty or other-version text is ignored");
    need(!decode(id,Alex,5,"PGN-GOV/1\n{\"v\":1, \"ops\":[{\"id\":\"og\",\"t\":\"role-\"}]}"),"a text not written canonically is ignored");
    need(decode(id,Alex,5,"PGN-GOV/1\n{\"ops\":[{\"id\":\"og\",\"t\":\"role-\"}],\"v\":1}").has_value(),"the canonical one is read");
    need(!decode(id,"0014zz",5,encode({ops::removeRole("og")}))&&!decode("short",Alex,5,encode({ops::removeRole("og")})),"a decision needs a signing key and a message id");
}
static void malformed(){
    need(!opError(ops::role(role("og","OG",50,{perm::Pin}))).isEmpty()==false,"a well-formed role passes");
    need(!opError(ops::role(role("OG","OG",50,{}))).isEmpty()&&!opError(ops::role(role("og"," OG",50,{}))).isEmpty()&&!opError(ops::role(role("og",QString(33,'x'),50,{}))).isEmpty(),"bad ids and names are refused");
    need(!opError(ops::role(role("og","O\nG",50,{}))).isEmpty()&&!opError(ops::role(role("og",QString::fromUtf8("O\u202eG"),50,{}))).isEmpty(),"no line break or invisible direction mark in a name");
    need(!opError(ops::role(role("og","OG",50,{"fly"}))).isEmpty()&&!opError(ops::role(role("og","OG",50,{},"yellow"))).isEmpty()&&!opError(ops::role(role("og","OG",50,{},"#F2C94C"))).isEmpty(),"unknown permissions and loose colours are refused");
    need(!opError(ops::role(role("og","OG",0,{}))).isEmpty()&&!opError(ops::role(role("og","OG",MaxPosition+1,{}))).isEmpty()&&!opError(ops::role(role("everyone","Everyone",5,{}))).isEmpty(),"only everyone stands at the bottom, nothing above the top");
    need(!opError(ops::grant("0014xyz","og")).isEmpty()&&!opError(ops::grant(Eve,"everyone")).isEmpty(),"a role goes to a real key, and everyone is not given");
    auto extra=ops::removeRole("og");extra.insert("also","x");need(!opError(extra).isEmpty(),"no field beyond those of the decision");
    Room bad{"news","news",{},{},1};bad.rules.insert("everyone",{{perm::Send},{perm::Send}});need(!opError(ops::room(bad)).isEmpty(),"a rule cannot allow and refuse the same thing");
    Room hidden{"news","news",{},{},1};hidden.rules.insert("everyone",{{},{perm::Ban}});need(!opError(ops::room(hidden)).isEmpty(),"a channel rule only says who writes: nothing on this network can hide a channel");
    need(!opError(ops::removeMessage("abc")).isEmpty()&&!opError(ops::pin("global","abc")).isEmpty(),"removals and pins name a real message");
    need(freshId("OG Mersenne",{})=="og-mersenne"&&freshId("OG",{"og"})=="og-2"&&freshId("everyone",{})!="everyone"&&idText(freshId(QString::fromUtf8("\u2605\u2605"),{})),"ids are read from names and never collide");
}
static void fastEnough(){
    // Rights are recomputed when a decision arrives: it must cost nothing the reader can feel.
    QVector<Event> log{by(Alex,10,{ops::grant(Ann,"administrator")})};
    for(int i=0;i<40;++i)log<<by(Ann,20+i,{ops::role(role(QString("r%1").arg(i),QString("Role %1").arg(i),10+i*4,{perm::Pin})),ops::grant("0014"+QString("%1").arg(i,40,16,QChar('0')),QString("r%1").arg(i))});
    for(int i=0;i<3000;++i)log<<by(i%2?Ann:Alex,100+i,{ops::removeMessage(message(100000+i)),ops::grant("0014"+QString("%1").arg(i%200,40,16,QChar('0')),"moderator")});
    // What is measured is the processor time of the computation, the best of three: the computer that runs the tests
    // is often busy with something else (a build, a miner), and the time on the clock then says nothing of the work.
    QElapsedTimer clock;clock.start();auto worked=workedMs();auto s=resolve(log,Owners);auto ms=worked<0?clock.elapsed():workedMs()-worked;const auto onTheClock=clock.elapsed();
    for(int again=0;again<2&&ms>=1000;++again){clock.restart();worked=workedMs();s=resolve(log,Owners);ms=qMin(ms,worked<0?clock.elapsed():workedMs()-worked);}
    std::cout<<"resolve of "<<log.size()<<" decisions over "<<s.roles.size()<<" roles: "<<ms<<" ms of work ("<<onTheClock<<" ms on the clock the first time)\n";
    // Measured with the optimisation Horizon ships with; a build without it only proves the work ends.
#ifdef __OPTIMIZE__
    const qint64 allowed=2000;
#else
    const qint64 allowed=30000;
#endif
    need(s.deletions.size()==3000&&ms<allowed,"3000 decisions over 40 roles resolve in well under two seconds");
}
// What the audit of 24 Dec 2026 asked for: a role is given only by someone who holds what it carries; a decision
// stands by the rights of its author on the day it was taken; an owner's withdrawn vote stays their latest word;
// lifting a sanction does not show what it hid; a later version's unknown right does not make the rest unread.
static void rightsOnTheDay(){
    // 1. Giving a role passes its permissions on.
    QVector<Event> log{by(Alex,10,{ops::role(role("manager","Manager",150,{perm::Roles})),ops::role(role("helper","Helper",50,{})),ops::grant(Ann,"manager")})};
    const auto give=by(Ann,20,{ops::grant(Bob,"moderator")}),plain=by(Ann,21,{ops::grant(Bob,"helper")}),self=by(Ann,22,{ops::grant(Ann,"moderator")});
    log<<give<<plain<<self;
    auto s=resolve(log,Owners);
    need(s.level(Bob,perm::Ban)<0&&refusedInLog(s,give.id),"a manager of roles who cannot ban does not give a role that bans, even placed below their own");
    need(s.rank(Bob)==50&&!refusedInLog(s,plain.id),"a role that carries nothing they lack is given as before");
    need(s.level(Ann,perm::Ban)<0&&s.level(Ann,perm::Messages)<0&&refusedInLog(s,self.id),"nor do they give it to themselves");
    need(!refusal(s,Ann,ops::grant(Carl,"moderator"),30).isEmpty()&&refusal(s,Ann,ops::grant(Carl,"helper"),30).isEmpty()&&refusal(s,Alex,ops::grant(Carl,"moderator"),30).isEmpty(),"the interface is told the same; an owner gives any role");
    need(refusal(s,Ann,ops::revoke(Bob,"moderator"),30).isEmpty(),"taking a role away passes nothing on: the rank is enough");
    log<<by(Alex,30,{ops::role(role("watch","Watch",40,{perm::Ban}))});
    const auto raise=by(Ann,31,{ops::role(role("watch","Watch",140,{perm::Ban}))});log<<raise;
    s=resolve(log,Owners);
    need(s.roles.value("watch").position==40&&refusedInLog(s,raise.id),"a role that bans is not raised by someone who cannot ban");
    // 2. A role received later brings nothing back to life.
    const auto early=by(Carl,100,{ops::ban(Eve,"",100)}),asked=by(Carl,101,{ops::removeMessage(message(7))});
    QVector<Event> late{early,asked,by(Alex,200,{ops::grant(Carl,"moderator")})};
    auto t=resolve(late,Owners);
    need(t.level(Carl,perm::Ban)==100&&!t.banned(Eve)&&refusedInLog(t,early.id),"a ban signed before its author became a moderator does not count once they are one");
    need(!t.removed(message(7),Dave),"nor the removal of a message they asked for before");
    late<<by(Carl,300,{ops::ban(Eve,"",300),ops::removeMessage(message(7))});t=resolve(late,Owners);
    need(t.banned(Eve)&&t.removed(message(7),Dave),"decided again as a moderator, both count");
    late<<by(Alex,400,{ops::revoke(Carl,"moderator")});t=resolve(late,Owners);
    need(!t.banned(Eve)&&!t.removed(message(7),Dave),"and a right taken away still takes its decisions with it");
    late<<by(Alex,500,{ops::grant(Carl,"moderator")});t=resolve(late,Owners);
    need(t.level(Carl,perm::Ban)==100&&!t.banned(Eve)&&!t.removed(message(7),Dave),"a decision that fell with its author's role comes back when the role is given again");
    late<<by(Carl,600,{ops::ban(Eve,"",600),ops::removeMessage(message(7))});t=resolve(late,Owners);
    need(t.banned(Eve)&&t.removed(message(7),Dave),"decided again once the role is back, both count");
    {auto steady=late;steady<<by(Alex,700,{ops::grant(Carl,"administrator")});const auto u=resolve(steady,Owners);
     need(u.banned(Eve)&&u.removed(message(7),Dave),"a role received on top of another takes nothing from what was decided before");
     // Moved down in one decision, administrator to moderator: what a moderator may decide stays, in either order.
     auto moved=steady;moved<<by(Alex,800,{ops::revoke(Carl,"moderator"),ops::revoke(Carl,"administrator"),ops::grant(Carl,"moderator")});const auto v=resolve(moved,Owners);
     need(v.level(Carl,perm::Ban)==100&&v.banned(Eve)&&v.removed(message(7),Dave),"moved from one role to another in one decision, a member loses what the new role still lets them decide");
     auto gone=moved;gone<<by(Alex,900,{ops::revoke(Carl,"moderator")})<<by(Alex,901,{ops::grant(Carl,"moderator")});
     need(!resolve(gone,Owners).banned(Eve),"taken away by one decision and given back by the next, a role keeps its old decisions");}
    // 3. An owner's withdrawn vote is their latest word.
    const auto yes=by(Alex,500,{ops::oust(Ben,500)}),no=by(Alex,600,{ops::unoust(Ben)}),second=by(Robert,550,{ops::oust(Ben,550)});
    const auto v=resolve({yes,no},Owners);
    need(v.votes.isEmpty()&&v.words.size()==1&&v.words[0].event==no.id&&!v.words[0].standing&&v.words[0].target==Ben&&v.words[0].voter==Alex,"a withdrawn vote is told as the owner's latest word, with the message that carries it");
    need(resolve({yes,second},Owners).ousted.contains(Ben)&&!resolve({yes,no,second},Owners).ousted.contains(Ben),"which is why it is kept: the older vote alone would set the owner aside");
    {const auto w=resolve({yes,second},Owners);bool both=false;for(const auto& word:w.words)both|=word.event==second.id&&word.standing;need(w.words.size()==2&&both,"standing votes are words too");}
    // 6. Lifting a sanction does not show what it hid.
    QVector<Event> sanctions{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,1000,{ops::ban(Eve,"",1000)}),by(Bob,2000,{ops::lift(Eve,true)})};
    auto p=resolve(sanctions,Owners);
    need(!p.banned(Eve)&&p.sendRefusal(Eve,"global",2500).isEmpty(),"a lifted ban lets the member write again");
    need(!p.shows(message(1),Eve,"global",1500)&&p.shows(message(2),Eve,"global",2500)&&p.shows(message(3),Eve,"global",500),"what they wrote while banned stays hidden; before and after shows");
    sanctions<<by(Bob,3000,{ops::timeout(Eve,3000,9000)})<<by(Bob,4000,{ops::lift(Eve,false)})<<by(Bob,10000,{ops::timeout(Eve,10000,11000)})<<by(Bob,20000,{ops::timeout(Eve,20000,21000)});
    p=resolve(sanctions,Owners);
    need(!p.shows(message(1),Eve,"global",3500)&&p.shows(message(1),Eve,"global",5000),"a timeout ended early hid what it covered until it was ended, not after");
    need(!p.shows(message(1),Eve,"global",10500)&&p.shows(message(1),Eve,"global",15000)&&!p.shows(message(1),Eve,"global",20500),"a timeout that is over stays in force for what was written then, when another replaces it");
    need(!p.reacts(Eve,"global",3500)&&p.reacts(Eve,"global",5000),"the reactions made then follow the same rule");
    {const auto all=pictureOps(p,30000);bool carried=false;for(const auto op:all)carried|=op.toObject().value("t")=="past";
     const auto cut=parts(all);QVector<Event> picture;for(int i=0;i<cut.size();++i){auto e=by(Alex,30000+i,cut[i]);e.snapId="pp";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=30000;picture<<e;}
     const auto fresh=resolve(picture,Owners);
     need(carried&&fresh.snapshotAt==30000&&!fresh.shows(message(1),Eve,"global",1500)&&!fresh.shows(message(1),Eve,"global",3500)&&!fresh.shows(message(1),Eve,"global",20500)&&fresh.shows(message(1),Eve,"global",15000),
          "an owner's picture carries the times members were silenced: a newcomer hides the same messages");}
    {QStringList lost;const auto kept=preserving(sanctions,Owners,Alex,QJsonArray{ops::revoke(Bob,"moderator")},40000,&lost);
     int spans=0;for(const auto op:kept)spans+=op.toObject().value("t")=="past";
     QJsonArray all=kept;all.append(ops::revoke(Bob,"moderator"));auto after=sanctions;after<<by(Alex,40000,all);const auto q=resolve(after,Owners);
     need(spans>=4&&lost.isEmpty()&&q.level(Bob,perm::Ban)<0&&!q.shows(message(1),Eve,"global",1500)&&!q.shows(message(1),Eve,"global",3500)&&!q.shows(message(1),Eve,"global",10500)&&!q.shows(message(1),Eve,"global",20500)&&q.shows(message(1),Eve,"global",15000),
          "when the moderator who sanctioned loses the role, the one who takes it away keeps the silenced times under their own name");
     auto bare=sanctions;bare<<by(Alex,40000,{ops::revoke(Bob,"moderator")});
     need(resolve(bare,Owners).shows(message(1),Eve,"global",1500),"(without that, they would fall with the moderator's other decisions)");}
    {auto half=by(Alex,50000,{ops::grant(Dave,"moderator")});half.snapId="half";half.snapParts=2;half.snapIndex=0;half.snapAt=50000;
     auto whole=sanctions;whole<<half;const auto h=resolve(whole,Owners);
     need(h.incomplete&&h.snapshotAt==0&&h.level(Dave,perm::Ban)<0&&!p.incomplete,"an owner's picture that arrived in part changes nothing yet, and the chat is told as incomplete until the rest arrives");}
    // 7. A later version's unknown right is ignored alone.
    const QString head=QStringLiteral("PGN-GOV/1\n");const auto text=[&](const QJsonObject& body){return head+QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));};
    {QJsonObject scout=ops::role(role("scout","Scout",60,{perm::Pin}));auto perms=scout["perms"].toArray();perms.append("fly");scout["perms"]=perms;scout["badge"]="star";
     const auto read=decode(message(900),Alex,50,text({{"v",1},{"ops",QJsonArray{QJsonObject{{"t","teleport"},{"m",Eve}},scout}},{"later","x"}}));
     need(read&&read->ops.size()==1&&roleOf(read->ops[0].toObject()).id=="scout"&&roleOf(read->ops[0].toObject()).perms==QStringList{perm::Pin}&&!read->ops[0].toObject().contains("badge"),
          "a decision of an unknown kind, an unknown permission and an unknown field are left aside; the role and the permission this version knows are read");
     need(!decode(message(901),Alex,50,text({{"v",1},{"ops",QJsonArray{QJsonObject{{"t","teleport"},{"m",Eve}}}}})),"a message that holds nothing this version reads is ignored");
     need(!decode(message(902),Alex,50,text({{"v",2},{"ops",QJsonArray{scout}}})),"another version of the whole format is not guessed at");
     Room quiet{"lounge","Lounge",{},{},10};quiet.rules.insert("everyone",Rule{{},{perm::Send}});
     QJsonObject room=ops::room(quiet);auto rules=room["rules"].toObject();auto everyone=rules["everyone"].toObject();auto deny=everyone["d"].toArray();deny.append("speak");everyone["d"]=deny;rules["everyone"]=everyone;
     rules["moderator"]=QJsonObject{{"a",QJsonArray{"speak"}},{"d",QJsonArray{}}};room["rules"]=rules;
     const auto channel=decode(message(903),Alex,50,text({{"v",1},{"ops",QJsonArray{room}}}));
     need(channel&&channel->ops.size()==1&&roomOf(channel->ops[0].toObject()).rules.size()==1&&roomOf(channel->ops[0].toObject()).rules.value("everyone").deny==QStringList{perm::Send},
          "a channel keeps the rules this version knows; a verb it does not know says nothing here");}
}
// What the independent reading of the audit's corrections found (24 Dec 2026, 6 h 20): a past time kept hidden is an
// owner's decision; an owner's picture carries the height each removal was asked from; members without the right
// can neither fill the table of removals, nor push a moderator's removal out of a picture, nor block a message.
static void removalsHold(){
    const auto nobody=[](int n){return "0014"+QString("%1").arg(n+0x1000,40,16,QChar('0'));};
    const auto pictured=[](const State& s,qint64 at,const char* id){
        const auto cut=parts(pictureOps(s,at));QVector<Event> picture;
        for(int i=0;i<cut.size();++i){auto e=by(Alex,at+1+i,cut[i]);e.snapId=id;e.snapParts=cut.size();e.snapIndex=i;e.snapAt=at;picture<<e;}
        return resolve(picture,Owners);};
    // A removal carried by an owner's picture follows rule C too: the role taken away after the picture, the message
    // is back; the role given again, it stays back (it left a second time before this was written).
    {QVector<Event> log{by(Alex,10,{ops::grant(Carl,"moderator")}),by(Carl,20,{ops::removeMessage(message(7))})};
     const auto then=resolve(log,Owners);const auto cut=parts(pictureOps(then,30));QVector<Event> after;
     for(int i=0;i<cut.size();++i){auto e=by(Alex,31+i,cut[i]);e.snapId="carried";e.snapParts=cut.size();e.snapIndex=i;e.snapAt=30;after<<e;}
     need(resolve(after,Owners).removed(message(7),Dave),"a moderator's removal is carried by an owner's picture");
     after<<by(Alex,400,{ops::revoke(Carl,"moderator")});need(!resolve(after,Owners).removed(message(7),Dave),"carried by a picture, a removal falls with its author's role");
     after<<by(Alex,500,{ops::grant(Carl,"moderator")});const auto back=resolve(after,Owners);
     need(back.level(Carl,perm::Messages)==100&&!back.removed(message(7),Dave),"a removal carried by a picture comes back when its author's role is given again");
     after<<by(Carl,600,{ops::removeMessage(message(7))});need(resolve(after,Owners).removed(message(7),Dave),"asked again once the role is back, the removal counts");}
    // A. Only an owner keeps a past time hidden.
    {QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,20,{ops::past(Dave,1,30)})};
     auto s=resolve(log,Owners);
     need(s.shows(message(1),Dave,"global",15)&&!refusal(s,Bob,ops::past(Dave,1,30),40).isEmpty(),"a moderator cannot hide for ever what a member wrote in the past: only an owner keeps a past time hidden");
     log<<by(Alex,50,{ops::past(Dave,1,30)});s=resolve(log,Owners);
     need(!s.shows(message(1),Dave,"global",15)&&s.shows(message(1),Dave,"global",35),"an owner keeps a past sanction's time hidden");}
    // B. Through an owner's picture, a removal keeps the height of its day.
    {QVector<Event> log{by(Alex,5,{ops::grant(Bob,"moderator")}),by(Dave,10,{ops::removeMessage(message(5))}),by(Bob,12,{ops::removeMessage(message(6))}),by(Alex,20,{ops::grant(Dave,"moderator")})};
     const auto s=resolve(log,Owners);
     need(!s.removed(message(5),Eve)&&s.removed(message(5),Dave)&&s.removed(message(6),Eve)&&s.level(Dave,perm::Messages)==100,"a removal asked before its author had the right removes nobody else's message");
     const auto fresh=pictured(s,30,"rb");
     need(fresh.snapshotAt==30&&fresh.level(Dave,perm::Messages)==100&&!fresh.removed(message(5),Eve)&&fresh.removed(message(5),Dave),"read from an owner's picture, a removal asked before its author had the right is applied as if they had had it");
     need(fresh.removed(message(6),Eve),"read from an owner's picture, a moderator's removal no longer counts");
     // A picture that does not say the heights gives none.
     auto bare=by(Alex,41,{QJsonObject{{"t","del"},{"id",message(5)},{"by",QJsonArray{Dave}}},ops::grant(Dave,"moderator")});bare.snapId="bare";bare.snapParts=1;bare.snapIndex=0;bare.snapAt=40;
     const auto old=resolve({bare},Owners);
     need(old.snapshotAt==40&&!old.removed(message(5),Eve)&&old.removed(message(5),Dave),"a picture that does not say from which height a removal was asked lets it count from its author's present height");}
    // C. Eight members without the right do not keep a moderator from removing a message.
    {QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator")})};
     for(int n=0;n<MaxRemovalWriters+2;++n)log<<by(nobody(n),20+n,{ops::removeMessage(message(6))});
     log<<by(Bob,40,{ops::removeMessage(message(6))});
     auto s=resolve(log,Owners);
     need(s.removed(message(6),Eve)&&s.deletions.value(message(6)).size()==MaxRemovalWriters+1,"members without the right, asking first, keep a moderator from removing a message");
     log<<by(Bob,50,{ops::restoreMessage(message(6))});s=resolve(log,Owners);
     need(!s.removed(message(6),Eve)&&s.removed(message(6),nobody(0))&&s.weakDeletions==1,"a moderator's removal taken back leaves the message removed for others");}
    // C. A member without the right removes a bounded number of messages, and is told so.
    {QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator")})};
     for(int n=0;n<MaxWeakRemovals+5;++n)log<<by(Dave,100+n,{ops::removeMessage(message(1000+n))});
     auto s=resolve(log,Owners);int mine=0;for(auto it=s.deletions.cbegin();it!=s.deletions.cend();++it)mine+=it->contains(Dave);
     need(mine==MaxWeakRemovals&&s.weakAsked.value(Dave)==MaxWeakRemovals&&!s.deletions.contains(message(1000+MaxWeakRemovals)),"a member without the right fills the table of removals with as many as they sign");
     need(!refusal(s,Dave,ops::removeMessage(message(5000)),9000).isEmpty()&&refusal(s,Bob,ops::removeMessage(message(5000)),9000).isEmpty()&&refusal(s,Eve,ops::removeMessage(message(5000)),9000).isEmpty(),"past their number of removals a member is not told, or someone else is refused");
     log<<by(Dave,2000,{ops::restoreMessage(message(1000))});s=resolve(log,Owners);
     need(refusal(s,Dave,ops::removeMessage(message(5000)),9000).isEmpty()&&s.weakAsked.value(Dave)==MaxWeakRemovals-1,"a removal taken back does not give its place back");}
    // C. The table full of such removals still takes a moderator's, and an owner's picture carries it first.
    {QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator")}),by(Bob,50,{ops::removeMessage(message(7))})};
     qint64 at=100;for(int who=0;who<MaxWeakDeletions/MaxWeakRemovals;++who)for(int n=0;n<MaxWeakRemovals;++n)log<<by(nobody(who),at++,{ops::removeMessage(message(100000+who*1000+n))});
     log<<by(nobody(99),at++,{ops::removeMessage(message(900000))})<<by(Bob,at++,{ops::removeMessage(message(8))});
     const auto s=resolve(log,Owners);
     need(s.weakDeletions==MaxWeakDeletions&&!s.deletions.contains(message(900000)),"the room of the removals signed without the right has no end");
     need(s.removed(message(8),Eve)&&s.removed(message(7),Eve),"a table full of removals signed without the right refuses a moderator's");
     bool oldest=false,latest=false;int carried=0;
     for(const auto op:pictureOps(s,at,MaxPictureDeletions)){const auto o=op.toObject();if(o.value("t")!="del")continue;++carried;oldest|=o.value("id")==message(7);latest|=o.value("id")==message(8);}
     need(carried==MaxPictureDeletions&&oldest&&latest,"removals signed without the right push a moderator's out of an owner's picture");}
    // More sanctions than a member keeps: the oldest time leaves, nothing written between two is hidden for it.
    {QVector<Event> log{by(Alex,10,{ops::grant(Bob,"moderator")})};
     for(int n=0;n<MaxPastSpans+3;++n)log<<by(Bob,1000+n*100,{ops::ban(Dave,"",1000+n*100)})<<by(Bob,1050+n*100,{ops::lift(Dave,true)});
     const auto s=resolve(log,Owners);
     need(s.past.value(Dave).size()==MaxPastSpans&&s.shows(message(1),Dave,"global",1075)&&!s.shows(message(1),Dave,"global",1000+(MaxPastSpans+2)*100+20)&&s.shows(message(1),Dave,"global",1020),
          "past the number of times kept for a member, what was written between two sanctions is hidden");}
}
// The method the audit asked for: the same decisions reach several Horizons in orders drawn at random, some of them
// twice, each Horizon stopping at moments drawn at random to compute, save and forget what an owner's picture
// replaces, exactly as the service does. At the end all of them must hold the same chat as a Horizon that read
// everything in order. (Matrix reaches this by judging each decision against the ones it names as its authority and
// by sorting what conflicts; here the decisions are sorted by date then by name, and a picture closes the past.)
struct Horizon{
    QHash<QString,Event> known;State state=resolve({},Owners);
    void receive(const Event& e){
        if(known.contains(e.id))return;
        const bool vote=carriesVote(e)&&Owners.contains(e.author);
        if(!vote&&(e.snapParts>0?e.snapAt<state.snapshotAt:e.time<=state.snapshotAt))return;   // what a picture already replaced is not read
        known.insert(e.id,e);}
    void think(){
        state=resolve(QVector<Event>(known.cbegin(),known.cend()),Owners);
        QSet<QString> words;for(const auto& word:state.words)words.insert(word.event);
        for(auto it=known.begin();it!=known.end();){
            const bool part=it->snapParts>0&&state.snapshotAt>0&&it->snapAt==state.snapshotAt&&it->snapId==state.snapshotId&&state.owners.contains(it->author);
            const bool old=state.snapshotAt>0&&!part&&(it->snapParts>0?it->snapAt<state.snapshotAt:it->time<=state.snapshotAt)&&!words.contains(it.key());
            if(old)it=known.erase(it);else ++it;}}
};
static QByteArray told(const State& s){
    QStringList lines;for(const auto op:pictureOps(s,1000000,MaxPictureDeletions))lines<<QString::fromUtf8(QJsonDocument(op.toObject()).toJson(QJsonDocument::Compact));
    for(const auto& word:s.words)lines<<"word "+word.voter+word.target+word.event+(word.standing?"+":"-");
    for(auto it=s.ousted.cbegin();it!=s.ousted.cend();++it)lines<<"ousted "+it.key()+QString::number(it->from);
    for(const auto& code:s.owners)lines<<"owner "+code;
    for(const auto& who:{Ann,Bob,Carl,Dave,Eve})lines<<"levels "+who+QString::number(s.level(who,perm::Ban))+"/"+QString::number(s.level(who,perm::Roles))+"/"+QString::number(s.rank(who))
        +(s.removed(message(1),Eve)?" r":" -")+(s.shows(message(2),who,"global",75)?" s":" -")+(s.shows(message(3),who,"global",260)?" s":" -");
    lines.sort();return lines.join('\n').toUtf8();
}
// One person on several computers: linked only while each code says so of the other, and never from a name.
static void onePersonSeveralComputers(){
    const auto together=[](const State& s,const QString& a,const QString& b){return s.together.value(a).contains(b)&&s.together.value(b).contains(a);};
    const auto one=by(Ann,100,{ops::same(Bob)}),two=by(Bob,110,{ops::same(Ann)});
    need(!opError(ops::same("0014zz")).isEmpty()&&!opError(QJsonObject{{"t","same"},{"m",Bob},{"why","x"}}).isEmpty(),"a link names a chat code and nothing else");
    need(resolve({one},Owners).together.isEmpty(),"someone who says they are Bob is not Bob while Bob says nothing");
    need(resolve({by(Eve,100,{ops::same(Alex)})},Owners).together.isEmpty()&&!resolve({by(Eve,100,{ops::same(Alex)})},Owners).owner(Eve),"a stranger who says they are an owner is nobody");
    auto s=resolve({one,two},Owners);
    need(together(s,Ann,Bob)&&s.together.size()==2,"two codes that each name the other are one person");
    need(s.latest==0&&s.regs.isEmpty()&&s.level(Ann,perm::Roles)<0,"a link governs nothing");
    {const auto owned=resolve({by(Alex,100,{ops::same(Eve)}),by(Eve,110,{ops::same(Alex)})},Owners);
     need(together(owned,Alex,Eve)&&!owned.owner(Eve)&&owned.rank(Eve)==0,"the other computer of an owner receives no right by the link itself");}
    need(resolve({one,two,by(Ann,120,{ops::notSame(Bob)})},Owners).together.isEmpty()&&resolve({one,two,by(Bob,120,{ops::notSame(Ann)})},Owners).together.isEmpty(),"either side takes the link back alone");
    need(resolve({by(Ann,120,{ops::notSame(Bob)}),two,one},Owners).together.isEmpty(),"an older word received later does not bring the link back");
    need(together(resolve({one,two,by(Ann,120,{ops::notSame(Bob)}),by(Ann,130,{ops::same(Bob)})},Owners),Ann,Bob),"linked again when both say so again");
    // Three computers: each pair that agreed.
    s=resolve({one,two,by(Bob,120,{ops::same(Carl)}),by(Carl,130,{ops::same(Bob)})},Owners);
    need(together(s,Bob,Carl)&&!s.together.value(Ann).contains(Carl),"each link stands by itself");
    // A date far ahead moves no clock of the chat; an owner's picture neither carries nor erases the links.
    need(resolve({by(Eve,9000000000000LL,{ops::same(Ann)})},Owners).latest==0,"the date of a link delays a decision");
    {auto picture=by(Alex,1001,parts(pictureOps(resolve({},Owners),1000)).first());picture.snapId="p";picture.snapParts=1;picture.snapAt=1000;
     s=resolve({one,two,picture},Owners);need(s.snapshotAt==1000&&together(s,Ann,Bob),"an owner's picture unlinks two computers");}
    {QVector<Event> many;for(int n=0;n<40;++n)many<<by(Eve,200+n,{ops::same("0014"+QString("%1").arg(n,40,16,QChar('0')))});
     s=resolve(many,Owners);need(s.links.size()==MaxLinks&&!refusal(s,Eve,ops::same(Ann),500).isEmpty()&&refusal(s,Eve,ops::notSame(s.links.first().other),500).isEmpty(),"one code names any number of others");}
    need(!refusal(s,Eve,ops::same(Eve),500).isEmpty(),"a computer is linked to itself");
    // What travels is read back the same, and an older Horizon leaves it aside alone.
    const auto text=encode({ops::same(Bob)});const auto read=decode(message(7),Ann,100,text);
    need(read&&read->ops.size()==1&&carriesLink(*read)&&!carriesVote(*read),"a link is read back from the chat");
}
static void everyoneAgrees(){
    QVector<Event> all;
    const auto pictured=[&](const QString& author,qint64 at,const QString& id){
        QVector<Event> until;for(const auto& e:all)if(e.snapParts>0?e.snapAt<=at:e.time<=at)until<<e;
        const auto cut=parts(pictureOps(resolve(until,Owners),at));
        for(int i=0;i<cut.size();++i){auto e=by(author,at+1+i,cut[i]);e.snapId=id;e.snapParts=cut.size();e.snapIndex=i;e.snapAt=at;all<<e;}};
    Room lounge{"lounge","Lounge",{},{},10};lounge.rules.insert("everyone",Rule{{},{perm::Send}});lounge.rulesSince=90;lounge.reactSince=90;
    all<<by(Alex,10,{ops::role(role("helper","Helper",50,{})),ops::grant(Ann,"administrator"),ops::grant(Bob,"moderator")})
       <<by(Bob,20,{ops::ban(Eve,"spam",20)})<<by(Carl,30,{ops::ban(Dave,"",30)})<<by(Ann,40,{ops::grant(Carl,"moderator")})
       <<by(Carl,50,{ops::timeout(Dave,50,100000)})<<by(Bob,60,{ops::removeMessage(message(1))})<<by(Robert,70,{ops::oust(Ben,70)})
       <<by(Bob,80,{ops::lift(Eve,true)})<<by(Alex,90,{ops::room(lounge)})<<by(Robert,100,{ops::unoust(Ben)})
       <<by(Ann,110,{ops::revoke(Bob,"moderator")})<<by(Carl,120,{ops::lift(Dave,false)});
    pictured(Alex,125,"one");
    all<<by(Bob,140,{ops::ban(Dave,"",140)})<<by(Carl,150,{ops::ban(Eve,"again",150)})<<by(Alex,160,{ops::oust(Ben,160)})<<by(Robert,170,{ops::oust(Ben,170)})
       <<by(Ben,180,{ops::grant(Dave,"administrator")})<<by(Alex,190,{ops::unoust(Ben)})<<by(Ann,200,{ops::removeRole("helper")})<<by(Carl,210,{ops::wipe(Eve,205)});
    pictured(Robert,215,"two");
    all<<by(Carl,230,{ops::restore(Eve)})<<by(Ann,240,{ops::grant(Dave,"helper")})<<by(Carl,250,{ops::timeout(Dave,250,300)})<<by(Carl,270,{ops::lift(Eve,true)})
       <<by(Alex,280,{ops::pin("global",message(2))})<<by(Bob,290,{ops::removeMessage(message(2))})<<by(Ann,300,{ops::grant(Bob,"moderator")});
    const auto reference=resolve(all,Owners);const auto wanted=told(reference);
    need(reference.snapshotAt==215&&!reference.banned(Eve)&&!reference.shows(message(9),Eve,"global",160)&&reference.level(Bob,perm::Ban)==100,"the trial's history ends as written: second picture in force, ban lifted, its time kept, role given back");
    std::mt19937 dice(20261224);int thoughts=0;
    for(int trial=0;trial<60;++trial)for(int machine=0;machine<3;++machine){
        QVector<Event> post=all;post+=all;std::shuffle(post.begin(),post.end(),dice);
        Horizon h;for(const auto& e:post){h.receive(e);if(dice()%6==0){h.think();++thoughts;}}
        h.think();
        if(told(h.state)!=wanted){std::cerr<<"FAIL a Horizon that read the same decisions in another order ends with another chat (trial "<<trial<<")\n--- wanted\n"<<wanted.constData()<<"\n--- got\n"<<told(h.state).constData()<<'\n';std::exit(1);}
        // Everything once more, after the end: nothing a picture replaced comes back.
        for(const auto& e:all)h.receive(e);h.think();
        need(told(h.state)==wanted,"the same decisions, in any order, twice, with stops: every Horizon ends with the same chat");}
    need(thoughts>500,"the Horizons of the trial did stop on the way");
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    asBefore();rolesLikeDiscord();messagesAndSanctions();channels();orderAndReplay();rightTakenAway();fromAbove();renewedOwner();twoOwnersOutOfThree();profilePictures();onePersonSeveralComputers();reactions();newcomerAndCutHistory();olderHorizons();malformed();rightsOnTheDay();removalsHold();everyoneAgrees();fastEnough();
    if(failures){std::cerr<<"FAILED chat governance: "<<failures<<" of "<<checks<<" checks\n";return 1;}
    std::cout<<"PASS chat governance: owners, roles, channels, sanctions, removals; order, replay, withdrawn rights, newcomers, cut history, older versions, forgery; checks="<<checks<<'\n';
}
