#pragma once
#include "ui/social_dark.h"
#include <QHash>
#include <QFontMetrics>
#include <QString>
#include <QColor>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QFontInfo>
#include <QRawFont>
#include <QVariantMap>
namespace pgn::ui {
inline QVariantMap SocialActualFont(const QFont& font){const QFontInfo info(font);const auto raw=QRawFont::fromFont(font);return {{"requested",font.families()},{"family",info.family()},{"style",info.styleName()},{"pixelSize",info.pixelSize()},{"weight",int(info.weight())},{"italic",info.italic()},{"exactMatch",info.exactMatch()},{"rawFamily",raw.familyName()},{"rawStyle",raw.styleName()}};}
// Display only. Canonical scripts remain in model roles, tooltips and actions.
inline QString SocialFingerprint(QString id){
 if(id.startsWith("0014")&&id.size()==44)id=id.mid(4);
 if(!QRegularExpression("^[0-9a-f]{8,256}$").match(id).hasMatch())id=QString::fromLatin1(QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex());
 return id;
}
// A name and its key, "Ben · cc9ebe52…e7c48b", in a narrow place: the name stays whole, the key keeps its end, or goes.
inline QString SocialNameInRoom(const QFontMetrics& font,const QString& name,int room,bool keyShown=false){
    const auto cut=name.lastIndexOf(QStringLiteral(" · "));const bool keyed=cut>0&&name.indexOf(QStringLiteral("…"),cut)>0;
    if(!keyed)return font.elidedText(name,Qt::ElideRight,room);
    const auto own=name.left(cut);if(keyShown)return font.elidedText(own,Qt::ElideRight,room);
    if(font.horizontalAdvance(name)<=room)return name;
    const auto last=own+QStringLiteral(" …")+name.right(4);return font.horizontalAdvance(last)<=room?last:font.elidedText(own,Qt::ElideRight,room);
}
inline QString SocialDisplayName(const QString& id,const QString& profile={}){
 const auto name=profile.trimmed();
 const bool technical=name==id||QRegularExpression("^[0-9a-f]{32,256}$").match(name).hasMatch();
 if(!name.isEmpty()&&!technical)return name.left(80);
 const auto fingerprint=SocialFingerprint(id);
 return "Miner "+fingerprint.left(4)+QString::fromUtf8("…")+fingerprint.right(4);
}
inline QString SocialAvatarInitials(const QString& id,const QString& profile={}){
 auto name=SocialDisplayName(id,profile);
 if(name==SocialDisplayName(id))return SocialFingerprint(id).left(2).toUpper();
 name.remove(QRegularExpression(" · [0-9a-f]{8}…[0-9a-f]{6}$"));
 const auto words=name.split(' ',Qt::SkipEmptyParts);return (words.value(0).left(1)+(words.size()>1?words.last().left(1):QString{})).toUpper();
}
// A code to the one that stands for its person, as the chat last proved it: whichever of their codes a screen draws,
// a person keeps one colour. Written by SocialFaces::set.
inline QHash<QString,QString>& SocialPersons(){static QHash<QString,QString> all;return all;}
inline QColor SocialAvatarColor(const QString& id){return SocialDark::avatar(SocialPersons().value(id,id));}
}

