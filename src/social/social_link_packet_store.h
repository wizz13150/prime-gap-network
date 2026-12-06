#pragma once
#include "social/social_name_opening.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QDir>
namespace pgn::social {
// Atomic local recovery of PUBLIC consent bytes. No secret, RPC credential,
// trusted phase, verified boolean, role grant or automatic signature is stored.
class NameLinkPacketStore {
 QString path_;Identity context_;
public:
 NameLinkPacketStore(QString path,Identity context):path_(std::move(path)),context_(std::move(context)){}
 QString save(const QByteArray& packet,const QJsonObject& opening={}){
  NameLinkPacket parsed;const auto invalid=decodeNameLinkPacket(packet,context_.genesis,parsed);if(!invalid.isEmpty())return invalid;
  if(!opening.isEmpty()&&nameOpeningLabel(parsed.statement,opening).isEmpty())return "The name differs from the signed consent.";
  QJsonObject recovery{{"schema",1},{"genesis",context_.genesis},{"session_script",context_.subject},{"certificate",QString::fromUtf8(packet)}};
  if(!opening.isEmpty())recovery.insert("name_opening",opening);
  const auto source=canonical(recovery);
  if(source.size()>32768||!QDir(QFileInfo(path_).absolutePath()).mkpath("."))return "The public consent packet could not be saved.";
  QSaveFile file(path_);file.setDirectWriteFallback(false);if(!file.open(QIODevice::WriteOnly))return "The existing public consent packet is preserved.";
  file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);if(file.write(source)!=source.size()||!file.commit())return "Atomic consent-packet save did not commit. Keep the exported packet.";return {};
 }
 // Positive once a packet exists, whatever the computer clock did meanwhile.
 qint64 savedMsAgo()const{return qAbs(QFileInfo(path_).lastModified().msecsTo(QDateTime::currentDateTime()));}
 QString load(QByteArray& packet,QJsonObject* opening=nullptr){
  QFile file(path_);if(!file.exists())return {};if(!file.open(QIODevice::ReadOnly)||file.size()>32768)return "Existing consent-packet file is unreadable and preserved.";
  const auto source=file.readAll();QJsonParseError error;const auto root=QJsonDocument::fromJson(source,&error).object();
  if(error.error!=QJsonParseError::NoError||root.value("schema").toInt()!=1||root.value("genesis").toString()!=context_.genesis||root.value("session_script").toString()!=context_.subject||!root.value("certificate").isString())return "Consent-packet recovery context changed. Existing file preserved.";
  const auto candidate=root.value("certificate").toString().toUtf8();NameLinkPacket parsed;const auto invalid=decodeNameLinkPacket(candidate,context_.genesis,parsed);if(!invalid.isEmpty())return invalid;
  QJsonObject recovered;
  if(root.contains("name_opening")){
   if(!root["name_opening"].isObject())return "The saved name proof is unreadable. Existing file preserved.";
   recovered=root["name_opening"].toObject();
   if(nameOpeningLabel(parsed.statement,recovered).isEmpty())return "The saved name proof differs from the consent. Existing file preserved.";
   if(!opening)return "Resume this explicit public-name consent in the name dialog. Existing file preserved.";
  }
  if(opening)*opening=std::move(recovered);
  packet=candidate;return {};
 }
};
}
