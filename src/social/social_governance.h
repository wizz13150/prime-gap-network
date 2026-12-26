#pragma once
#include "ui/date_text.h"
#include "social/social_channels.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QVector>
#include <algorithm>
#include <array>
#include <limits>
#include <optional>

// Who may do what in the chat: owners, roles, channels, sanctions and removed messages.
//
// There is no server. Every decision is an ordinary signed chat message posted in a channel no Horizon shows
// (sys/gov-1), so the relays of Beta 142 already carry it. Each Horizon reads the same decisions and computes the same
// state from them, with the owners written in the program as the root of trust.
//
// The rule that makes this safe without a server (rule A): a decision counts only while its author STILL holds the
// right it needs. A date is written by its author and can be made up; a right is not. So someone whose role was taken
// away cannot slip in a decision "dated from before". What that person did rightfully is taken over, at the moment the
// right is removed, under the signature of whoever removes it (preserving()).
//
// And (rule B) a decision counts only if its author ALREADY held that right on the day of the decision: a role given
// later brings nothing back to life. So a decision stands by the lower of two heights: the one its author acted from
// that day, and the one they still act from now.
//
// What survives when a right is taken away: every decision still in force that the one who takes it away may decide
// too is signed again under their name, in the same message (preserving(); the interface names what cannot be kept
// before anything is sent). The times a member was silenced are kept the same way, so that what they wrote then
// stays hidden. Everything else that person decided falls.
//
// A right acts from the height of the highest role that carries it, and reaches only what stands strictly below:
// authority therefore always comes from above, and the state is computed from the top down without any loop. A profile
// picture gives no right: removing one reaches those of the same rank as well.
namespace pgn::social::gov {

inline const QString& channelId(){static const QString id=QStringLiteral("sys/gov-1");return id;}
constexpr int Top=std::numeric_limits<int>::max();   // the height of an owner
constexpr int MaxRoles=50,MaxRooms=48,MaxCategories=16,MaxOps=64,MaxPosition=1000,MaxBody=3800,MaxPins=50;
// Removals asked by members without the right to manage messages (each one's own messages) have their own, smaller
// room: they can neither fill the table of the moderators' removals nor push these out of an owner's picture.
constexpr int MaxWeakDeletions=2000,MaxWeakRemovals=200,MaxRemovalWriters=8;
constexpr int MaxEvents=6000,MaxDeletions=4000,MaxLog=400,MaxSnapshotParts=64,MaxPictureDeletions=400,MaxReactionRemovals=2000;
constexpr int MaxLinks=8,MaxLinkWords=16;           // the other computers one code names as its own; the words kept of each code
constexpr int MaxPastMembers=2000,MaxPastSpans=32,MaxPicturePast=600;   // the times members were silenced before
constexpr qint64 MaxTimeoutMs=28LL*86400*1000;      // as long as Discord allows

namespace perm {
inline const QString Admin=QStringLiteral("admin"),Roles=QStringLiteral("roles"),Channels=QStringLiteral("channels"),
    Ban=QStringLiteral("ban"),Timeout=QStringLiteral("timeout"),Messages=QStringLiteral("messages"),Pin=QStringLiteral("pin");
// Not a permission of a role: the one thing a channel's rule allows or refuses. Everyone writes everywhere unless a
// channel says otherwise, and every Horizon applies that rule to what it shows; a permission that only the writer's
// own Horizon could apply would promise more than it does.
inline const QString Send=QStringLiteral("send");
// The same for reactions: everyone reacts everywhere unless a channel keeps it to some roles (Discord's "Add
// Reactions", set per role and per channel).
inline const QString React=QStringLiteral("react");
}
struct Permission{QString id,name,about,group;};
inline const QVector<Permission>& catalog(){
    static const QVector<Permission> list{
        {perm::Admin,"Administrator","Every permission below, in every channel. Give it with great care.","Advanced"},
        {perm::Roles,"Manage roles","Create, edit, order and give the roles placed below this one. Only permissions the member holds can be passed on.","Community"},
        {perm::Channels,"Manage channels","Create, rename, order and delete channels and categories, and choose who may write and who may react in each.","Community"},
        {perm::Ban,"Ban members","Ban a member of a lower rank, and delete their messages when banning.","Moderation"},
        {perm::Timeout,"Time out members","Silence a member of a lower rank for a chosen time, 28 days at most.","Moderation"},
        {perm::Messages,"Manage messages","Remove the messages and reactions of members of a lower rank, and the profile picture of members up to the same rank.","Moderation"},
        {perm::Pin,"Pin messages","Pin and unpin messages in a channel.","Moderation"},
    };
    return list;
}
inline bool knownPermission(const QString& id){for(const auto& p:catalog())if(p.id==id)return true;return false;}
// The three ready-made profiles.
inline QStringList administratorPermissions(){return {perm::Admin};}
inline QStringList moderatorPermissions(){return {perm::Ban,perm::Timeout,perm::Messages,perm::Pin};}
inline QStringList memberPermissions(){return {};}   // a normal user reads, writes where the channel lets them, removes their own messages

struct Role{
    QString id,name,color;int position{};QStringList perms;bool hoist{};
    bool operator==(const Role&)const=default;
};
struct Rule{QStringList allow,deny;bool operator==(const Rule&)const=default;};
struct Room{
    QString id,name,topic,category;int position{};bool feed{};
    QMap<QString,Rule> rules;   // per role: who may write here ("send") and who may react here ("react")
    qint64 rulesSince{};        // who writes here: applies to messages written from then on
    qint64 reactSince{};        // who reacts here: applies to reactions made from then on (changing one rule leaves the past of the other as it was)
    bool operator==(const Room&)const=default;
};
struct Category{QString id,name;int position{};bool operator==(const Category&)const=default;};
struct Sanction{qint64 since{},until{};QString reason,by;};
struct LogLine{qint64 time{};QString author,text;bool applied{};QString event;
    QString message;   // for a message removed or put back: which one, so that the log can offer to take the removal back
};
// One signed decision as it travelled: its author is the key that signed it.
struct Event{
    QString id,author;qint64 time{};QJsonArray ops;
    QString snapId;int snapParts{},snapIndex{};qint64 snapAt{};   // part of an owner's full picture, when snapParts>0
};
// The last word on one thing (a role, a grant, a channel...): what was decided, by whom, when.
struct Reg{qint64 time{};QString event;int index{};QString writer;QJsonObject op;bool present{};};

inline bool idText(const QString& value){
    if(value.isEmpty()||value.size()>32)return false;
    for(int i=0;i<value.size();++i){const auto c=value[i].unicode();
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||(i>0&&(c=='-'||c=='_'))))return false;}
    return true;
}
inline bool memberText(const QString& value){
    if(value.size()!=44||!value.startsWith(QLatin1String("0014")))return false;
    for(const auto c:value){const auto n=c.unicode();if(!((n>='0'&&n<='9')||(n>='a'&&n<='f')))return false;}
    return true;
}
inline bool messageText(const QString& value){
    if(value.size()!=64)return false;
    for(const auto c:value){const auto n=c.unicode();if(!((n>='0'&&n<='9')||(n>='a'&&n<='f')))return false;}
    return true;
}
// A name people read: no control or invisible character, no line break, nothing but spaces refused.
inline bool nameText(const QString& value,int limit,bool mayBeEmpty=false){
    if(value.size()>limit||(value.trimmed().isEmpty()&&!(mayBeEmpty&&value.isEmpty()))||value!=value.trimmed())return false;
    for(const auto c:value)if(c.isNull()||c.category()==QChar::Other_Control||c.category()==QChar::Other_Format
        ||c.category()==QChar::Separator_Line||c.category()==QChar::Separator_Paragraph||c.category()==QChar::Other_PrivateUse)return false;
    return true;
}
inline bool colorText(const QString& value){
    if(value.isEmpty())return true;
    if(value.size()!=7||value[0]!='#')return false;
    for(int i=1;i<7;++i){const auto n=value[i].unicode();if(!((n>='0'&&n<='9')||(n>='a'&&n<='f')))return false;}
    return true;
}
inline bool wholeNumber(const QJsonValue& value,qint64 low,qint64 high){
    if(!value.isDouble())return false;const auto d=value.toDouble();
    return d>=double(low)&&d<=double(high)&&double(qint64(d))==d;
}
inline std::optional<QStringList> permissionList(const QJsonValue& value,const QStringList& allowed={}){
    if(!value.isArray()||value.toArray().size()>catalog().size())return {};
    QStringList out;
    for(const auto item:value.toArray()){const auto id=item.toString();
        if(!item.isString()||out.contains(id)||(allowed.isEmpty()?!knownPermission(id):!allowed.contains(id)))return {};   // a channel rule knows its own verbs
        out<<id;}
    out.sort();return out;
}

// ---- The decisions, as they are written. One builder per decision; opError() accepts nothing else. ----
namespace ops {
inline QJsonObject role(const Role& r){
    auto perms=r.perms;perms.sort();
    return {{"t","role"},{"id",r.id},{"name",r.name},{"color",r.color},{"pos",r.position},{"perms",QJsonArray::fromStringList(perms)},{"hoist",r.hoist}};
}
inline QJsonObject removeRole(const QString& id){return {{"t","role-"},{"id",id}};}
inline QJsonObject grant(const QString& member,const QString& role){return {{"t","grant"},{"m",member},{"r",role}};}
inline QJsonObject revoke(const QString& member,const QString& role){return {{"t","grant-"},{"m",member},{"r",role}};}
inline QJsonObject room(const Room& r){
    QJsonObject rules;
    for(auto it=r.rules.cbegin();it!=r.rules.cend();++it){auto allow=it->allow,deny=it->deny;allow.sort();deny.sort();
        if(!allow.isEmpty()||!deny.isEmpty())rules.insert(it.key(),QJsonObject{{"a",QJsonArray::fromStringList(allow)},{"d",QJsonArray::fromStringList(deny)}});}
    return {{"t","room"},{"id",r.id},{"name",r.name},{"topic",r.topic},{"cat",r.category},{"pos",r.position},{"rules",rules},{"rs",double(r.rulesSince)},{"rr",double(r.reactSince)}};
}
inline QJsonObject removeRoom(const QString& id){return {{"t","room-"},{"id",id}};}
inline QJsonObject category(const Category& c){return {{"t","cat"},{"id",c.id},{"name",c.name},{"pos",c.position}};}
inline QJsonObject removeCategory(const QString& id){return {{"t","cat-"},{"id",id}};}
inline QJsonObject ban(const QString& member,const QString& reason,qint64 since){return {{"t","ban"},{"m",member},{"why",reason},{"from",double(since)}};}
inline QJsonObject timeout(const QString& member,qint64 since,qint64 until){return {{"t","mute"},{"m",member},{"from",double(since)},{"until",double(until)}};}
inline QJsonObject lift(const QString& member,bool ban){return {{"t","free"},{"m",member},{"what",ban?"ban":"mute"}};}
// A time during which a member was silenced (a ban since lifted, a timeout over or ended early): what they wrote then
// stays hidden. Horizon writes it by itself, in an owner's picture and when a right is taken away.
inline QJsonObject past(const QString& member,qint64 since,qint64 until){return {{"t","past"},{"m",member},{"from",double(since)},{"until",double(until)}};}
// Everything a member wrote up to `until` is removed, and stays removed when a ban is lifted (the box ticked when
// banning, as in Discord); restore() takes that back.
inline QJsonObject wipe(const QString& member,qint64 until){return {{"t","wipe"},{"m",member},{"until",double(until)}};}
inline QJsonObject restore(const QString& member){return {{"t","wipe-"},{"m",member}};}
inline QJsonObject removeMessage(const QString& id){return {{"t","del"},{"id",id}};}
// Taking one's own removal back: the message shows again unless someone else removed it too.
inline QJsonObject restoreMessage(const QString& id){return {{"t","del-"},{"id",id}};}
// In an owner's picture only: the removal as it was asked, with the names of those who asked.
inline QJsonObject removedMessage(const QString& id,QStringList by,const QHash<QString,int>& from={}){by.sort();
    QJsonArray heights;for(const auto& who:by)heights.append(from.value(who,-1));
    return {{"t","del"},{"id",id},{"by",QJsonArray::fromStringList(by)},{"h",heights}};}
// A member's profile picture is taken down: the one published until `until`; a later one shows again.
inline QJsonObject removeFace(const QString& member,qint64 until){return {{"t","noface"},{"m",member},{"until",double(until)}};}
inline QJsonObject allowFace(const QString& member){return {{"t","noface-"},{"m",member}};}
// A member's reaction under a message is taken down: the one they made until `until`. They may react again.
inline QJsonObject removeReaction(const QString& message,const QString& member,const QString& emoji,qint64 until){
    return {{"t","noreact"},{"id",message},{"m",member},{"e",emoji},{"until",double(until)}};}
// An owner who renewed their chat code says which code was theirs, and until when: what that code decided until then
// counts under the new one; after, nothing. "until" is the moment the old code stopped being trusted: the renewal,
// or earlier if a copy of it was stolen before.
// Two owners out of three set the third aside: each signs this about the owner, named by a code that never changes
// (the miner's own, where owners are miners). What that owner signs from `from` on counts for nothing.
inline QJsonObject oust(const QString& owner,qint64 from){return {{"t","oust"},{"m",owner},{"from",double(from)}};}
inline QJsonObject unoust(const QString& owner){return {{"t","oust-"},{"m",owner}};}
// One person, several computers, each with its own chat code. A code says that another one is the same person, and the
// two are shown as one only while each says it of the other: a name, or one side alone, links nothing. It gives no
// right to anybody. Either side takes it back alone.
inline QJsonObject same(const QString& other){return {{"t","same"},{"m",other}};}
inline QJsonObject notSame(const QString& other){return {{"t","same-"},{"m",other}};}
inline QJsonObject heir(const QString& old,qint64 until){return {{"t","heir"},{"old",old},{"until",double(until)}};}
inline QJsonObject pin(const QString& room,const QString& id,bool on=true){return {{"t",on?"pin":"pin-"},{"c",room},{"id",id}};}
}
// Empty when the decision is well formed. Rights are judged elsewhere (refusal()).
inline QString opError(const QJsonObject& op){
    const auto type=op.value("t").toString();
    const auto fields=[&](std::initializer_list<const char*> names){
        if(op.size()!=int(names.size()))return false;
        for(const auto* name:names)if(!op.contains(QLatin1String(name)))return false;
        return true;};
    const qint64 maxTime=9007199254740991LL;
    if(type=="role"){
        if(!fields({"t","id","name","color","pos","perms","hoist"})||!op["id"].isString()||!idText(op["id"].toString())||!op["name"].isString()
            ||!nameText(op["name"].toString(),32)||!op["color"].isString()||!colorText(op["color"].toString())
            ||!wholeNumber(op["pos"],0,MaxPosition)||!permissionList(op["perms"])||!op["hoist"].isBool())return "Invalid role.";
        if((op["id"].toString()=="everyone")!=(op["pos"].toInt()==0))return "Only the role of everyone stands at the bottom.";
        return {};
    }
    if(type=="role-")return fields({"t","id"})&&op["id"].isString()&&idText(op["id"].toString())?QString{}:"Invalid role.";
    if(type=="grant"||type=="grant-")
        return fields({"t","m","r"})&&op["m"].isString()&&memberText(op["m"].toString())&&op["r"].isString()&&idText(op["r"].toString())
            &&op["r"].toString()!="everyone"?QString{}:"Invalid role assignment.";
    if(type=="room"){
        if(!(fields({"t","id","name","topic","cat","pos","rules","rs"})||fields({"t","id","name","topic","cat","pos","rules","rs","rr"}))||(op.contains("rr")&&!wholeNumber(op["rr"],0,maxTime))||!op["id"].isString()||!idText(op["id"].toString())||!op["name"].isString()
            ||!nameText(op["name"].toString(),32)||!op["topic"].isString()||!nameText(op["topic"].toString(),120,true)||!op["cat"].isString()
            ||!(op["cat"].toString().isEmpty()||idText(op["cat"].toString()))||!wholeNumber(op["pos"],0,MaxPosition)
            ||!wholeNumber(op["rs"],0,maxTime)||!op["rules"].isObject()||op["rules"].toObject().size()>MaxRoles)return "Invalid channel.";
        const auto rules=op["rules"].toObject();
        for(auto it=rules.begin();it!=rules.end();++it){const auto rule=it.value().toObject();
            if(!idText(it.key())||!it.value().isObject()||rule.size()!=2)return "Invalid channel rule.";
            const auto allow=permissionList(rule["a"],{perm::Send,perm::React}),deny=permissionList(rule["d"],{perm::Send,perm::React});
            if(!allow||!deny||(allow->isEmpty()&&deny->isEmpty()))return "Invalid channel rule.";
            for(const auto& p:*allow)if(deny->contains(p))return "A channel rule both allows and refuses the same thing.";}
        return {};
    }
    if(type=="room-")return fields({"t","id"})&&op["id"].isString()&&idText(op["id"].toString())?QString{}:"Invalid channel.";
    if(type=="cat")return fields({"t","id","name","pos"})&&op["id"].isString()&&idText(op["id"].toString())&&op["name"].isString()
        &&nameText(op["name"].toString(),32)&&wholeNumber(op["pos"],0,MaxPosition)?QString{}:"Invalid category.";
    if(type=="cat-")return fields({"t","id"})&&op["id"].isString()&&idText(op["id"].toString())?QString{}:"Invalid category.";
    if(type=="ban")return fields({"t","m","why","from"})&&op["m"].isString()&&memberText(op["m"].toString())&&op["why"].isString()
        &&nameText(op["why"].toString(),120,true)&&wholeNumber(op["from"],0,maxTime)?QString{}:"Invalid ban.";
    if(type=="mute")return fields({"t","m","from","until"})&&op["m"].isString()&&memberText(op["m"].toString())&&wholeNumber(op["from"],0,maxTime)
        &&wholeNumber(op["until"],1,maxTime)&&op["until"].toDouble()>op["from"].toDouble()
        &&op["until"].toDouble()-op["from"].toDouble()<=double(MaxTimeoutMs)?QString{}:"Invalid timeout.";
    if(type=="free")return fields({"t","m","what"})&&op["m"].isString()&&memberText(op["m"].toString())
        &&(op["what"].toString()=="ban"||op["what"].toString()=="mute")?QString{}:"Invalid sanction lift.";
    if(type=="past")return fields({"t","m","from","until"})&&op["m"].isString()&&memberText(op["m"].toString())&&wholeNumber(op["from"],0,maxTime)
        &&wholeNumber(op["until"],1,maxTime)&&op["until"].toDouble()>op["from"].toDouble()?QString{}:"Invalid past sanction.";
    if(type=="wipe")return fields({"t","m","until"})&&op["m"].isString()&&memberText(op["m"].toString())&&wholeNumber(op["until"],1,maxTime)?QString{}:"Invalid removal of a member's messages.";
    if(type=="wipe-")return fields({"t","m"})&&op["m"].isString()&&memberText(op["m"].toString())?QString{}:"Invalid removal of a member's messages.";
    if(type=="del-")return fields({"t","id"})&&op["id"].isString()&&messageText(op["id"].toString())?QString{}:"Invalid message removal.";
    if(type=="del"){
        if(!op["id"].isString()||!messageText(op["id"].toString()))return "Invalid message removal.";
        if(fields({"t","id"}))return {};
        if(!(fields({"t","id","by"})||fields({"t","id","by","h"}))||!op["by"].isArray()||(op.contains("h")&&!op["h"].isArray()))return "Invalid message removal.";
        const auto by=op["by"].toArray();QString last;
        if(op.contains("h")){const auto heights=op["h"].toArray();if(heights.size()!=by.size())return "Invalid message removal.";
            for(const auto height:heights)if(!wholeNumber(height,-1,Top))return "Invalid message removal.";}
        if(by.isEmpty()||by.size()>2*MaxRemovalWriters)return "Invalid message removal.";
        for(const auto who:by){if(!who.isString()||!memberText(who.toString())||who.toString()<=last)return "Invalid message removal.";last=who.toString();}
        return {};
    }
    if(type=="noface")return fields({"t","m","until"})&&op["m"].isString()&&memberText(op["m"].toString())&&wholeNumber(op["until"],1,maxTime)?QString{}:"Invalid removal of a profile picture.";
    if(type=="noface-")return fields({"t","m"})&&op["m"].isString()&&memberText(op["m"].toString())?QString{}:"Invalid removal of a profile picture.";
    if(type=="noreact"){
        if(!fields({"t","id","m","e","until"})||!op["id"].isString()||!messageText(op["id"].toString())||!op["m"].isString()||!memberText(op["m"].toString())
            ||!op["e"].isString()||!wholeNumber(op["until"],1,maxTime))return "Invalid removal of a reaction.";
        const auto emoji=op["e"].toString();if(emoji.isEmpty()||emoji.size()>32)return "Invalid removal of a reaction.";
        for(const auto c:emoji)if(c.unicode()<=0x20||c.unicode()==0x7f||c==QChar('/'))return "Invalid removal of a reaction.";
        return {};
    }
    if(type=="oust")return fields({"t","m","from"})&&op["m"].isString()&&memberText(op["m"].toString())&&wholeNumber(op["from"],1,maxTime)?QString{}:"Invalid vote about an owner.";
    if(type=="oust-")return fields({"t","m"})&&op["m"].isString()&&memberText(op["m"].toString())?QString{}:"Invalid vote about an owner.";
    if(type=="same"||type=="same-")return fields({"t","m"})&&op["m"].isString()&&memberText(op["m"].toString())?QString{}:"Invalid link between two computers.";
    if(type=="heir")return fields({"t","old","until"})&&op["old"].isString()&&memberText(op["old"].toString())&&wholeNumber(op["until"],1,maxTime)?QString{}:"Invalid former identity.";
    if(type=="pin"||type=="pin-")return fields({"t","c","id"})&&op["c"].isString()&&idText(op["c"].toString())&&op["id"].isString()
        &&messageText(op["id"].toString())?QString{}:"Invalid pin.";
    return "Unknown decision.";
}
// The thing a decision speaks about: two decisions with the same key replace one another, the latest wins.
inline QString opKey(const QJsonObject& op,const QString& author){
    auto type=op.value("t").toString();if(type.endsWith('-'))type.chop(1);
    if(type=="role")return "role/"+op["id"].toString();
    if(type=="grant")return "grant/"+op["m"].toString()+"/"+op["r"].toString();
    if(type=="room")return "room/"+op["id"].toString();
    if(type=="cat")return "cat/"+op["id"].toString();
    if(type=="ban")return "ban/"+op["m"].toString();
    if(type=="mute")return "mute/"+op["m"].toString();
    if(type=="free")return op["what"].toString()+"/"+op["m"].toString();
    if(type=="past")return "past/"+op["m"].toString()+"/"+QString::number(qint64(op["from"].toDouble()));
    if(type=="wipe")return "wipe/"+op["m"].toString();
    if(type=="del")return "del/"+op["id"].toString()+"/"+author;
    if(type=="pin")return "pin/"+op["c"].toString()+"/"+op["id"].toString();
    if(type=="heir")return "heir/"+op["old"].toString();
    if(type=="oust")return "oust/"+op["m"].toString()+"/"+author;
    if(type=="noface")return "noface/"+op["m"].toString();
    if(type=="noreact")return "noreact/"+op["id"].toString()+"/"+op["m"].toString()+"/"+op["e"].toString();
    return {};
}

// ---- On the wire: the text of an ordinary chat message, posted in channelId(). ----
inline QString encode(const QJsonArray& ops,const QString& snapId={},int snapParts=0,int snapIndex=0,qint64 snapAt=0){
    QJsonObject body{{"v",1},{"ops",ops}};
    if(snapParts>0)body.insert("snap",QJsonObject{{"id",snapId},{"n",snapParts},{"i",snapIndex},{"at",double(snapAt)}});
    return QStringLiteral("PGN-GOV/1\n")+QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
}
// What this version reads of a decision written by a later one: the fields it knows, without the permissions and the
// channel verbs it does not know. Nothing when the kind of decision itself is unknown: that decision alone is then
// left aside, never the others signed with it.
inline std::optional<QJsonObject> readable(const QJsonObject& op){
    static const QHash<QString,QStringList> known{
        {"role",{"id","name","color","pos","perms","hoist"}},{"role-",{"id"}},{"grant",{"m","r"}},{"grant-",{"m","r"}},
        {"room",{"id","name","topic","cat","pos","rules","rs","rr"}},{"room-",{"id"}},{"cat",{"id","name","pos"}},{"cat-",{"id"}},
        {"ban",{"m","why","from"}},{"mute",{"m","from","until"}},{"free",{"m","what"}},{"past",{"m","from","until"}},
        {"wipe",{"m","until"}},{"wipe-",{"m"}},{"del",{"id","by","h"}},{"del-",{"id"}},{"noface",{"m","until"}},{"noface-",{"m"}},
        {"noreact",{"id","m","e","until"}},{"oust",{"m","from"}},{"oust-",{"m"}},{"same",{"m"}},{"same-",{"m"}},{"heir",{"old","until"}},{"pin",{"c","id"}},{"pin-",{"c","id"}}};
    const auto type=op.value("t").toString();const auto fields=known.constFind(type);if(fields==known.cend())return {};
    QJsonObject out{{"t",type}};for(const auto& name:*fields)if(op.contains(name))out.insert(name,op.value(name));
    if(type=="role"&&out.value("perms").isArray()){
        QJsonArray perms;for(const auto p:out.value("perms").toArray())if(!p.isString()||knownPermission(p.toString()))perms.append(p);
        out.insert("perms",perms);}
    if(type=="room"&&out.value("rules").isObject()){
        QJsonObject rules;const auto given=out.value("rules").toObject();
        for(auto it=given.begin();it!=given.end();++it){
            const auto rule=it.value().toObject();
            if(!it.value().isObject()||!rule.value("a").isArray()||!rule.value("d").isArray()){rules.insert(it.key(),it.value());continue;}   // badly written: refused as a whole, as before
            QJsonObject kept;
            for(const auto& side:{QStringLiteral("a"),QStringLiteral("d")}){
                QJsonArray verbs;for(const auto v:rule.value(side).toArray())if(!v.isString()||v.toString()==perm::Send||v.toString()==perm::React)verbs.append(v);
                kept.insert(side,verbs);}
            const bool unknownOnly=kept.value("a").toArray().isEmpty()&&kept.value("d").toArray().isEmpty()&&(!rule.value("a").toArray().isEmpty()||!rule.value("d").toArray().isEmpty());
            if(!unknownOnly)rules.insert(it.key(),kept);}   // a rule made only of verbs this version does not know says nothing here
        out.insert("rules",rules);}
    return out;
}
// The decisions a signed text holds, as far as this version reads them. A decision of an unknown kind, or badly
// written, is left aside alone; an unknown field, permission or channel verb is ignored and the rest of the decision
// counts. Nothing when the text is not a set of decisions at all, or holds none that this version reads.
inline std::optional<Event> decode(const QString& id,const QString& author,qint64 time,const QString& text){
    const QString head=QStringLiteral("PGN-GOV/1\n");
    if(!messageText(id)||!memberText(author)||time<=0||text.size()>4000||!text.startsWith(head))return {};
    const auto bytes=text.mid(head.size()).toUtf8();QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes,&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject()||document.toJson(QJsonDocument::Compact)!=bytes)return {};
    const auto body=document.object();
    if(body.value("v").toInt()!=1||!body.value("ops").isArray())return {};
    const auto given=body.value("ops").toArray();
    if(given.isEmpty()||given.size()>MaxOps)return {};
    Event event{id,author,time,{}};
    for(const auto value:given){
        if(!value.isObject())return {};
        const auto op=readable(value.toObject());if(op&&opError(*op).isEmpty())event.ops.append(*op);}
    if(event.ops.isEmpty()&&!body.contains("snap"))return {};   // a part of a picture counts as a part even when nothing in it is read here
    if(body.contains("snap")){
        const auto snap=body.value("snap").toObject();
        if(snap.size()!=4||!snap["id"].isString()||!idText(snap["id"].toString())||!wholeNumber(snap["n"],1,MaxSnapshotParts)
            ||!wholeNumber(snap["i"],0,MaxSnapshotParts-1)||snap["i"].toInt()>=snap["n"].toInt()||!wholeNumber(snap["at"],1,9007199254740991LL)
            ||qint64(snap["at"].toDouble())>time)return {};
        event.snapId=snap["id"].toString();event.snapParts=snap["n"].toInt();event.snapIndex=snap["i"].toInt();event.snapAt=qint64(snap["at"].toDouble());
    }
    return event;
}

// ---- The state every Horizon computes. ----
struct State {
    QSet<QString> owners;
    QHash<QString,qint64> faceless;                // member -> their profile picture published until then is taken down
    // message, member and emoji -> the reaction made until then is taken down
    QHash<QString,qint64> reactless;
    static QString reactionKey(const QString& message,const QString& member,const QString& emoji){return message+QChar('/')+member+QChar('/')+emoji;}
    bool reactionRemoved(const QString& message,const QString& member,const QString& emoji,qint64 made)const{
        const auto down=reactless.constFind(reactionKey(message,member,emoji));return down!=reactless.cend()&&made<=*down;}
    // Is this member's profile picture shown? Not a banned member's, nor one a moderator took down: every Horizon
    // then deletes it from its disk as well.
    bool faceShown(const QString& member,qint64 published)const{
        if(bans.contains(member))return false;
        const auto down=faceless.constFind(member);return down==faceless.cend()||published>*down;}
    // Owners: who each code speaks for, and who was set aside by two of the others.
    struct Ousted{qint64 from{},at{};QStringList voters;QString heir;bool operator==(const Ousted&)const=default;};
    struct Vote{QString voter,by,target,event;qint64 from{},time{};bool standing{true};bool operator==(const Vote&)const=default;};   // voter and target: owners; by: the code that signed
    QHash<QString,QString> ownerCodes;             // every code named as an owner's, set aside or not -> its owner
    QSet<QString> ownerNames;                      // the owners, by the name that never changes
    QHash<QString,Ousted> ousted;                  // owner -> set aside from when, by whom
    QVector<Vote> votes;                           // the votes standing now
    // The latest word of each owner about each other owner, a withdrawn vote included. The signed messages that carry
    // them are kept for ever by every Horizon: an older vote received again then never counts.
    QVector<Vote> words;
    // member -> the times they were silenced before (a ban since lifted, a timeout over or ended). What they wrote
    // then stays hidden: lifting a sanction lets the member write again, it does not show what the sanction hid.
    QHash<QString,QVector<Sanction>> past;
    // message -> who asked to remove it -> the height their permission acted from on that day (rule B).
    QHash<QString,QHash<QString,int>> askedFrom;
    // What each code says of another one: "the same person as I am". The latest word of each, a withdrawn one included.
    struct Link{QString by,other,event;qint64 time{};bool standing{true};bool operator==(const Link&)const=default;};
    QVector<Link> links;
    QHash<QString,QStringList> together;           // code -> the codes that are the same person, each side having said so
    const Link* link(const QString& by,const QString& other)const{for(const auto& word:links)if(word.by==by&&word.other==other)return &word;return nullptr;}
    // How many removals each member without the right holds, and how many messages only such members asked to remove.
    QHash<QString,int> weakAsked;int weakDeletions{};
    bool strongRemoval(const QString& message)const{const auto from=askedFrom.constFind(message);if(from==askedFrom.cend())return false;for(const int height:*from)if(height>0)return true;return false;}
    void lessWeak(const QString& who){const auto it=weakAsked.find(who);if(it!=weakAsked.end()&&--*it<=0)weakAsked.erase(it);}
    void remember(const QString& member,qint64 since,qint64 until){
        if(until<=since||(!past.contains(member)&&past.size()>=MaxPastMembers))return;
        auto& list=past[member];list.append({since,until,{},{}});
        std::sort(list.begin(),list.end(),[](const Sanction& a,const Sanction& b){return a.since!=b.since?a.since<b.since:a.until<b.until;});
        for(int i=0;i+1<list.size();){if(list[i+1].since<=list[i].until){list[i].until=qMax(list[i].until,list[i+1].until);list.removeAt(i+1);}else ++i;}
        // More than a member keeps: the oldest leaves. Nothing written between two sanctions is ever hidden for it.
        while(list.size()>MaxPastSpans)list.removeFirst();
    }
    bool silencedAt(const QString& member,qint64 at)const{
        if(owner(member))return false;const auto it=past.constFind(member);if(it==past.cend())return false;
        for(const auto& span:*it)if(at>=span.since&&at<span.until)return true;
        return false;}
    QString ownerOf(const QString& code)const{return ownerCodes.value(code);}
    struct Former{qint64 until{};QString heir;bool operator==(const Former&)const=default;};
    QHash<QString,Former> formers;                 // an owner's former code -> until when it counted, and whose it was
    QHash<QString,Sanction> wipes;                 // member -> everything written up to `until` is removed
    // What was deleted, as it was, so that a slip can be taken back (not carried by an owner's picture).
    QMap<QString,Role> removedRoles;QMap<QString,Room> removedRooms;
    QMap<QString,Role> roles;
    QMap<QString,QSet<QString>> grants;                 // member -> roles
    QMap<QString,Room> rooms;
    QMap<QString,Category> categories;
    QMap<QString,Sanction> bans,mutes;
    QHash<QString,QStringList> deletions;               // message -> who asked to remove it
    QMap<QString,QStringList> pins;                     // channel -> messages
    QHash<QString,QHash<QString,int>> levels;           // member -> permission -> the height it acts from
    QMap<QString,Reg> regs;
    QVector<LogLine> log;
    qint64 latest{},snapshotAt{};QString snapshotId;int events{};
    // An owner's picture later than the one in force has reached this Horizon in part only: decisions may be missing
    // here until its other parts arrive. The interface says so.
    bool incomplete{};

    bool owner(const QString& member)const{return owners.contains(member);}
    bool banned(const QString& member)const{return !owner(member)&&bans.contains(member);}
    // Written while banned: from the moment the ban says. What was written before stays, unless it was wiped.
    bool bannedAt(const QString& member,qint64 created)const{const auto it=bans.constFind(member);return it!=bans.cend()&&!owner(member)&&created>=it->since;}
    bool wiped(const QString& member,qint64 created)const{const auto it=wipes.constFind(member);return it!=wipes.cend()&&!owner(member)&&created<=it->until;}
    bool muted(const QString& member,qint64 at)const{
        if(owner(member))return false;const auto it=mutes.constFind(member);
        return it!=mutes.cend()&&at>=it->since&&at<it->until;}
    int newsRank(const QString& member)const{
        if(owner(member))return 3;
        if(banned(member))return 0;
        const auto held=grants.value(member);
        const auto admin=roles.constFind(QStringLiteral("administrator"));
        if(held.contains(QStringLiteral("administrator"))&&admin!=roles.cend()&&admin->perms.contains(perm::Admin))return 2;
        const auto mod=roles.constFind(QStringLiteral("moderator"));
        return held.contains(QStringLiteral("moderator"))&&mod!=roles.cend()&&mod->perms.contains(perm::Messages)?1:0;
    }
    struct NewsRank {qint64 at{};int rank{};};
    QHash<QString,QVector<NewsRank>> newsRanks;
    QHash<QString,QVector<Sanction>> newsOwnerGaps;
    // The height of a member: the position of the highest role held. It protects against those placed lower.
    int rank(const QString& member)const{
        if(owner(member))return Top;int best=0;
        for(const auto& id:grants.value(member)){const auto it=roles.constFind(id);if(it!=roles.cend())best=qMax(best,it->position);}
        return best;}
    bool everyoneHas(const QString& permission)const{
        const auto it=roles.constFind(QStringLiteral("everyone"));
        return it!=roles.cend()&&(it->perms.contains(permission)||it->perms.contains(perm::Admin));}
    // Rule C (24 Dec 2026): a decision that fell because its author lost the right never comes back, even when the
    // right is given again: it stands by the LOWEST height its author held from the day it was signed to the end.
    // dips: each change of the height a member holds for a permission, in order, while the decisions are read;
    // steadyFrom: the same list from the reading before, known while this one judges; clock: the date being read.
    struct Dip{qint64 time{};int height{};int decision{-1};};   // decision: which one, by its place in the reading
    using Dips=QHash<QString,QHash<QString,QVector<Dip>>>;   // member -> permission -> the changes, in order
    Dips dips,steadyFrom;qint64 clock{std::numeric_limits<qint64>::max()};
    int steady(const QString& member,const QString& permission)const{
        if(steadyFrom.isEmpty())return Top;
        const auto mine=steadyFrom.constFind(member);if(mine==steadyFrom.cend())return Top;
        const auto list=mine->constFind(permission);if(list==mine->cend())return Top;
        int low=Top;for(int i=int(list->size())-1;i>=0&&(*list)[i].time>=clock;--i)low=qMin(low,(*list)[i].height);
        return low;}
    // The height a permission acts from in the roles this member holds at this very moment, -1 without it.
    int heldNow(const QString& member,const QString& permission)const{
        int best=-1;const auto held=grants.constFind(member);if(held==grants.cend())return best;
        for(const auto& id:*held){const auto it=roles.constFind(id);
            if(it!=roles.cend()&&(it->perms.contains(permission)||it->perms.contains(perm::Admin)))best=qMax(best,it->position);}
        return best;}
    // The height a permission acts from for this member, -1 without it: the lower of what they hold at this moment
    // (while the decisions are read in order: on the day of the decision, rule B) and what they still hold at the
    // end (`levels`, rule A).
    int level(const QString& member,const QString& permission)const{
        if(owner(member))return Top;
        if(bans.contains(member))return -1;
        int best=everyoneHas(permission)?0:-1;
        const auto it=levels.constFind(member);
        if(it!=levels.cend()){const int last=qMax(it->value(permission,-1),it->value(perm::Admin,-1));
            if(last>best)best=qMax(best,qMin(qMin(heldNow(member,permission),steady(member,permission)),last));}
        return best;}
    bool has(const QString& member,const QString& permission)const{return level(member,permission)>=0;}
    // The roles a member shows, highest first.
    QVector<Role> rolesOf(const QString& member)const{
        QVector<Role> out;for(const auto& id:grants.value(member)){const auto it=roles.constFind(id);if(it!=roles.cend())out<<*it;}
        std::sort(out.begin(),out.end(),[](const Role& a,const Role& b){return a.position!=b.position?a.position>b.position:a.id<b.id;});return out;}
    QString color(const QString& member)const{for(const auto& role:rolesOf(member))if(!role.color.isEmpty())return role.color;return {};}
    // The colour a name is written in: that of the highest coloured role; gold for an owner without one.
    QString nameColor(const QString& member)const{const auto held=color(member);return held.isEmpty()&&owner(member)?QStringLiteral("#ffd700"):held;}
    std::optional<Role> hoisted(const QString& member)const{for(const auto& role:rolesOf(member))if(role.hoist)return role;return {};}
    QVector<Role> orderedRoles()const{
        QVector<Role> out;for(const auto& role:roles)out<<role;
        std::sort(out.begin(),out.end(),[](const Role& a,const Role& b){return a.position!=b.position?a.position>b.position:a.id<b.id;});return out;}
    QVector<Category> orderedCategories()const{
        QVector<Category> out;for(const auto& c:categories)out<<c;
        std::sort(out.begin(),out.end(),[](const Category& a,const Category& b){return a.position!=b.position?a.position<b.position:a.id<b.id;});return out;}
    // The rail: the channels without a category first, then each category in order.
    QVector<Room> directory()const{
        QVector<Room> out;const auto byPlace=[](const Room& a,const Room& b){return a.position!=b.position?a.position<b.position:a.id<b.id;};
        QVector<Room> plain;for(const auto& room:rooms)if(room.category.isEmpty()||!categories.contains(room.category))plain<<room;
        std::sort(plain.begin(),plain.end(),byPlace);for(auto room:plain){room.category.clear();out<<room;}
        for(const auto& category:orderedCategories()){QVector<Room> inside;for(const auto& room:rooms)if(room.category==category.id)inside<<room;
            std::sort(inside.begin(),inside.end(),byPlace);out+=inside;}
        return out;}
    // May this member write in this channel, sanctions aside? Yes unless the channel's rules say otherwise: the
    // rule of everyone first, then the rules of the member's roles, where an allowance wins over a refusal.
    bool allowedIn(const QString& member,const QString& roomId,const QString& permission)const{
        const auto room=rooms.constFind(roomId);if(room==rooms.cend()||room->feed)return false;
        if(owner(member))return true;
        const auto held=grants.value(member);bool allowed=true;
        for(const auto& id:held){const auto it=roles.constFind(id);if(it!=roles.cend()&&it->perms.contains(perm::Admin))return true;}
        const auto everyone=room->rules.constFind(QStringLiteral("everyone"));
        if(everyone!=room->rules.cend()){if(everyone->deny.contains(permission))allowed=false;if(everyone->allow.contains(permission))allowed=true;}
        bool roleAllow=false,roleDeny=false;
        for(const auto& id:held){if(!roles.contains(id))continue;const auto rule=room->rules.constFind(id);if(rule==room->rules.cend())continue;
            roleAllow|=rule->allow.contains(permission);roleDeny|=rule->deny.contains(permission);}
        if(roleDeny)allowed=false;
        if(roleAllow)allowed=true;
        return allowed;}
    // Why this member cannot write here now; empty when they can.
    QString sendRefusal(const QString& member,const QString& roomId,qint64 now)const{
        const auto room=rooms.constFind(roomId);
        if(room==rooms.cend())return "This channel no longer exists.";
        if(room->feed)return "Only the chain writes in this channel.";
        if(banned(member))return "You are banned from the chat.";
        if(muted(member,now))return "You are timed out until "+ui::localDateText(mutes.value(member).until/1000)+".";
        if(!allowedIn(member,roomId,perm::Send))return "Your roles do not let you write in this channel.";
        return {};}
    // Why this member cannot react here now; empty when they can.
    QString reactRefusal(const QString& member,const QString& roomId,qint64 now)const{
        const auto room=rooms.constFind(roomId);
        if(room==rooms.cend())return "This channel no longer exists.";
        if(room->feed)return "Only the chain writes in this channel.";
        if(banned(member))return "You are banned from the chat.";
        if(muted(member,now))return "You are timed out until "+ui::localDateText(mutes.value(member).until/1000)+".";
        if(!allowedIn(member,roomId,perm::React))return "Your roles do not let you react in this channel.";
        return {};}
    // Does this reaction count? Every Horizon answers the same from the same decisions: not the reaction of a member
    // who was banned or timed out when they made it, nor of one the channel does not let react, nor one a moderator
    // took down.
    bool reacts(const QString& author,const QString& roomId,qint64 made)const{
        if(owner(author))return true;
        if(wiped(author,made)||bannedAt(author,made)||muted(author,made)||silencedAt(author,made))return false;
        const auto room=rooms.constFind(roomId);
        return !(room!=rooms.cend()&&!room->feed&&made>=room->reactSince&&!room->rules.isEmpty()&&!allowedIn(author,roomId,perm::React));}
    bool removed(const QString& message,const QString& author)const{
        const auto it=deletions.constFind(message);if(it==deletions.cend())return false;
        const auto from=askedFrom.constFind(message);
        for(const auto& writer:*it){
            if(writer==author||owner(writer))return true;
            // Someone above the author, on the day they asked and still today.
            if(!owner(author)&&qMin(level(writer,perm::Messages),from==askedFrom.cend()?-1:from->value(writer,-1))>rank(author))return true;}
        return false;}
    // Is this message shown? Every Horizon answers the same from the same decisions.
    bool shows(const QString& message,const QString& author,const QString& roomId,qint64 created)const{
        if(removed(message,author))return false;
        if(owner(author))return true;
        if(wiped(author,created)||bannedAt(author,created)||muted(author,created)||silencedAt(author,created))return false;
        const auto room=rooms.constFind(roomId);
        if(room!=rooms.cend()&&!room->feed&&created>=room->rulesSince&&!room->rules.isEmpty()&&!allowedIn(author,roomId,perm::Send))return false;
        return true;}
    bool pinned(const QString& roomId,const QString& message)const{return pins.value(roomId).contains(message);}
};

inline Role roleOf(const QJsonObject& op){
    Role r{op["id"].toString(),op["name"].toString(),op["color"].toString(),op["pos"].toInt(),{},op["hoist"].toBool()};
    for(const auto p:op["perms"].toArray())r.perms<<p.toString();return r;
}
inline Room roomOf(const QJsonObject& op){
    Room r{op["id"].toString(),op["name"].toString(),op["topic"].toString(),op["cat"].toString(),op["pos"].toInt()};
    r.rulesSince=qint64(op["rs"].toDouble());r.reactSince=op.contains("rr")?qint64(op["rr"].toDouble()):r.rulesSince;const auto rules=op["rules"].toObject();
    for(auto it=rules.begin();it!=rules.end();++it){Rule rule;const auto o=it.value().toObject();
        for(const auto p:o["a"].toArray())rule.allow<<p.toString();for(const auto p:o["d"].toArray())rule.deny<<p.toString();r.rules.insert(it.key(),rule);}
    return r;
}
// What exists before any decision: the chat as it was, plus the two ready-made roles.
inline State defaults(const QSet<QString>& owners){
    State s;s.owners=owners;
    s.roles.insert("everyone",{"everyone","Everyone",{},0,memberPermissions(),false});
    s.roles.insert("moderator",{"moderator","Moderator","#4db6ac",100,moderatorPermissions(),true});
    s.roles.insert("administrator",{"administrator","Administrator","#e8a33d",200,administratorPermissions(),true});
    int place=0;
    for(const auto& channel:shippedChannels()){
        Room room{channel.id,channel.name,channel.description,{},place++};
        if(!channel.category.isEmpty()){room.category="chain";room.feed=true;}
        s.rooms.insert(room.id,room);}
    s.categories.insert("chain",{"chain","On the chain",0});
    return s;
}
inline QString roleLabel(const State& s,const QString& id){const auto it=s.roles.constFind(id);return it==s.roles.cend()?id:it->name;}
inline QString shortMember(const QString& member){return member.left(8)+QStringLiteral("\u2026")+member.right(6);}

// Empty when `actor` may take this decision in the state `s`; otherwise why not, in words for the reader.
// The same function decides what each Horizon accepts from the network and what the interface offers.
inline QString refusal(const State& s,const QString& actor,const QJsonObject& op,qint64 at){
    const auto type=op.value("t").toString();
    const auto need=[&](const QString& permission,int above,const QString& what)->QString{
        const int level=s.level(actor,permission);
        if(level<0)return "You do not have the permission \""+[&]{for(const auto& p:catalog())if(p.id==permission)return p.name;return permission;}()+"\".";
        if(level<=above)return what;
        return {};};
    if(type=="role"){
        const auto wanted=roleOf(op);const auto existing=s.roles.constFind(wanted.id);
        if(existing==s.roles.cend()&&s.roles.size()>=MaxRoles)return "There are already as many roles as the chat allows.";
        const int height=qMax(wanted.position,existing==s.roles.cend()?0:existing->position);
        if(auto no=need(perm::Roles,height,"This role is not below your own.");!no.isEmpty())return no;
        // A permission is given, or raised with its role, only by someone who holds it from higher still.
        if(!s.owner(actor))for(const auto& p:wanted.perms)if((existing==s.roles.cend()||!existing->perms.contains(p)||wanted.position>existing->position)&&s.level(actor,p)<=wanted.position)
            return "You can only give a permission you hold yourself, to a role below yours.";
        return {};
    }
    if(type=="role-"){
        const auto id=op["id"].toString();const auto existing=s.roles.constFind(id);
        if(id=="everyone")return "The role of everyone cannot be deleted.";
        if(existing==s.roles.cend())return "This role no longer exists.";
        return need(perm::Roles,existing->position,"This role is not below your own.");
    }
    if(type=="grant"||type=="grant-"){
        const auto existing=s.roles.constFind(op["r"].toString());
        if(existing==s.roles.cend())return type=="grant"?QString("This role no longer exists."):need(perm::Roles,0,"This role is not below your own.");
        if(auto no=need(perm::Roles,existing->position,"This role is not below your own.");!no.isEmpty())return no;
        // Giving a role passes on every permission it carries: each must be one the giver holds from above that role,
        // whoever receives it, the giver included. (Taking a role away passes nothing on.)
        if(type=="grant"&&!s.owner(actor))for(const auto& p:existing->perms)if(s.level(actor,p)<=existing->position)
            return "This role carries a permission you do not hold yourself: only someone who holds it can give this role.";
        return {};
    }
    if(type=="room"){
        const auto id=op["id"].toString();
        if(!s.rooms.contains(id)&&s.rooms.size()>=MaxRooms)return "There are already as many channels as the chat allows.";
        if(!op["cat"].toString().isEmpty()&&!s.categories.contains(op["cat"].toString()))return "This category no longer exists.";
        return need(perm::Channels,-1,{});
    }
    if(type=="room-"){
        const auto existing=s.rooms.constFind(op["id"].toString());
        if(existing==s.rooms.cend())return "This channel no longer exists.";
        if(existing->feed)return "The channels written by the chain cannot be deleted.";
        if(existing->id=="global")return "The first channel of the network cannot be deleted; it can be renamed.";
        return need(perm::Channels,-1,{});
    }
    if(type=="cat"){
        if(!s.categories.contains(op["id"].toString())&&s.categories.size()>=MaxCategories)return "There are already as many categories as the chat allows.";
        return need(perm::Channels,-1,{});
    }
    if(type=="cat-")return s.categories.contains(op["id"].toString())?need(perm::Channels,-1,{}):QString("This category no longer exists.");
    if(type=="ban"||type=="mute"||type=="free"||type=="wipe"||type=="wipe-"){
        const auto member=op["m"].toString();const bool ban=type=="ban"||type=="wipe"||type=="wipe-"||(type=="free"&&op["what"].toString()=="ban");
        if(type=="wipe"&&qint64(op["until"].toDouble())>at+60000)return "Messages not written yet cannot be removed.";
        if(member==actor)return "This cannot be done to yourself.";
        if(s.owner(member))return "An owner cannot be sanctioned.";
        if(type=="mute"&&(qint64(op["from"].toDouble())>at+60000||qint64(op["until"].toDouble())<=at))return "This timeout is already over or does not start now.";
        if(type=="ban"&&qint64(op["from"].toDouble())>at+60000)return "This ban does not start now.";
        return need(ban?perm::Ban:perm::Timeout,s.rank(member),"This member is not below you.");
    }
    if(type=="past"){const auto member=op["m"].toString();
        if(member==actor)return "This cannot be done to yourself.";
        if(s.owner(member))return "An owner cannot be sanctioned.";
        if(qint64(op["until"].toDouble())>at+60000)return "A time not yet over cannot be kept as past.";
        // Owners only. Nothing takes a past time back, and it may start at any date: signed by a moderator, it would
        // hide for ever all that a member ever wrote. A sanction itself leaves its time behind without this decision.
        return s.owner(actor)?QString{}:QString("Only an owner keeps a past sanction's time hidden.");}
    // Judged when the message is shown: its author, or someone above its author. Only an owner's picture may say
    // who asked: anyone else speaks for themselves.
    if(type=="del"){
        if(op.contains("by"))return "Only an owner's picture names who removed a message.";
        // Without the right to manage messages one removes one's own messages: a bounded number of them.
        if(!s.owner(actor)&&s.heldNow(actor,perm::Messages)<=0&&!s.deletions.value(op["id"].toString()).contains(actor)&&s.weakAsked.value(actor)>=MaxWeakRemovals)
            return "You removed many messages lately: this one cannot be removed for now.";
        return {};}
    if(type=="del-")return {};
    if(type=="noface"||type=="noface-"){const auto member=op["m"].toString();
        if(member==actor)return "This cannot be done to yourself.";
        if(s.owner(member)&&!s.owner(actor))return "Only an owner removes an owner's picture.";
        if(type=="noface"&&qint64(op["until"].toDouble())>at+60000)return "A picture not published yet cannot be removed.";
        // A picture is no authority: this right reaches those of the same rank too (Alex: equal or lower).
        return need(perm::Messages,s.rank(member)-1,"This member is above you.");}
    if(type=="noreact"){const auto member=op["m"].toString();
        if(member==actor)return "Your own reaction is taken back with a click on it.";
        if(s.owner(member))return "An owner's reaction cannot be removed.";
        if(qint64(op["until"].toDouble())>at+60000)return "A reaction not made yet cannot be removed.";
        if(!s.reactless.contains(State::reactionKey(op["id"].toString(),member,op["e"].toString()))&&s.reactless.size()>=MaxReactionRemovals)return "The chat already keeps as many removed reactions as it can.";
        return need(perm::Messages,s.rank(member),"This member is not below you.");}
    if(type=="oust"||type=="oust-"){const auto target=op["m"].toString();
        if(!s.owner(actor))return "Only an owner votes about an owner.";
        if(!s.ownerNames.contains(target))return "This is not an owner.";
        if(s.ownerOf(actor)==target)return "An owner does not vote about themselves.";
        if(type=="oust"&&qint64(op["from"].toDouble())>at+60000)return "This vote does not start now.";
        return {};}
    if(type=="same"||type=="same-"){const auto other=op["m"].toString();
        if(other==actor)return "This is this computer itself.";
        int named=0;for(const auto& word:s.links)if(word.by==actor&&word.standing&&word.other!=other)++named;
        return type=="same"&&named>=MaxLinks?QString("A profile brings together %1 other computers at most.").arg(MaxLinks):QString{};}
    if(type=="heir")return !s.owner(actor)?QString("Only an owner says which chat identity was theirs."):s.owner(op["old"].toString())?QString("This identity is an owner today."):QString{};
    if(type=="pin"||type=="pin-"){
        if(!s.rooms.contains(op["c"].toString()))return "This channel no longer exists.";
        if(type=="pin"&&s.pins.value(op["c"].toString()).size()>=MaxPins&&!s.pins.value(op["c"].toString()).contains(op["id"].toString()))return "This channel already has as many pins as it can hold.";
        return s.has(actor,perm::Pin)||s.has(actor,perm::Messages)?QString{}:need(perm::Pin,-1,{});
    }
    return "Unknown decision.";
}
// What the log says of a decision.
inline QString describe(const State& s,const QJsonObject& op){
    const auto type=op.value("t").toString();
    if(type=="role")return (s.roles.contains(op["id"].toString())?"edited the role ":"created the role ")+op["name"].toString();
    if(type=="role-")return "deleted the role "+roleLabel(s,op["id"].toString());
    if(type=="grant")return "gave the role "+roleLabel(s,op["r"].toString())+" to "+shortMember(op["m"].toString());
    if(type=="grant-")return "took the role "+roleLabel(s,op["r"].toString())+" from "+shortMember(op["m"].toString());
    if(type=="room")return (s.rooms.contains(op["id"].toString())?"edited the channel #":"created the channel #")+op["name"].toString();
    if(type=="room-")return "deleted the channel #"+s.rooms.value(op["id"].toString()).name;
    if(type=="cat")return (s.categories.contains(op["id"].toString())?"edited the category ":"created the category ")+op["name"].toString();
    if(type=="cat-")return "deleted the category "+s.categories.value(op["id"].toString()).name;
    if(type=="ban")return "banned "+shortMember(op["m"].toString())+(op["why"].toString().isEmpty()?QString{}:" ("+op["why"].toString()+")");
    if(type=="mute")return "timed out "+shortMember(op["m"].toString())+" until "+ui::localDateText(qint64(op["until"].toDouble())/1000);
    if(type=="free")return (op["what"].toString()=="ban"?"lifted the ban of ":"ended the timeout of ")+shortMember(op["m"].toString());
    if(type=="past")return "kept hidden what "+shortMember(op["m"].toString())+" wrote while silenced";
    if(type=="wipe")return "removed the messages of "+shortMember(op["m"].toString());
    if(type=="wipe-")return "restored the messages of "+shortMember(op["m"].toString());
    if(type=="del")return "removed a message";
    if(type=="del-")return "restored a message";
    if(type=="noface")return "removed the profile picture of "+shortMember(op["m"].toString());
    if(type=="noreact")return "removed a reaction of "+shortMember(op["m"].toString());
    if(type=="noface-")return "allowed again the profile picture of "+shortMember(op["m"].toString());
    if(type=="oust")return "voted to set aside the owner "+shortMember(op["m"].toString());
    if(type=="oust-")return "withdrew their vote against the owner "+shortMember(op["m"].toString());
    if(type=="heir")return "took over what the former owner identity "+shortMember(op["old"].toString())+" had decided";
    if(type=="pin")return "pinned a message in #"+s.rooms.value(op["c"].toString()).name;
    if(type=="pin-")return "unpinned a message in #"+s.rooms.value(op["c"].toString()).name;
    return "unknown decision";
}
inline bool isLink(const QJsonObject& op){const auto type=op.value("t").toString();return type=="same"||type=="same-";}
// True when the event says that another code is the same person: read whatever its age, like a vote.
inline bool carriesLink(const Event& event){
    if(event.snapParts>0)return false;
    for(const auto value:event.ops)if(isLink(value.toObject()))return true;
    return false;
}
namespace detail {
// Who is one person on several computers, from what each code signed about the others.
inline void linked(State& s,const QVector<Event>& events){
    QHash<QString,QHash<QString,State::Link>> words;
    for(const auto& event:events){
        if(event.snapParts>0)continue;
        for(const auto value:event.ops){const auto op=value.toObject();
            if(!isLink(op)||!opError(op).isEmpty())continue;
            const auto other=op["m"].toString();if(other==event.author)continue;
            auto& word=words[event.author][other];
            if(!word.event.isEmpty()&&(event.time<word.time||(event.time==word.time&&event.id<=word.event)))continue;   // the latest word wins
            word={event.author,other,event.id,event.time,op.value("t").toString()=="same"};}}
    s.links.clear();s.together.clear();
    for(const auto& said:words){
        auto own=said.values();
        std::sort(own.begin(),own.end(),[](const State::Link& a,const State::Link& b){return a.time!=b.time?a.time>b.time:a.event!=b.event?a.event>b.event:a.other<b.other;});
        if(own.size()>MaxLinkWords)own.resize(MaxLinkWords);
        int standing=0;for(const auto& word:own){if(word.standing&&++standing>MaxLinks)continue;s.links.append(word);}}
    std::sort(s.links.begin(),s.links.end(),[](const State::Link& a,const State::Link& b){return a.by!=b.by?a.by<b.by:a.other<b.other;});
    QSet<QString> said;for(const auto& word:s.links)if(word.standing)said.insert(word.by+word.other);
    for(const auto& word:s.links)if(word.standing&&said.contains(word.other+word.by))s.together[word.by].append(word.other);
}
inline void apply(State& s,const Event& event,int index,const QJsonObject& op){
    const auto type=op.value("t").toString();const auto key=opKey(op,event.author);const bool remove=type.endsWith('-')||type=="free";
    const qint64 decided=s.regs.value(key).time;   // when what this decision replaces was decided
    s.regs.insert(key,{event.time,event.id,index,event.author,op,!remove});
    if(type=="role"){auto role=roleOf(op);if(role.id=="everyone"){role.name="Everyone";role.color.clear();role.hoist=false;}s.roles.insert(role.id,role);s.removedRoles.remove(role.id);}
    else if(type=="role-"){const auto old=s.roles.constFind(op["id"].toString());if(old!=s.roles.cend())s.removedRoles.insert(old->id,*old);s.roles.remove(op["id"].toString());}
    else if(type=="grant")s.grants[op["m"].toString()].insert(op["r"].toString());
    else if(type=="grant-"){auto it=s.grants.find(op["m"].toString());if(it!=s.grants.end()){it->remove(op["r"].toString());if(it->isEmpty())s.grants.erase(it);}}
    else if(type=="room"){auto room=roomOf(op);const auto old=s.rooms.constFind(room.id);room.feed=old!=s.rooms.cend()&&old->feed;if(room.feed)room.rules.clear();s.rooms.insert(room.id,room);s.removedRooms.remove(room.id);}
    else if(type=="room-"){const auto old=s.rooms.constFind(op["id"].toString());if(old!=s.rooms.cend())s.removedRooms.insert(old->id,*old);s.rooms.remove(op["id"].toString());s.pins.remove(op["id"].toString());}
    else if(type=="cat")s.categories.insert(op["id"].toString(),{op["id"].toString(),op["name"].toString(),op["pos"].toInt()});
    else if(type=="cat-")s.categories.remove(op["id"].toString());
    // A sanction that ends or is replaced leaves the time it covered behind it: what the member wrote then stays
    // hidden. Its end is the date of the decision that ends it, never earlier than the sanction itself was decided:
    // a clock running behind cannot make the hidden time empty.
    else if(type=="ban"){
        const auto member=op["m"].toString();Sanction next{qint64(op["from"].toDouble()),0,op["why"].toString(),event.author};
        if(const auto old=s.bans.constFind(member);old!=s.bans.cend())next.since=qMin(next.since,old->since);   // banned again without a lift: from the first day
        s.bans.insert(member,next);}
    else if(type=="mute"){
        const auto member=op["m"].toString();const Sanction next{qint64(op["from"].toDouble()),qint64(op["until"].toDouble()),{},event.author};
        if(const auto old=s.mutes.constFind(member);old!=s.mutes.cend())s.remember(member,old->since,qMin(old->until,next.since));
        s.mutes.insert(member,next);}
    else if(type=="free"){
        const auto member=op["m"].toString();const qint64 end=qMax(event.time,decided);
        if(op["what"].toString()=="ban"){if(const auto old=s.bans.constFind(member);old!=s.bans.cend())s.remember(member,old->since,end);s.bans.remove(member);}
        else{if(const auto old=s.mutes.constFind(member);old!=s.mutes.cend())s.remember(member,old->since,qMin(old->until,end));s.mutes.remove(member);}}
    else if(type=="past")s.remember(op["m"].toString(),qint64(op["from"].toDouble()),qint64(op["until"].toDouble()));
    else if(type=="noface")s.faceless.insert(op["m"].toString(),qint64(op["until"].toDouble()));
    else if(type=="noface-")s.faceless.remove(op["m"].toString());
    else if(type=="noreact"){auto& until=s.reactless[State::reactionKey(op["id"].toString(),op["m"].toString(),op["e"].toString())];until=qMax(until,qint64(op["until"].toDouble()));}
    else if(type=="wipe")s.wipes.insert(op["m"].toString(),{0,qint64(op["until"].toDouble()),{},event.author});
    else if(type=="wipe-")s.wipes.remove(op["m"].toString());
    else if(type=="del-"){
        const auto id=op["id"].toString();const auto it=s.deletions.find(id);
        if(it!=s.deletions.end()&&it->contains(event.author)){
            const bool strong=s.strongRemoval(id);
            if(s.askedFrom.value(id).value(event.author,-1)<=0)s.lessWeak(event.author);
            it->removeAll(event.author);
            if(const auto from=s.askedFrom.find(id);from!=s.askedFrom.end()){from->remove(event.author);if(from->isEmpty())s.askedFrom.erase(from);}
            if(it->isEmpty()){s.deletions.erase(it);if(!strong)--s.weakDeletions;}
            else if(strong&&!s.strongRemoval(id))++s.weakDeletions;}}
    else if(type=="del"){
        const auto id=op["id"].toString();const bool pictured=op.contains("by");
        QStringList asking{event.author};QJsonArray told;
        if(pictured){told=op["h"].toArray();asking.clear();for(const auto who:op["by"].toArray())asking<<who.toString();}
        for(int n=0;n<asking.size();++n){
            const auto& who=asking[n];
            // The height each one asks from (rule B): the one of the day they asked, so that a role received later
            // does not make this removal count. An owner's picture carries that height as it was; read from a picture
            // that does not say it, a removal is worth what its own author may do, nothing against anyone else.
            const int today=s.owner(who)?Top:s.bans.contains(who)?-1:qMax(s.everyoneHas(perm::Messages)?0:-1,qMin(s.heldNow(who,perm::Messages),s.steady(who,perm::Messages)));
            const int height=!pictured?today:n<told.size()?qBound(-1,told[n].toInt(-1),int(Top)):-1;
            const bool strong=height>0;   // a height of 0 removes nobody else's message
            auto entry=s.deletions.find(id);const bool exists=entry!=s.deletions.end(),was=exists&&s.strongRemoval(id);
            if(exists&&entry->contains(who)){
                auto& held=s.askedFrom[id][who];
                if(height>held){if(held<=0&&strong){s.lessWeak(who);if(!was)--s.weakDeletions;}held=height;}
                continue;}
            // Those who may remove other people's messages and those who only remove their own are counted apart:
            // neither the table, nor the names kept for one message, can be filled by members without the right.
            int same=0;if(exists){const auto from=s.askedFrom.constFind(id);for(const auto& writer:*entry)if(((from==s.askedFrom.cend()?-1:from->value(writer,-1))>0)==strong)++same;}
            if(same>=MaxRemovalWriters)continue;
            if(strong){if(!exists&&s.deletions.size()-s.weakDeletions>=MaxDeletions)continue;}
            else if(s.weakAsked.value(who)>=MaxWeakRemovals||(!exists&&s.weakDeletions>=MaxWeakDeletions))continue;
            s.deletions[id]<<who;s.askedFrom[id].insert(who,height);
            if(!strong){++s.weakAsked[who];if(!exists)++s.weakDeletions;}
            else if(exists&&!was)--s.weakDeletions;}}
    else if(type=="pin"){auto& list=s.pins[op["c"].toString()];if(!list.contains(op["id"].toString()))list<<op["id"].toString();}
    else if(type=="pin-"){auto it=s.pins.find(op["c"].toString());if(it!=s.pins.end()){it->removeAll(op["id"].toString());if(it->isEmpty())s.pins.erase(it);}}
}
// One pass over the decisions in order, with the rights known so far. Decisions of members whose right is not yet
// established (or never will be) are left aside.
// Whose heights a decision may change (rule C): the member a role is given to or taken from, or who is banned or
// freed, and everyone who holds a role that is edited or removed.
inline QStringList heightsTouched(const State& s,const QJsonObject& op){
    const auto type=op.value("t").toString();
    if(type=="grant"||type=="grant-"||type=="ban"||(type=="free"&&op.value("what").toString()=="ban"))return {op.value("m").toString()};
    QStringList out;
    if(type=="role"||type=="role-"){const auto id=op.value("id").toString();for(auto it=s.grants.cbegin();it!=s.grants.cend();++it)if(it->contains(id))out<<it.key();}
    return out;}
inline std::array<int,6> heightsOf(const State& s,const QString& member,const QStringList& tracked){
    std::array<int,6> out;out.fill(-1);
    const auto held=s.grants.constFind(member);if(held==s.grants.cend()||s.bans.contains(member))return out;
    for(const auto& id:*held){const auto role=s.roles.constFind(id);if(role==s.roles.cend())continue;
        const bool all=role->perms.contains(perm::Admin);
        for(int p=0;p<6;++p)if(all||role->perms.contains(tracked[p]))out[p]=qMax(out[p],role->position);}
    return out;}
inline State replay(const State& base,const QVector<Event>& events,const QHash<QString,QHash<QString,int>>& levels,bool keepLog,const State::Dips& steady={},bool trackNews=false){
    State s=base;s.levels=levels;s.steadyFrom=steady;s.dips.clear();
    if(trackNews)for(auto it=base.grants.cbegin();it!=base.grants.cend();++it){
        const auto rank=base.newsRank(it.key());if(rank>0)s.newsRanks[it.key()].append({base.snapshotAt,rank});}
    // Rule C for the removals an owner's picture carried: the picture knows the height each was asked from up to its
    // own date; the lowest height its author held since counts too, so that a role taken away then given again does
    // not make the message leave a second time.
    if(!steady.isEmpty()){s.clock=std::numeric_limits<qint64>::min();
        for(auto message=s.askedFrom.begin();message!=s.askedFrom.end();++message){bool fell=false;
            for(auto asked=message->begin();asked!=message->end();++asked){
                if(asked.value()<=0||!steady.contains(asked.key())||s.owner(asked.key()))continue;
                const int low=qMin(asked.value(),s.steady(asked.key(),perm::Messages));
                if(low<=0){++s.weakAsked[asked.key()];fell=true;}
                asked.value()=low;}
            if(fell&&!s.strongRemoval(message.key()))++s.weakDeletions;}}
    const QStringList tracked{perm::Roles,perm::Channels,perm::Ban,perm::Timeout,perm::Messages,perm::Pin};
    int place=-1;
    for(const auto& event:events){
        s.clock=event.time;++place;
        QHash<QString,int> newsBefore;
        const bool snapshot=event.snapParts>0;bool counted=false;
        for(int i=0;i<event.ops.size();++i){
            const auto op=event.ops[i].toObject();
            if(isLink(op))continue;   // governs nothing: read apart (linked()), and its date moves no clock
            // A timed-out member decides nothing while the timeout runs.
            auto no=!snapshot&&s.muted(event.author,event.time)?QString("Timed out."):refusal(s,event.author,op,event.time);
            // A removed message is in the log when a moderator asked: anyone may sign a removal of any message (it
            // counts only against a member placed lower), and those of a member without the permission would fill
            // the log with lines that changed nothing.
            const bool removal=op.value("t").toString().startsWith("del");
            if(keepLog&&(!removal||s.level(event.author,perm::Messages)>=0)){
                if(s.log.size()>=MaxLog)s.log.removeFirst();
                s.log.append({event.time,event.author,no.isEmpty()?describe(s,op):describe(s,op)+QStringLiteral(" \u2014 refused: ")+no,no.isEmpty(),event.id,removal?op.value("id").toString():QString{}});}
            if(no.isEmpty()){
                const auto touched=heightsTouched(s,op);QVector<std::array<int,6>> before;for(const auto& member:touched)before<<heightsOf(s,member,tracked);
                if(trackNews)for(const auto& member:touched)if(!newsBefore.contains(member))newsBefore.insert(member,s.newsRank(member));
                apply(s,event,i,op);counted=true;
                for(int m=0;m<touched.size();++m){const auto after=heightsOf(s,touched[m],tracked);if(after==before[m])continue;
                    for(int p=0;p<6;++p)if(after[p]!=before[m][p]){auto& list=s.dips[touched[m]][tracked[p]];
                        if(list.isEmpty())list.append({std::numeric_limits<qint64>::min(),before[m][p]});
                        // One decision that takes a role away and gives another counts by where it leaves the
                        // member, not by the moment between its two lines.
                        if(list.last().decision==place)list.last().height=after[p];else list.append({event.time,after[p],place});}}}
        }
        for(auto it=newsBefore.cbegin();it!=newsBefore.cend();++it){
            const auto rank=s.newsRank(it.key());if(rank!=it.value())s.newsRanks[it.key()].append({event.time,rank});}
        // Only a decision that counted moves the clock of the chat: a date made up by someone without any right
        // (far in the future, say) delays nobody.
        if(counted){s.latest=qMax(s.latest,event.time);++s.events;}
    }
    s.clock=std::numeric_limits<qint64>::max();
    return s;
}
}
// The state all Horizons agree on, from the decisions one of them knows. Deterministic: the order in which the
// decisions arrived does not matter, nor the dates their authors wrote beyond breaking ties between allowed ones.
// True when the event carries a vote about an owner: such events are read whatever their age, and kept.
inline bool carriesVote(const Event& event){
    if(event.snapParts>0)return false;
    for(const auto value:event.ops){const auto type=value.toObject().value("t").toString();if(type=="oust"||type=="oust-")return true;}
    return false;
}
// `named`: the codes that speak for an owner today. `groups`: which owner each of them speaks for, where an owner
// has several codes (owners are miners); a code not listed there is an owner by itself.
inline State resolve(QVector<Event> events,const QSet<QString>& named,const QHash<QString,QString>& groups={},bool trackNews=false){
    State people;detail::linked(people,events);   // read as they were signed, before any code is replaced by its heir
    // 0. Owners are miners, and the chain says which chat codes speak for them today (`owners`). An owner who renewed
    //    their code says which one was theirs and until when: what the old code signed until then is read as signed by
    //    the new one, pictures included; what it signs afterwards is a stranger's. So a renewal loses nothing, and a
    //    stolen copy of the old code decides nothing once its owner has renewed, even backwards if they say so.
    QHash<QString,State::Former> formers;
    for(int round=0;round<4;++round){   // a code renewed several times: each round follows one renewal back
        QHash<QString,qint64> said;bool found=false;
        for(const auto& event:events){
            if(!named.contains(event.author)||event.snapParts>0)continue;
            for(const auto value:event.ops){const auto op=value.toObject();
                if(op.value("t").toString()!="heir"||!opError(op).isEmpty())continue;
                const auto old=op["old"].toString();if(named.contains(old)||(formers.contains(old)&&!said.contains(old)))continue;
                const auto known=said.constFind(old);
                if(known!=said.cend()&&(event.time<*known||(event.time==*known&&event.author<=formers[old].heir)))continue;   // the latest word wins
                said.insert(old,event.time);formers.insert(old,{qMin(qint64(op["until"].toDouble()),event.time),event.author});found=true;}}
        if(!found)break;
        for(auto& event:events){
            const auto was=formers.constFind(event.author);
            if(was!=formers.cend()&&said.contains(event.author)&&event.time<=was->until&&(event.snapParts<=0||event.snapAt<=was->until))event.author=was->heir;}
    }
    // 0b. Two owners set a third aside. A vote names the owner, not one of its codes, so a renewed code changes
    //     nothing; each owner has one word about each other owner, the latest; votes are read whatever their age,
    //     because no single owner's picture may speak for the others. From `from` on, what the owner set aside
    //     signs is nobody's; what it decided before is taken over by one of the two who voted.
    const auto ownerOf=[&](const QString& code){return groups.value(code,code);};
    QHash<QString,QString> ownerCodes;QSet<QString> ownerNames;
    for(const auto& code:named){ownerCodes.insert(code,ownerOf(code));ownerNames.insert(ownerOf(code));}
    struct Word{qint64 time{},from{};QString id,by;bool standing{};};
    QMap<QString,QMap<QString,Word>> words;   // owner voted about -> owner voting -> their latest word
    for(const auto& event:events){
        if(event.snapParts>0||!named.contains(event.author))continue;
        for(const auto value:event.ops){const auto op=value.toObject();const auto type=op.value("t").toString();
            if((type!="oust"&&type!="oust-")||!opError(op).isEmpty())continue;
            const auto target=op["m"].toString(),voter=ownerOf(event.author);
            if(!ownerNames.contains(target)||target==voter)continue;
            auto& word=words[target][voter];
            if(!word.id.isEmpty()&&(event.time<word.time||(event.time==word.time&&event.id<=word.id)))continue;   // the latest word wins
            word.time=event.time;word.id=event.id;word.by=event.author;word.standing=type=="oust";word.from=word.standing?qMin(qint64(op["from"].toDouble()),event.time):0;}}
    QHash<QString,State::Ousted> ousted;
    for(;;){   // one at a time, the earliest first: the word of an owner set aside no longer counts against another
        QString pick;qint64 pickTime=0;
        for(auto target=words.cbegin();target!=words.cend();++target){
            if(ousted.contains(target.key()))continue;
            QVector<qint64> times;for(auto voter=target->cbegin();voter!=target->cend();++voter)if(voter->standing&&!ousted.contains(voter.key()))times<<voter->time;
            if(times.size()<2)continue;
            std::sort(times.begin(),times.end());
            if(pick.isEmpty()||times[1]<pickTime){pick=target.key();pickTime=times[1];}}
        if(pick.isEmpty())break;
        State::Ousted out;out.at=pickTime;out.from=pickTime;
        for(auto voter=words[pick].cbegin();voter!=words[pick].cend();++voter)if(voter->standing&&!ousted.contains(voter.key())){
            out.from=qMin(out.from,voter->from);out.voters<<voter.key();if(out.heir.isEmpty()||voter->by<out.heir)out.heir=voter->by;}
        ousted.insert(pick,out);
    }
    QVector<State::Vote> votes,said;
    for(auto target=words.cbegin();target!=words.cend();++target)for(auto voter=target->cbegin();voter!=target->cend();++voter){
        said.append({voter.key(),voter->by,target.key(),voter->id,voter->from,voter->time,voter->standing});
        if(voter->standing&&!ousted.contains(voter.key()))votes.append({voter.key(),voter->by,target.key(),voter->id,voter->from,voter->time});}
    QSet<QString> owners=named;
    if(!ousted.isEmpty()){
        for(const auto& code:named)if(ousted.contains(ownerOf(code)))owners.remove(code);
        for(auto it=events.begin();it!=events.end();){
            const auto out=named.contains(it->author)?ousted.constFind(ownerOf(it->author)):ousted.cend();
            if(out==ousted.cend()){++it;continue;}
            if(it->time>=out->from||(it->snapParts>0&&it->snapAt>=out->from))it=events.erase(it);
            else{it->author=out->heir;++it;}}
    }
    // 1. An owner's full picture replaces everything older than itself: what a newcomer needs, and what lets the
    //    old decisions be forgotten.
    struct Picture{qint64 at{};QString author,id;QMap<int,const Event*> parts;int wanted{};};
    QMap<QString,Picture> pictures;
    for(const auto& event:events){
        if(event.snapParts<=0||!owners.contains(event.author))continue;
        auto& picture=pictures[event.author+"/"+event.snapId];
        if(picture.wanted==0){picture.at=event.snapAt;picture.author=event.author;picture.id=event.snapId;picture.wanted=event.snapParts;}
        if(picture.wanted!=event.snapParts||picture.at!=event.snapAt)picture.wanted=-1;   // parts that disagree: never complete
        else if(!picture.parts.contains(event.snapIndex))picture.parts.insert(event.snapIndex,&event);
    }
    const Picture* latest=nullptr;
    for(const auto& picture:pictures){
        if(picture.wanted<=0||picture.parts.size()!=picture.wanted)continue;
        if(!latest||picture.at>latest->at||(picture.at==latest->at&&picture.author+picture.id>latest->author+latest->id))latest=&picture;
    }
    bool partial=false;
    for(const auto& picture:pictures)if((picture.wanted<=0||picture.parts.size()!=picture.wanted)&&picture.at>(latest?latest->at:0))partial=true;
    State base=defaults(owners);
    if(latest){
        base=State{};base.owners=owners;base.snapshotAt=latest->at;base.snapshotId=latest->id;
        const auto feeds=defaults(owners).rooms;
        for(const auto* part:latest->parts){Event at=*part;at.time=latest->at;
            for(int i=0;i<at.ops.size();++i){const auto op=at.ops[i].toObject();
                if(op.value("t").toString()=="room"&&feeds.value(op["id"].toString()).feed)base.rooms.insert(op["id"].toString(),feeds.value(op["id"].toString()));
                detail::apply(base,at,i,op);}}
        // A picture never leaves the chat without its bottom role or its first channel.
        const auto fresh=defaults(owners);
        if(!base.roles.contains("everyone"))base.roles.insert("everyone",fresh.roles.value("everyone"));
        if(!base.rooms.contains("global"))base.rooms.insert("global",fresh.rooms.value("global"));
        base.latest=latest->at;
    }
    base.ownerCodes=ownerCodes;base.ownerNames=ownerNames;base.ousted=ousted;   // known while the decisions are judged
    const qint64 floor=base.snapshotAt;
    events.erase(std::remove_if(events.begin(),events.end(),[&](const Event& e){return e.snapParts>0||e.time<=floor;}),events.end());
    std::sort(events.begin(),events.end(),[](const Event& a,const Event& b){return a.time!=b.time?a.time<b.time:a.id<b.id;});
    events.erase(std::unique(events.begin(),events.end(),[](const Event& a,const Event& b){return a.id==b.id;}),events.end());
    // 2. Rights are established from the top down. With the rights known above a height, the state says who holds
    //    which permission at the next height below; nothing decided at or below a height can change that.
    QHash<QString,QHash<QString,int>> levels;int threshold=Top;State::Dips steady;
    for(int pass=0;pass<=MaxRoles+1;++pass){
        const auto s=detail::replay(base,events,levels,false,steady);
        steady=s.dips;   // rule C: what each member held, date by date, as those above them decided it
        int next=0;
        for(auto member=s.grants.cbegin();member!=s.grants.cend();++member)for(const auto& id:*member){
            const auto role=s.roles.constFind(id);
            if(role!=s.roles.cend()&&!role->perms.isEmpty()&&role->position<threshold)next=qMax(next,role->position);}
        if(next<=0)break;
        for(auto member=s.grants.cbegin();member!=s.grants.cend();++member)for(const auto& id:*member){
            const auto role=s.roles.constFind(id);if(role==s.roles.cend()||role->position!=next)continue;
            for(const auto& p:role->perms){auto& held=levels[member.key()];if(held.value(p,-1)<next)held.insert(p,next);}}
        threshold=next;
    }
    auto state=detail::replay(base,events,levels,true,steady,trackNews);state.formers=std::move(formers);
    state.votes=std::move(votes);state.words=std::move(said);state.incomplete=partial;
    state.links=std::move(people.links);state.together=std::move(people.together);return state;
}

// News retains the signed decisions it has already read. A new picture supplies the next baseline while the
// earlier decisions continue to prove the mandates of announcements from before that picture.
inline void extendNewsHistory(State& current,const QVector<Event>& proofs,const QSet<QString>& owners,const QHash<QString,QString>& groups){
    if(current.snapshotAt<=0||proofs.isEmpty())return;
    QList<qint64> cuts{current.snapshotAt};
    struct Parts{qint64 at{};int count{};QSet<int> indices;};
    QHash<QString,Parts> pictures;
    for(const auto& proof:proofs){
        if(proof.snapParts<=0||proof.snapAt>=current.snapshotAt||(!owners.contains(proof.author)&&!current.formers.contains(proof.author)))continue;
        auto& picture=pictures[proof.author+u'/'+proof.snapId];
        if(!picture.count){picture.at=proof.snapAt;picture.count=proof.snapParts;}
        if(picture.count!=proof.snapParts||picture.at!=proof.snapAt)picture.count=-1;
        else picture.indices.insert(proof.snapIndex);
    }
    for(const auto& picture:pictures)if(picture.count>0&&picture.count==picture.indices.size())cuts.append(picture.at);
    std::sort(cuts.begin(),cuts.end());cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
    QHash<QString,QVector<State::NewsRank>> history;
    const auto merge=[&history](const auto& timeline,qint64 floor,qint64 until){
        for(auto it=history.begin();it!=history.end();++it){
            if(it->isEmpty()||!it->last().rank)continue;
            const auto ranks=timeline.constFind(it.key());int rank=0;
            if(ranks!=timeline.cend())for(const auto& entry:*ranks){if(entry.at>floor)break;rank=entry.rank;}
            if(rank!=it->last().rank)it->append({floor,rank});
        }
        for(auto it=timeline.cbegin();it!=timeline.cend();++it){
            auto& target=history[it.key()];int opening=0;
            for(const auto& item:*it){if(item.at>floor)break;opening=item.rank;}
            if(opening&&(target.isEmpty()||!target.last().rank))target.append({floor,opening});
            for(const auto& item:*it)if(item.at>floor&&item.at<=until&&(target.isEmpty()||item.rank!=target.last().rank))target.append(item);
        }
    };
    qint64 floor=0;
    for(const auto cut:cuts){
        QVector<Event> earlier;
        for(const auto& proof:proofs)if(proof.snapParts>0?proof.snapAt<cut:proof.time<=cut)earlier.append(proof);
        const auto before=resolve(std::move(earlier),owners,groups,true);
        // resolve() judges ordinary decisions after the last complete picture even if a newer one is incomplete.
        merge(before.newsRanks,floor,cut);floor=cut;
    }
    merge(current.newsRanks,current.snapshotAt,std::numeric_limits<qint64>::max());
    current.newsRanks=std::move(history);
}

inline void extendNewsOwnerHistory(State& current,const QVector<Event>& events,const QSet<QString>& owners,const QHash<QString,QString>& groups){
    QVector<Event> words;
    for(const auto& event:events){
        if(event.snapParts>0||!owners.contains(event.author))continue;
        QJsonArray ops;
        for(const auto& value:event.ops){const auto type=value.toObject().value("t").toString();
            if(type=="oust"||type=="oust-")ops.append(value);}
        if(!ops.isEmpty()){auto word=event;word.ops=std::move(ops);words.append(std::move(word));}
    }
    std::sort(words.begin(),words.end(),[](const Event& a,const Event& b){return a.time!=b.time?a.time<b.time:a.id<b.id;});
    QVector<Event> prefix;
    QHash<QString,qint64> open;
    QHash<QString,QVector<Sanction>> intervals;
    for(const auto& word:words){
        prefix.append(word);const auto state=resolve(prefix,owners,groups);
        for(auto it=open.begin();it!=open.end();){
            if(state.ousted.contains(it.key())){++it;continue;}
            intervals[it.key()].append({it.value(),word.time});it=open.erase(it);
        }
        for(auto it=state.ousted.cbegin();it!=state.ousted.cend();++it){
            const auto prior=open.value(it.key(),it->from);open.insert(it.key(),qMin(prior,it->from));
        }
    }
    for(auto it=open.cbegin();it!=open.cend();++it)intervals[it.key()].append({it.value(),std::numeric_limits<qint64>::max()});
    for(const auto& owner:owners)if(const auto saved=intervals.constFind(groups.value(owner,owner));saved!=intervals.cend())
        current.newsOwnerGaps.insert(owner,*saved);
}

// ---- Taking a decision. ----
// What must be signed along with `proposed` so that nothing else changes: when a decision takes a right away from
// someone, what that person had rightfully decided is taken over by the author of the decision. `lost` names what
// cannot be kept, because the author may not decide it either.
inline QJsonArray preserving(const QVector<Event>& known,const QSet<QString>& owners,const QString& actor,const QJsonArray& proposed,qint64 at,QStringList* lost=nullptr,const QHash<QString,QString>& groups={}){
    // A vote about an owner takes nothing over: what the owner set aside signed since the date given is meant to
    // fall, and what it decided before is kept by the rules themselves.
    for(const auto op:proposed){const auto type=op.toObject().value("t").toString();if(type=="oust"||type=="oust-")return {};}
    const auto before=resolve(known,owners,groups);
    const QString probe(64,'f');
    auto with=known;with.append(Event{probe,actor,at,proposed});
    const auto after=resolve(with,owners,groups);
    QSet<QString> touched;for(const auto op:proposed)touched.insert(opKey(op.toObject(),actor));
    QJsonArray keep;QStringList keys;
    for(auto it=before.regs.cbegin();it!=before.regs.cend();++it){
        if(touched.contains(it.key())||!it->present)continue;
        const auto now=after.regs.constFind(it.key());const auto type=it->op.value("t").toString();
        // A removal stays written whoever asked for it; what it is worth follows its author's rank. When that rank
        // falls, the removal is taken over like the rest.
        const bool weaker=type=="del"&&it->writer!=actor&&!before.owner(it->writer)
            &&after.level(it->writer,perm::Messages)<before.level(it->writer,perm::Messages);
        if(now!=after.regs.cend()&&now->present&&now->op==it->op&&!weaker)continue;
        // A timeout already over is kept as the time it covered: what was written then stays hidden.
        if(type=="mute"&&qint64(it->op["until"].toDouble())<=at){
            const auto span=ops::past(it->op["m"].toString(),qint64(it->op["from"].toDouble()),qint64(it->op["until"].toDouble()));
            if(!after.silencedAt(it->op["m"].toString(),qint64(it->op["from"].toDouble()))&&!keys.contains(opKey(span,actor))){keep.append(span);keys<<opKey(span,actor);}
            continue;}
        keep.append(it->op);keys<<it.key();
    }
    // The times members were silenced before, when the decision would forget them.
    for(auto member=before.past.cbegin();member!=before.past.cend();++member)for(const auto& span:*member){
        bool still=false;for(const auto& now:after.past.value(member.key()))still|=now.since<=span.since&&now.until>=span.until;
        const auto op=ops::past(member.key(),span.since,span.until);
        if(!still&&!before.owner(member.key())&&!keys.contains(opKey(op,actor))){keep.append(op);keys<<opKey(op,actor);}}
    if(keep.isEmpty())return keep;
    // In one decision the order counts: a category before its channels, a role before who holds it.
    {QVector<QJsonObject> ordered;for(const auto op:keep)ordered<<op.toObject();
     const auto place=[](const QJsonObject& op){const auto t=op.value("t").toString();return t=="cat"?0:t=="role"?1:t=="room"?2:t=="grant"?3:4;};
     std::stable_sort(ordered.begin(),ordered.end(),[&](const QJsonObject& x,const QJsonObject& y){return place(x)<place(y);});
     keep=QJsonArray();for(const auto& op:ordered)keep.append(op);}
    // Only what the author may decide can be kept: check it against the state the decision leaves.
    QJsonArray all=keep;for(const auto op:proposed)all.append(op);
    with.last().ops=all;const auto kept=resolve(with,owners,groups);
    QJsonArray out;
    for(int i=0;i<keep.size();++i){
        const auto op=keep[i].toObject();const auto key=opKey(op,actor);const auto now=kept.regs.constFind(key);
        if(now!=kept.regs.cend()&&now->present&&now->event==probe)out.append(op);
        else if(lost)*lost<<describe(before,op);
    }
    return out;
}
// The whole state as decisions, for an owner's full picture.
inline QJsonArray pictureOps(const State& s,qint64 now,int removals=MaxPictureDeletions){
    QJsonArray out;
    for(const auto& category:s.orderedCategories())out.append(ops::category(category));
    auto roles=s.orderedRoles();std::reverse(roles.begin(),roles.end());
    for(const auto& role:roles)out.append(ops::role(role));
    for(const auto& room:s.rooms)out.append(ops::room(room));
    for(auto it=s.grants.cbegin();it!=s.grants.cend();++it)for(const auto& role:*it)if(s.roles.contains(role))out.append(ops::grant(it.key(),role));
    for(auto it=s.bans.cbegin();it!=s.bans.cend();++it)out.append(ops::ban(it.key(),it->reason,it->since));
    // The times members were silenced before: the latest ones, as many as a picture carries. A timeout already over
    // is one of them.
    {struct Span{qint64 since{},until{};QString member;};QVector<Span> spans;
     for(auto it=s.mutes.cbegin();it!=s.mutes.cend();++it){if(it->until>now)out.append(ops::timeout(it.key(),it->since,it->until));else spans.append({it->since,it->until,it.key()});}
     for(auto it=s.past.cbegin();it!=s.past.cend();++it)for(const auto& span:*it)spans.append({span.since,span.until,it.key()});
     std::sort(spans.begin(),spans.end(),[](const Span& a,const Span& b){return a.until!=b.until?a.until>b.until:a.since!=b.since?a.since>b.since:a.member<b.member;});
     if(spans.size()>MaxPicturePast)spans.resize(MaxPicturePast);
     for(const auto& span:spans)out.append(ops::past(span.member,span.since,span.until));}
    for(auto it=s.wipes.cbegin();it!=s.wipes.cend();++it)out.append(ops::wipe(it.key(),it->until));
    for(auto it=s.faceless.cbegin();it!=s.faceless.cend();++it)out.append(ops::removeFace(it.key(),*it));
    for(auto it=s.pins.cbegin();it!=s.pins.cend();++it)for(const auto& id:*it)out.append(ops::pin(it.key(),id));
    // Removed messages: the latest ones, as many as a picture carries, each with the names of those who asked (the
    // right to remove is judged when the message is shown, so the names must travel). Those older than a month are
    // no longer on any relay.
    QHash<QString,qint64> when;
    for(auto it=s.regs.cbegin();it!=s.regs.cend();++it)if(it.key().startsWith("del/")&&it->present){auto& time=when[it->op["id"].toString()];time=qMax(time,it->time);}
    // Those asked by someone who may remove other people's messages come first: removals that members sign for
    // their own messages, however many, never push a moderator's out of the picture. Each name travels with the
    // height it asked from on its day, taken as it is by whoever reads the picture.
    struct Gone{bool strong{};qint64 time{};QString id;};QVector<Gone> gone;
    for(auto it=s.deletions.cbegin();it!=s.deletions.cend();++it)if(!it->isEmpty()&&when.value(it.key())>now-30LL*86400*1000)gone.append({s.strongRemoval(it.key()),when.value(it.key()),it.key()});
    std::sort(gone.begin(),gone.end(),[](const Gone& a,const Gone& b){return a.strong!=b.strong?a.strong:a.time!=b.time?a.time>b.time:a.id<b.id;});
    if(gone.size()>removals)gone.resize(qMax(0,removals));
    for(const auto& message:gone)out.append(ops::removedMessage(message.id,s.deletions.value(message.id),s.askedFrom.value(message.id)));
    // Removed reactions: the latest ones, as many as the removed messages.
    QVector<QPair<qint64,QString>> down;
    for(auto it=s.reactless.cbegin();it!=s.reactless.cend();++it)down.append({*it,it.key()});
    std::sort(down.begin(),down.end(),[](const QPair<qint64,QString>& a,const QPair<qint64,QString>& b){return a.first!=b.first?a.first>b.first:a.second<b.second;});
    if(down.size()>removals)down.resize(qMax(0,removals));
    for(const auto& one:down){const auto part=one.second.split(QChar('/'));if(part.size()==3)out.append(ops::removeReaction(part[0],part[1],part[2],one.first));}
    return out;
}
// Decisions cut into messages the relays accept (4000 characters each).
inline QVector<QJsonArray> parts(const QJsonArray& all,int headRoom=160){
    QVector<QJsonArray> out;QJsonArray current;int size=0;
    for(const auto op:all){
        const int bytes=QString::fromUtf8(QJsonDocument(op.toObject()).toJson(QJsonDocument::Compact)).size()+1;
        if(!current.isEmpty()&&(size+bytes>MaxBody-headRoom||current.size()>=MaxOps)){out<<current;current=QJsonArray{};size=0;}
        current.append(op);size+=bytes;
    }
    if(!current.isEmpty())out<<current;
    return out;
}
// A fresh id for a role, a channel or a category: read from its name when possible, never one already used.
inline QString freshId(const QString& name,const QStringList& used){
    QString base;
    for(const auto c:name.toLower()){const auto n=c.unicode();
        if((n>='a'&&n<='z')||(n>='0'&&n<='9'))base+=c;else if(!base.isEmpty()&&!base.endsWith('-'))base+='-';}
    while(base.endsWith('-'))base.chop(1);
    base=base.left(24);if(base.isEmpty())base="x";
    if(!used.contains(base)&&base!="everyone")return base;
    for(int n=2;n<1000;++n){const auto candidate=base.left(27)+"-"+QString::number(n);if(!used.contains(candidate))return candidate;}
    return {};
}
// ---- What the rail's menu and the settings window both ask for. ----
inline bool looseRoom(const State& s,const Room& room){return room.category.isEmpty()||!s.categories.contains(room.category);}
// The channels shown together with this one (its category, or the channels above the categories), in order.
inline QVector<Room> siblings(const State& s,const QString& id){
    const auto mine=s.rooms.value(id);const bool loose=looseRoom(s,mine);QVector<Room> out;
    for(const auto& room:s.rooms)if(loose?looseRoom(s,room):room.category==mine.category)out<<room;
    std::sort(out.begin(),out.end(),[](const Room& a,const Room& b){return a.position!=b.position?a.position<b.position:a.id<b.id;});
    return out;
}
// The decisions that move a channel one step (-1 up, +1 down) among those shown with it; none at the end of the list.
inline QJsonArray moveRoom(const State& s,const QString& id,int direction){
    auto all=siblings(s,id);int index=-1;for(int i=0;i<all.size();++i)if(all[i].id==id)index=i;
    const int other=index+direction;QJsonArray out;if(index<0||other<0||other>=all.size())return out;
    all.swapItemsAt(index,other);
    for(int i=0;i<all.size();++i)if(all[i].position!=(i+1)*10){all[i].position=(i+1)*10;out.append(ops::room(all[i]));}
    return out;
}
inline QJsonArray moveCategory(const State& s,const QString& id,int direction){
    auto all=s.orderedCategories();int index=-1;for(int i=0;i<all.size();++i)if(all[i].id==id)index=i;
    const int other=index+direction;QJsonArray out;if(index<0||other<0||other>=all.size())return out;
    all.swapItemsAt(index,other);
    for(int i=0;i<all.size();++i)if(all[i].position!=(i+1)*10){all[i].position=(i+1)*10;out.append(ops::category(all[i]));}
    return out;
}
// A channel or a category not yet decided: its id read from its name, its place after the others.
inline Room newRoom(const State& s,const QString& name,const QString& category){
    Room room;room.id=freshId(name,s.rooms.keys());room.name=name;room.category=category;int last=0;
    for(const auto& each:s.rooms)if(each.category==category)last=qMax(last,each.position);
    room.position=qMin(last+10,MaxPosition);return room;
}
inline Category newCategory(const State& s,const QString& name){
    Category category;category.id=freshId(name,s.categories.keys());category.name=name;int last=0;
    for(const auto& each:s.categories)last=qMax(last,each.position);
    category.position=qMin(last+10,MaxPosition);return category;
}
} // namespace pgn::social::gov
