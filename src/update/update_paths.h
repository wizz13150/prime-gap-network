#pragma once
#include "app/horizon_home.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <optional>
namespace pgn::update {
inline bool validUpdateEdition(const QJsonValue& edition){
 return edition.isUndefined()||edition=="cli"||edition=="headless"||edition=="cli-debian13"||edition=="headless-debian13";
}
// Short directory locators keep Windows runtime/library paths usable. The
// complete network/root/manifest digests remain verified in their receipts.
inline QString updateStateDirectory(const QString& genesis){
 if(!QRegularExpression("^[0-9a-f]{64}$").match(genesis).hasMatch())return {};
 static const auto edition=[]() -> std::optional<QString> {
  const auto path=QCoreApplication::applicationDirPath()+"/UpdateRuntime/deployment.json";
  const QFileInfo descriptor(path);
  if(!descriptor.exists()&&!descriptor.isSymLink())return QString{};
  QFile file(path);
  if(!descriptor.isFile()||!file.open(QIODevice::ReadOnly))return {};
  const auto raw=file.read(8193);
  if(raw.size()>8192)return {};
  const auto config=QJsonDocument::fromJson(raw).object();
  const auto value=config.value("edition");
  if(config.value("schema")!="PGN_UPDATE_DEPLOYMENT_V1"||!validUpdateEdition(value))return {};
  return value.toString();
 }();
 if(!edition)return {};
 // Installed versions live in the Horizon home (horizon_home.h).
 const auto base=pgn::app::horizonStateRoot();
 const auto suffix=edition->isEmpty()?QString{}:"-"+*edition;
 return base.isEmpty()?QString{}:base+"/updates"+suffix+"/"+genesis.left(20);
}
}
