#include "wallet/managed_core_profile.h"
#include "wallet/stable_core_program.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
using namespace pgn::wallet;
// The Core runs from one fixed verified copy, so Windows Firewall asks once per installation (19 Dec 2026).
static void need(bool value,const char* text){if(!value){std::cerr<<"FAIL "<<text<<'\n';std::exit(1);}}
static QByteArray get(const QString& path){QFile f(path);need(f.open(QIODevice::ReadOnly),"read fixture");return f.readAll();}
static void put(const QString& path,const QByteArray& bytes){QDir().mkpath(QFileInfo(path).absolutePath());QFile f(path);need(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"write fixture");need(f.write(bytes)==bytes.size(),"complete fixture write");}
static QString hash(const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
static QJsonObject bundle(const QString& root,const QByteArray& program,const QString& genesis){
    put(root+"/Core/pgn-core",program);put(root+"/Core/libhelper.dll","HELPER "+program);
    QJsonObject deployment{{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},{"executable","pgn-core"},
        {"executable_sha256",hash(program)},{"genesis_hash",genesis},{"rpc_port",30101},{"peer_port",30102}};
    put(root+"/Core/core-template.json",QJsonDocument(QJsonObject{{"schema","PGN_CORE_BUNDLE_V1"},{"deployment",deployment},
        {"files",QJsonArray{QJsonObject{{"path","pgn-core"},{"bytes",program.size()},{"sha256",hash(program)}},
                            QJsonObject{{"path","libhelper.dll"},{"bytes",program.size()+7},{"sha256",hash("HELPER "+program)}}}}}).toJson());
    deployment.insert("executable",QFileInfo(root+"/Core/pgn-core").canonicalFilePath());return deployment;
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);QTemporaryDir temp;need(temp.isValid(),"temporary root");
    const auto first=temp.filePath("cohorts/first"),second=temp.filePath("cohorts/second"),runtime=temp.filePath("profile"),data=temp.filePath("wallet-data");
    QDir().mkpath(runtime);QDir().mkpath(data);const auto genesis=QString(64,'b');
    const auto old=bundle(first,"FIRST INERT CORE",genesis);
#ifndef Q_OS_WIN
    need(stableCoreProgramRoot(first,runtime,"test")==first,"other systems keep the cohort program");
    std::cout<<"PASS stable core program: unchanged outside Windows\n";return 0;
#else
    const auto stable=QDir(runtime).filePath("program");
    need(stableCoreProgramRoot(first,runtime,"test")==stable,"first copy is made and used");
    need(readCoreBundle(stable,"test").error.isEmpty()&&get(stable+"/Core/pgn-core")=="FIRST INERT CORE"&&get(stable+"/Core/libhelper.dll")=="HELPER FIRST INERT CORE","copy is complete and verified");
    need(!QFileInfo::exists(runtime+"/program.new")&&!QFileInfo::exists(runtime+"/program.old"),"no working folder left");
    need(stableCoreProgramRoot(first,runtime,"test")==stable,"same bundle reuses the copy");
    // The profile still names the first cohort, as after every update before 19 Dec: it moves to the fixed copy.
    auto profile=old;profile.insert("schema","pgn-core-deployment-3");profile.insert("wallet","alice");
    profile.insert("data_directory",data);profile.insert("data_directory_origin","user_setup");
    profile.insert("approved_data_directory",data);profile.insert("create_wallet",false);profile.insert("peers",QJsonArray{"127.0.0.1:30103"});
    put(runtime+"/wallet-core.json",QJsonDocument(profile).toJson(QJsonDocument::Compact));
    put(data+"/wallets/alice/wallet.dat","DO NOT CHANGE WALLET");
    const auto absent=[](const CoreProfile&,const QJsonObject&){return CoreOwnerPresence::Absent;};
    const auto fixed=QFileInfo(stable+"/Core/pgn-core").canonicalFilePath();
    auto result=prepareManagedCoreProfile(first,runtime,"test",true,absent,stableCoreProgramRoot(first,runtime,"test"));
    need(result.error.isEmpty()&&result.profile.executable==fixed&&result.digest==hash("FIRST INERT CORE"),"profile moves to the fixed copy");
    const auto settled=get(runtime+"/wallet-core.json");
    result=prepareManagedCoreProfile(first,runtime,"test",true,absent,stableCoreProgramRoot(first,runtime,"test"));
    need(result.error.isEmpty()&&result.profile.executable==fixed&&get(runtime+"/wallet-core.json")==settled,"second start changes nothing");
    // An update brings a new Core in a new cohort: same path, new program.
    bundle(second,"SECOND INERT CORE",genesis);
    result=prepareManagedCoreProfile(second,runtime,"test",true,absent,stableCoreProgramRoot(second,runtime,"test"));
    need(result.error.isEmpty()&&result.profile.executable==fixed&&result.digest==hash("SECOND INERT CORE"),"update keeps the same path with the new program");
    need(QJsonDocument::fromJson(get(runtime+"/wallet-core.json")).object().value("executable_sha256").toString()==hash("SECOND INERT CORE"),"profile pins the new fingerprint");
    need(get(data+"/wallets/alice/wallet.dat")=="DO NOT CHANGE WALLET","wallet untouched");
    // A changed copy is never run: it is rebuilt from the verified bundle.
    put(stable+"/Core/pgn-core","TAMPERED CORE BYTES");
    need(stableCoreProgramRoot(second,runtime,"test")==stable&&get(stable+"/Core/pgn-core")=="SECOND INERT CORE","changed copy is rebuilt");
    // A bundle that fails its own check is never copied: the cohort answers, as before.
    put(second+"/Core/libhelper.dll","BROKEN");
    need(stableCoreProgramRoot(second,runtime,"test")==second&&get(stable+"/Core/pgn-core")=="SECOND INERT CORE","broken bundle leaves the copy alone");
    need(stableCoreProgramRoot(second,QString(),"test")==second,"no profile folder keeps the cohort");
    std::cout<<"PASS stable core program: one fixed verified copy, rebuilt only when the bundle changes\n";return 0;
#endif
}
