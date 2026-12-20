#pragma once
#include "update/mining_update_resume.h"
namespace pgn::app {
using pgn::update::validMiningResumeDevices;
// Alex 20 Dec 2026 (Robert): "start mining every time Horizon opens". A normal close keeps the devices
// that were mining (none: the file is removed); the next normal launch takes them once, only while the
// choice is on. No age limit: the user may open Horizon the next day. Same chain only.
inline QString miningOpeningPath(const QString& data){return data+"/.opening-mining-resume.json";}
inline void saveMiningAtOpening(const QString& data,const QString& genesis,const QJsonArray& devices,qint64 now=QDateTime::currentSecsSinceEpoch()){
 if(devices.isEmpty()){QFile::remove(miningOpeningPath(data));return;}
 if(genesis.size()!=64||!validMiningResumeDevices(devices))throw std::runtime_error("Mining state at close is invalid; not kept for the next opening");
 QSaveFile file(miningOpeningPath(data));const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_OPENING_MINING_RESUME_V1"},{"genesis",genesis},{"saved_at",now},{"devices",devices}}).toJson(QJsonDocument::Compact);
 if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())throw std::runtime_error("Cannot keep the mining state for the next opening");
}
inline QJsonArray takeMiningAtOpening(const QString& data,const QString& genesis,bool wanted){
 QFile file(miningOpeningPath(data));if(!file.exists())return {};
 QByteArray bytes;if(wanted&&file.open(QIODevice::ReadOnly)&&file.size()<=32768)bytes=file.readAll();file.close();
 // Consumed at every launch, used or not: a choice switched off never starts anything later.
 if(!file.remove())throw std::runtime_error("Cannot consume the mining state kept at close");
 if(!wanted)return {};
 QJsonParseError error;const auto object=QJsonDocument::fromJson(bytes,&error).object();const auto devices=object.value("devices").toArray();
 if(error.error!=QJsonParseError::NoError||object.value("schema")!="PGN_OPENING_MINING_RESUME_V1"||object.value("genesis")!=genesis||!validMiningResumeDevices(devices))
  throw std::runtime_error("Mining state kept at close is invalid; start the devices from their cards");
 return devices;
}
}
