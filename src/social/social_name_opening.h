#pragma once
#include "social/social_link_packet.h"
#include <QRandomGenerator>

namespace pgn::social {
inline QJsonObject newNameOpening(const QString& name){
 QString salt;
 for(int word=0;word<4;++word)salt+=QString("%1").arg(QRandomGenerator::system()->generate64(),16,16,QLatin1Char('0'));
 return {{"name_b64",QString::fromLatin1(name.toUtf8().toBase64())},{"salt",salt}};
}
inline QString nameOpeningNonce(QJsonObject statement,const QJsonObject& opening){
 statement.remove("nonce");
 return linkHash("PGN/SOCIAL/IDENTITY-LINK/DISPLAY-NAME/1\n"+canonical(QJsonObject{{"opening",opening},{"scope",statement}}));
}
inline QString nameOpeningLabel(const QJsonObject& statement,const QJsonObject& opening){
 if(statement["action"]!="bind"||!linkObjectKeys(opening,{"name_b64","salt"})||
    !opening["name_b64"].isString()||!opening["salt"].isString()||!hexField(opening["salt"].toString(),64))return {};
 const auto encoded=opening["name_b64"].toString().toLatin1();
 if(encoded.isEmpty()||encoded.size()>256)return {};
 const auto decoded=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
 if(!decoded||decoded.decoded.isEmpty()||decoded.decoded.size()>192||decoded.decoded.toBase64()!=encoded)return {};
 const auto name=QString::fromUtf8(decoded.decoded);
 static const QRegularExpression allowed("^[\\p{L}\\p{N}\\p{M} ._'-]+\\z");
 static const QRegularExpression nonblank("[\\p{L}\\p{N}]");
 if(name.size()>48||name.toUtf8()!=decoded.decoded||!allowed.match(name).hasMatch()||
    !nonblank.match(name).hasMatch()||nameOpeningNonce(statement,opening)!=statement["nonce"].toString())return {};
 return name;
}
inline QByteArray exportNameConsent(const QByteArray& certificate,const QJsonObject& opening){
 if(opening.isEmpty())return certificate;
 return canonical(QJsonObject{{"certificate",QString::fromUtf8(certificate)},{"name_opening",opening}});
}
inline QString decodeNameConsentExport(const QByteArray& source,const QString& genesis,NameLinkPacket& packet,QJsonObject& opening){
 const auto bundle=QJsonDocument::fromJson(source).object();
 if(!bundle.contains("name_opening")){opening={};return decodeNameLinkPacket(source,genesis,packet);}
 if(source.size()>32768||canonical(bundle)!=source||!linkObjectKeys(bundle,{"certificate","name_opening"})||
    !bundle["certificate"].isString()||!bundle["name_opening"].isObject())return "Invalid public name consent export.";
 const auto error=decodeNameLinkPacket(bundle["certificate"].toString().toUtf8(),genesis,packet);
 if(!error.isEmpty())return error;
 opening=bundle["name_opening"].toObject();
 return nameOpeningLabel(packet.statement,opening).isEmpty()?QString("The name differs from the signed consent."):QString{};
}
}
