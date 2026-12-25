#include "ui/vanity_runtime.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <iostream>
#include <functional>

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);int checks=0;
 const auto require=[&](bool ok,const char* message){++checks;if(!ok)throw std::runtime_error(message);};
 const auto rejects=[&](const std::function<void()>& op){bool caught=false;try{op();}catch(const std::exception&){caught=true;}require(caught,"Unsafe deployment was accepted");};
 try{
  QTemporaryDir temp;require(temp.isValid(),"Temporary root unavailable");const auto root=temp.path()+"/bundle",data=temp.path()+"/state";
  QDir().mkpath(root+"/EngineRuntime/vanity");QDir().mkpath(data);
  const auto write=[&](const QString& path,const QByteArray& bytes){QFile f(path);require(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size(),"Fixture write failed");};
  const QByteArray inert("INERT: NEVER EXECUTED"),module("INERT: NEVER LOADED");
  const auto digest=[](const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());};
  const auto name=QString(
#ifdef Q_OS_WIN
   "pgn-vanity-session.exe"
#else
   "pgn-vanity-session"
#endif
  );
  write(root+"/"+name,inert);write(root+"/EngineRuntime/vanity/pgn-vanity-gpu.dll",module);
  QJsonObject profile{{"schema","pgn-vanity-runtime-1"},{"executable",name},{"sha256",digest(inert)},{"local_gpu_module","EngineRuntime/vanity/pgn-vanity-gpu.dll"},{"local_gpu_module_sha256",digest(module)}};
  const auto save=[&](const QJsonObject& object,const QString& path){write(path,QJsonDocument(object).toJson());};
  const auto descriptor=root+"/EngineRuntime/vanity/runtime.json";save(profile,descriptor);
  const auto resolved=pgn::ui::loadVanityRuntime(root,data,root);require(resolved.value("executable")==root+"/"+name,"Portable helper path did not resolve");require(QDir::isAbsolutePath(resolved.value("local_gpu_module").toString()),"Portable GPU module did not resolve");
  require(pgn::ui::loadVanityRuntime(temp.path()+"/private-root",data,root)==resolved,"App resource fallback failed");
  auto wrong=profile;wrong.insert("sha256",QString(64,'0'));save(wrong,descriptor);rejects([&]{pgn::ui::loadVanityRuntime(root,data,root);});
  wrong=profile;wrong.insert("local_gpu_module_sha256",QString(64,'0'));save(wrong,descriptor);rejects([&]{pgn::ui::loadVanityRuntime(root,data,root);});
  wrong=profile;wrong.insert("executable","../"+name);write(temp.path()+"/"+name,inert);save(wrong,descriptor);rejects([&]{pgn::ui::loadVanityRuntime(root,data,root);});
  wrong=profile;wrong.insert("local_gpu_module","../../external.dll");save(wrong,descriptor);rejects([&]{pgn::ui::loadVanityRuntime(root,data,root);});
  save(profile,descriptor);save(QJsonObject{{"schema","invalid"}},data+"/vanity-runtime.json");rejects([&]{pgn::ui::loadVanityRuntime(root,data,root);});require(QFile::remove(data+"/vanity-runtime.json"),"Fixture remove failed");
  auto legacy=profile;
  legacy.insert("remote_executable", "retired-executable");
  legacy.insert("remote_gpu_module", "retired-module");
  legacy.insert("remote_endpoint", QJsonObject{{"host", "retired-worker"}});
  save(legacy,descriptor);
  require(pgn::ui::loadVanityRuntime(root,data,root)==resolved,"Legacy runtime changed the local deployment");
  std::cout<<"PASS "<<checks<<" portable local deployment checks with inert files\n";return 0;
 }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
