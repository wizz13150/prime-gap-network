#pragma once
#include "update/mining_update_resume.h"
namespace pgn::app {
using pgn::update::validMiningResumeDevices;
// Alex 20 Dec 2026 (Robert): "start mining every time Horizon opens". 31 Dec: every time means every time. The last cards that
// mined are remembered and never consumed: a Stop before the close, or a close before the cards had started again, no longer
// leaves the next openings without mining. No age limit. Same chain only.
inline QString miningOpeningPath(const QString& data){return data+"/.opening-mining-resume.json";}
// The remembered devices; none when nothing usable is there.
inline QJsonArray miningAtOpening(const QString& data,const QString& genesis){
 QFile file(miningOpeningPath(data));if(!file.open(QIODevice::ReadOnly)||file.size()>32768)return {};
 const auto object=QJsonDocument::fromJson(file.readAll()).object();const auto devices=object.value("devices").toArray();
 return object.value("schema")=="PGN_OPENING_MINING_RESUME_V1"&&object.value("genesis")==genesis&&validMiningResumeDevices(devices)?devices:QJsonArray{};
}
// At the close, the devices mining then. Nothing mining: the last ones stay remembered.
inline void saveMiningAtOpening(const QString& data,const QString& genesis,const QJsonArray& devices,qint64 now=QDateTime::currentSecsSinceEpoch()){
 if(devices.isEmpty())return;
 if(genesis.size()!=64||!validMiningResumeDevices(devices))throw std::runtime_error("Mining state is invalid; not kept for the next opening");
 QSaveFile file(miningOpeningPath(data));const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_OPENING_MINING_RESUME_V1"},{"genesis",genesis},{"saved_at",now},{"devices",devices}}).toJson(QJsonDocument::Compact);
 if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())throw std::runtime_error("Cannot keep the mining state for the next opening");
}
// After each mining request. Cards stopped one after the other before a close are still the cards of the next opening.
inline void rememberMiningStart(const QString& data,const QString& genesis,const QJsonArray& devices){
 QSet<QString> held;for(const auto& row:miningAtOpening(data,genesis))held.insert(row.toObject().value("device").toString().toLower());
 for(const auto& row:devices)if(!held.contains(row.toObject().value("device").toString().toLower())){saveMiningAtOpening(data,genesis,devices);return;}
}
}
