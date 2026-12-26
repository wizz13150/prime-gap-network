// Real CoreRuntime against a fake Core that answers JSON-RPC on loopback (this
// executable started with -datadir). Measures launch() -> first Ready on the
// Gold genesis. Uses only symbols that predate robert-136, so the same file
// builds against e626fdfc for a before/after timing. No real Core or network.
#include "wallet/core_runtime.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <iostream>
#include <stdexcept>
namespace {
unsigned assertions{};
void need(bool value,const std::string& message){++assertions;if(!value)throw std::runtime_error(message);}
void write(const QString& path,const QByteArray& bytes,bool append=false){
 QDir().mkpath(QFileInfo(path).absolutePath());QFile file(path);
 need(file.open(append?QIODevice::WriteOnly|QIODevice::Append:QIODevice::WriteOnly|QIODevice::Truncate)&&file.write(bytes)==bytes.size(),"fixture write failed");
}
QByteArray read(const QString& path){QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};}
void settle(int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
const QString Gold="551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd";
const QString Real="7c704821b2c15c30129380be4fe8fa6504ac8b6ab1afe42f046ae2e47a78bff0";
const QString Fork="dc7fa27f"+QString(56,'1');

// ---- fake Core (child) ----
int fakeCore(const QString& data,int port){
 const QString mode=QString::fromLatin1(read(data+"/fake-mode")).trimmed();
 write(data+"/testnet/.cookie","__cookie__:fake");
 auto* server=new QTcpServer;
 if(!server->listen(QHostAddress::LocalHost,quint16(port)))return 3;
 const auto log=[data](const QByteArray& line){write(data+"/fake-calls.txt",line+"\n",true);};
 QObject::connect(server,&QTcpServer::newConnection,server,[server,mode,log]{
  while(auto* socket=server->nextPendingConnection()){
   auto buffer=std::make_shared<QByteArray>();
   QObject::connect(socket,&QTcpSocket::readyRead,socket,[socket,buffer,mode,log]{
    buffer->append(socket->readAll());
    const auto end=buffer->indexOf("\r\n\r\n");if(end<0)return;
    qsizetype length=0;
    for(const auto& line:buffer->left(end).split('\n'))
     if(line.toLower().startsWith("content-length:"))length=line.mid(15).trimmed().toLongLong();
    if(buffer->size()<end+4+length)return;
    const auto request=QJsonDocument::fromJson(buffer->mid(end+4,length)).object();buffer->clear();
    const auto method=request.value("method").toString();const auto params=request.value("params").toArray();
    log(method.toLatin1()+" "+QJsonDocument(params).toJson(QJsonDocument::Compact));
    QJsonValue result;QJsonObject error;
    if(method=="getblockchaininfo")
     result=QJsonObject{{"chain","test"},{"blocks",300},{"headers",300},{"bestblockhash",QString(64,'e')},
                        {"initialblockdownload",false},{"time",QDateTime::currentSecsSinceEpoch()},{"size_on_disk",1000}};
    else if(method=="getblockhash"&&params==QJsonArray{0})result=Gold;
    else if(method=="getblockhash"&&params==QJsonArray{232}){
     if(mode=="hang")return;                       // never answers
     if(mode=="cut"){socket->abort();return;}        // connection cut
     if(mode=="error28")error=QJsonObject{{"code",-28},{"message","Loading block index…"}};
     else result=mode=="fork"?Fork:Real;
    }
    else if(method=="getconnectioncount")result=8;
    else if(method=="getpeerinfo")result=QJsonArray{};
    else if(method=="invalidateblock")result=QJsonValue::Null;
    else error=QJsonObject{{"code",-32601},{"message","Method not found"}};
    const auto body=QJsonDocument(QJsonObject{{"result",error.isEmpty()?result:QJsonValue::Null},
      {"error",error.isEmpty()?QJsonValue::Null:QJsonValue(error)},{"id",request.value("id")}}).toJson(QJsonDocument::Compact);
    const QByteArray status=error.isEmpty()?"200 OK":error.value("code").toInt()==-32601?"404 Not Found":"500 Internal Server Error";
    socket->write("HTTP/1.1 "+status+"\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
   });
  }
 });
 auto* exit=new QTimer;exit->setInterval(50);
 QObject::connect(exit,&QTimer::timeout,[data]{if(QFileInfo::exists(data+"/fake-exit"))QCoreApplication::exit(0);});
 exit->start();
 QTimer::singleShot(30000,[]{QCoreApplication::exit(0);});
 return QCoreApplication::exec();
}
}

namespace pgn::wallet {
struct CoreRuntimeRecoveryTest {
 struct Result {qint64 readyMs{-1};int reads232{},invalidations{};bool readyAfter{};};
 static Result run(const QString& mode,int port,qint64 watchMs){
  QTemporaryDir temporary;need(temporary.isValid(),"temporary fixture unavailable");
  const auto root=temporary.path(),runtime=root+"/data/testnet/ui-runtime",data=root+"/data/testnet/QA";
  QDir().mkpath(runtime);QDir().mkpath(data+"/testnet/blocks");write(data+"/testnet/debug.log",{});
  QFile executable(QCoreApplication::applicationFilePath());need(executable.open(QIODevice::ReadOnly),"cannot read test executable");
  QCryptographicHash hash(QCryptographicHash::Sha256);need(hash.addData(&executable),"cannot hash test executable");
  const QJsonObject object{{"schema","pgn-core-deployment-2"},{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},{"wallet","QA"},
   {"executable",QCoreApplication::applicationFilePath()},{"executable_sha256",QString::fromLatin1(hash.result().toHex())},
   {"genesis_hash",Gold},{"data_directory",data},{"rpc_port",port},{"peer_port",port+1}};
  const auto profile=CoreProfile::fromJson(object);need(profile.validate(root).isEmpty(),"fixture profile invalid: "+profile.validate(root).toStdString());
  write(runtime+"/wallet-core.json",QJsonDocument(object).toJson(QJsonDocument::Compact));
  write(data+"/fake-mode",mode.toLatin1());
  CoreProfilePreparation prepared;prepared.profile=profile;prepared.digest=profile.executableSha256;
  Result result;
  {
   CoreRuntime core(root,nullptr,true,runtime);core.preparationForTest_=[prepared]{return prepared;};
   QElapsedTimer clock;CoreLinkState last{CoreLinkState::Starting};
   core.onLinkState=[&](CoreLinkState state,const QString&){last=state;if(state==CoreLinkState::Ready&&result.readyMs<0)result.readyMs=clock.elapsed();};
   clock.start();core.launch();
   while(clock.elapsed()<20000&&result.readyMs<0)settle(10);
   const auto until=clock.elapsed()+watchMs;
   while(clock.elapsed()<until)settle(20);
   result.readyAfter=last==CoreLinkState::Ready;
   write(data+"/fake-exit","1");
   QElapsedTimer stop;stop.start();
   while(stop.elapsed()<5000&&core.processId()!=0)settle(50);
   settle(200);
  }
  for(const auto& line:read(data+"/fake-calls.txt").split('\n')){
   if(line=="getblockhash [232]")++result.reads232;
   if(line.startsWith("invalidateblock "))++result.invalidations;
  }
  return result;
 }
};
}

int main(int argc,char** argv){
 QCoreApplication application(argc,argv);
 QString data;int port=0;
 for(int n=1;n<argc;++n){const QString value=QString::fromLocal8Bit(argv[n]);
  if(value.startsWith("-datadir="))data=value.mid(9);
  if(value.startsWith("-rpcport="))port=value.mid(9).toInt();}
 if(!data.isEmpty())return fakeCore(data,port);
 // BEFORE=1: only time the ordinary node (for a build of the code before robert-136).
 const bool before=qEnvironmentVariableIntValue("BEFORE")==1;
 try{
  using T=pgn::wallet::CoreRuntimeRecoveryTest;
  std::vector<qint64> real;
  for(int n=0;n<5;++n){
   const auto r=T::run("real",30121+2*n,before?0:3000);
   need(r.readyMs>=0,"ordinary node never reached Ready");
   real.push_back(r.readyMs);
   if(!before)need(r.reads232==1&&r.invalidations==0&&r.readyAfter,"ordinary node: block 232 read more than once, an invalidation, or Ready lost");
  }
  std::sort(real.begin(),real.end());
  std::cout<<(before?"AVANT":"APRES")<<" noeud ordinaire a la pointe, launch -> Ready (ms) :";
  for(auto v:real)std::cout<<" "<<v;std::cout<<" ; mediane "<<real[real.size()/2]<<"\n";
  if(!before){
   for(const QString mode:{QString("error28"),QString("cut"),QString("hang")}){
    const auto r=T::run(mode,30141+2*int(mode.size()),5000);
    std::cout<<"getblockhash 232 "<<mode.toStdString()<<" : Ready en "<<r.readyMs<<" ms, lectures 232 en 5 s apres Ready : "<<r.reads232
             <<", invalidateblock : "<<r.invalidations<<", toujours Ready : "<<r.readyAfter<<"\n";
    need(r.readyMs>=0&&r.readyMs<=real[real.size()/2]+4000,"Ready delayed more than a few seconds when block 232 cannot be read ("+mode.toStdString()+")");
    // Qt sends a request once more by itself when the connection it was using is cut: two reads, never a third.
    need(r.invalidations==0&&r.reads232>=1&&r.reads232<=(mode=="cut"?2:1)&&r.readyAfter,"failed read caused an action, a retry storm or lost Ready ("+mode.toStdString()+")");
   }
   const auto fork=T::run("fork",30161,2000);
   std::cout<<"fourche : Ready en "<<fork.readyMs<<" ms, invalidateblock : "<<fork.invalidations<<"\n";
   need(fork.readyMs>=0&&fork.invalidations==1,"fork was not invalidated exactly once before Ready");
  }
  std::cout<<"PASS "<<assertions<<" startup-ready assertions; fake loopback Core RPC, no real Core\n";
 }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;}
}
