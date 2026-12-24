#pragma once
#include "update/code_file_digest.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <stdexcept>

namespace pgn::ui {
enum class VanityRuntimeCheck {
 // Hash the generator and its GPU module now: before a search or a key operation.
 Full,
 // Accept an earlier verification of the same unchanged files (same path,
 // digest, size and times); hash again when anything differs.
 ReuseVerified,
};
// The generator every Windows package ships, described here instead of in a runtime.json: the installed updaters refuse a
// *.json in the interface component. Both files travel with this program, so their digests change together.
inline QJsonObject shippedVanityProfile(){
#ifdef Q_OS_WIN
 return {{"schema","pgn-vanity-runtime-1"},{"executable","pgn-vanity-session.exe"},
  {"sha256","f492f07c12f8d6d0e3963fb6dec65f3c420b88d1e181f47dd02b4ae2ce54509d"},
  {"local_gpu_module","EngineRuntime/vanity/pgn-vanity-gpu.dll"},
  {"local_gpu_module_sha256","a719a4250b27f51935e998cf415469db0d55044bbac624ecd788adc7a1544233"}};
#else
 return {};
#endif
}
// Deployment resolution only. No key access, process launch or mutable state.
// Reads up to 192 MiB: call it on a worker thread, never on the UI thread.
inline QJsonObject loadVanityRuntime(const QString& codeRoot,const QString& dataRoot,const QString& applicationDir,
        VanityRuntimeCheck check=VanityRuntimeCheck::Full){
 const auto fail=[](const char* text)->void{throw std::runtime_error(text);};
 const QString name=
#ifdef Q_OS_WIN
  "pgn-vanity-session.exe";
#else
  "pgn-vanity-session";
#endif
 QString base=codeRoot,specPath=dataRoot+"/vanity-runtime.json";
 const bool privateProfile=QFileInfo::exists(specPath);
 if(!privateProfile){
  specPath=base+"/EngineRuntime/vanity/runtime.json";
  if(!QFileInfo::exists(specPath)){base=applicationDir;specPath=base+"/EngineRuntime/vanity/runtime.json";}
 }
 QJsonObject profile;
 if(QFile spec(specPath);spec.exists()||privateProfile){
  if(!spec.open(QIODevice::ReadOnly)||spec.size()>8192)fail("The address generator cannot be loaded. Check the installation.");
  profile=QJsonDocument::fromJson(spec.readAll()).object();
 }else if(profile=shippedVanityProfile();profile.isEmpty())fail("The address generator cannot be loaded. Check the installation.");
 if(profile.value("schema")!="pgn-vanity-runtime-1")fail("The address generator cannot be loaded. Check the installation.");
 const auto resolve=[&](const QString& input){return QFileInfo(QDir::isAbsolutePath(input)?input:QDir(base).filePath(input)).canonicalFilePath();};
 const auto checkedHash=[&](const QString& path,const QString& expected,qint64 limit){
  static const QRegularExpression lowercaseDigest("\\A[0-9a-f]{64}\\z");
  const auto reuse=check==VanityRuntimeCheck::ReuseVerified?pgn::update::CodeFileCheck::ReuseVerified:pgn::update::CodeFileCheck::Full;
  if(!lowercaseDigest.match(expected).hasMatch()||QFileInfo(path).size()<=0||!pgn::update::codeFileMatches(path,expected,limit,-1,reuse))
   fail("Native generator fingerprint is unavailable or mismatched.");
 };
 const auto helper=resolve(profile.value("executable").toString());bool permitted=false;
 for(const auto& folder:{codeRoot+"/wallet/native-runtime",codeRoot+"/EngineRuntime/vanity",base+"/EngineRuntime/vanity"}){
  const auto canonical=QFileInfo(folder).canonicalFilePath();permitted|=!canonical.isEmpty()&&helper.startsWith(canonical+"/",Qt::CaseInsensitive);
 }
 const auto bundle=QFileInfo(base).canonicalFilePath();
 permitted|=!privateProfile&&!bundle.isEmpty()&&helper==bundle+"/"+name;
 if(!permitted||QFileInfo(helper).fileName()!=name)fail("Native generator path is outside its deployment.");
 checkedHash(helper,profile.value("sha256").toString(),67108864);profile.insert("executable",helper);
 const auto module=profile.value("local_gpu_module").toString();
 if(!module.isEmpty()&&!privateProfile){
  const auto resolved=resolve(module),scope=QFileInfo(base+"/EngineRuntime/vanity").canonicalFilePath();
  if(scope.isEmpty()||!resolved.startsWith(scope+"/",Qt::CaseInsensitive)||QFileInfo(resolved).fileName()!="pgn-vanity-gpu.dll")fail("GPU generator path is outside its deployment.");
  checkedHash(resolved,profile.value("local_gpu_module_sha256").toString(),134217728);profile.insert("local_gpu_module",resolved);
 }
 // Remote strings become shell arguments later: retain one canonical, unquoted
 // Windows-path alphabet and reject traversal/metacharacters before use.
 for(const auto& key:{"remote_executable","remote_gpu_module","remote_gpu_lease_file"}){
  const auto value=profile.value(key).toString();
  if(!value.isEmpty()&&(!QRegularExpression("^[A-Za-z]:/[A-Za-z0-9_./-]+$").match(value).hasMatch()||QDir::cleanPath(value)!=value||value.contains("/../")))fail("Remote generator deployment path is invalid.");
 }
 if(!profile.value("remote_executable").toString().isEmpty()&&QFileInfo(profile.value("remote_executable").toString()).fileName()!=name)fail("Remote generator executable is invalid.");
 return profile;
}
}
