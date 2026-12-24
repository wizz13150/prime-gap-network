#pragma once
#include "update/mining_update_resume.h"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <stdexcept>
namespace pgn::update {
// Zero manipulation: the mining the user asked for survives anything that ends
// Horizon without the user's word (crash, power cut, killed process). The marker
// holds the requested choices while mining is requested. A user Stop rewrites it
// without the stopped devices (removed when none is left), and a normal close
// removes it. A marker found at launch therefore means Horizon was interrupted:
// its choices resume like an update's. Horizon itself is never started by this.
inline QString miningRequestedPath(const QString& data){return data+"/.mining-requested.json";}

inline void clearMiningRequested(const QString& data){
 QFile file(miningRequestedPath(data));
 if(file.exists()&&!file.remove())throw std::runtime_error("Cannot clear the mining request marker");
}

// Called after every applied mining request, with the choices captured just after it.
inline void recordMiningRequested(const QString& data,const QString& genesis,const QJsonArray& devices,
                                  qint64 now=QDateTime::currentSecsSinceEpoch()){
 if(devices.isEmpty()){clearMiningRequested(data);return;}
 if(genesis.size()!=64||!validMiningResumeDevices(devices))throw std::runtime_error("Mining request choices are invalid");
 const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_MINING_REQUESTED_V1"},{"genesis",genesis},
     {"saved_at",now},{"devices",devices}}).toJson(QJsonDocument::Compact);
 // Written whole or not at all: a power cut during the write leaves the previous marker.
 QSaveFile file(miningRequestedPath(data));
 if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())
  throw std::runtime_error("Cannot save the mining request marker");
}

// The choices to resume at launch, or none. The marker stays: mining is requested
// again once resumed, and only the user's Stop or a normal close removes it.
inline QJsonArray interruptedMiningRequest(const QString& data,const QString& genesis){
 QFile file(miningRequestedPath(data));
 if(!file.exists())return {};
 if(!file.open(QIODevice::ReadOnly)||file.size()>32768){file.close();file.remove();return {};}
 QJsonParseError error;const auto object=QJsonDocument::fromJson(file.readAll(),&error).object();file.close();
 const auto devices=object.value("devices").toArray();
 if(error.error!=QJsonParseError::NoError||object.value("schema")!="PGN_MINING_REQUESTED_V1"||
    object.value("genesis")!=genesis||!object.value("devices").isArray()||!validMiningResumeDevices(devices)){
  file.remove();return {};
 }
 return devices;
}

// A close request of the window. A normal close ends the request like a Stop (the
// close stops the owned mining); an update, the end of the Windows session or a mode
// change keeps it: the next opening resumes the same choices.
inline void miningCloseRequested(const QString& data,bool updateShutdown,bool modeChange){
 if(!updateShutdown&&!modeChange)clearMiningRequested(data);
}

// An update or a mode change restart brings its own, more recent choices.
inline QJsonArray miningChoicesAtLaunch(const QJsonArray& updateResume,const QJsonArray& interrupted){
 return updateResume.isEmpty()?interrupted:updateResume;
}
}
