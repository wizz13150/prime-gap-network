#pragma once
#include "app/horizon_home.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <mutex>
#include <optional>

namespace pgn::app {
struct MutablePaths {QString codeRoot,dataRoot,legacyDataRoot;};
inline std::mutex mutablePathsMutex;
inline std::optional<MutablePaths> mutablePaths;
inline QString cleanApplicationRoot(const QString& root){return QDir::cleanPath(QFileInfo(root).absoluteFilePath());}
// Pure resolution: inspecting/cancelling setup does not create a directory.
inline QString resolvedMutableDataRoot(const QString& codeRoot,const QString& genesis,bool explicitLegacyRoot,bool testnet=true){
 if(explicitLegacyRoot)return QDir(cleanApplicationRoot(codeRoot)).filePath("data");
 // The mutable data root sits in the Horizon home (horizon_home.h).
 const auto base=horizonStateRoot();
 if(base.isEmpty()||!QFileInfo(base).isAbsolute())return {};
 const auto scope=QRegularExpression("^[0-9a-f]{64}$").match(genesis).hasMatch()?genesis:QString(testnet?"unconfigured":"unconfigured-main");
 return QDir(base).filePath("data/"+scope);
}
// The local door of the Horizon that runs on this data, for a second launch and for the `pgn` command.
inline QString horizonScopeName(const QString& dataRoot,const QString& genesis){
 return "pgn-horizon-scope-"+QString::fromLatin1(QCryptographicHash::hash((dataRoot+"/"+genesis).toUtf8(),QCryptographicHash::Sha256).toHex());
}
inline bool bindMutableDataRoot(const QString& codeRoot,const QString& genesis,bool explicitLegacyRoot,
                                 bool testnet=true,const QString& previousRoot={}){
 auto* app=QCoreApplication::instance();if(!app)return false;
 const auto legacy=QDir(cleanApplicationRoot(previousRoot.isEmpty()?codeRoot:previousRoot)).filePath("data");
 if(!previousRoot.isEmpty()){
  const QFileInfo folder(legacy);
  if(!QDir::isAbsolutePath(previousRoot)||!folder.isDir()||folder.isSymLink())return false;
  const auto code=QFileInfo(codeRoot).canonicalFilePath();
  const auto path=folder.canonicalFilePath();
  if(code.isEmpty()||path.isEmpty()||path==code||path.startsWith(code+"/"))return false;
 }
 const auto data=explicitLegacyRoot?legacy:resolvedMutableDataRoot(codeRoot,genesis,false,testnet);
 if(data.isEmpty())return false;
 const auto code=cleanApplicationRoot(codeRoot);std::scoped_lock lock(mutablePathsMutex);
 if(mutablePaths)return mutablePaths->codeRoot==code&&mutablePaths->dataRoot==data;
 mutablePaths=MutablePaths{code,data,legacy};return true;
}
inline QString mutableDataRoot(const QString& root){
 const auto code=cleanApplicationRoot(root);std::scoped_lock lock(mutablePathsMutex);
 if(mutablePaths&&mutablePaths->codeRoot==code)return mutablePaths->dataRoot;
 // Keep explicit existing library/fixture callers compatible. The application
 // binds its single root before constructing any mutable production consumer.
 return QDir(cleanApplicationRoot(root)).filePath("data");
}
inline QString legacyDataRoot(const QString& root){
 const auto code=cleanApplicationRoot(root);std::scoped_lock lock(mutablePathsMutex);
 if(mutablePaths&&mutablePaths->codeRoot==code)return mutablePaths->legacyDataRoot;
 return QDir(code).filePath("data");
}
}
