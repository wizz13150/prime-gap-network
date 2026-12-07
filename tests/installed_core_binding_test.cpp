#include "wallet/installed_core_binding.h"
#include "wallet/setup_selection.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QJsonArray>
#include <iostream>
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);QTemporaryDir t;if(!t.isValid())return 1;
 const auto root=t.filePath("app"),profile=t.filePath("config/wallet-core.json");QDir().mkpath(root+"/Core");QDir().mkpath(t.filePath("config"));
 const QByteArray bytes("INERT CORE NOT EXECUTED");QFile image(root+"/Core/pgn-core.exe");if(!image.open(QIODevice::WriteOnly))return 2;image.write(bytes);image.close();image.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);
 const auto hash=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
 QJsonObject deployment{{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},{"executable","pgn-core.exe"},{"executable_sha256",hash},{"genesis_hash",QString(64,'a')},{"rpc_port",48972},{"peer_port",48973}};
 QFile manifest(root+"/Core/core-template.json");if(!manifest.open(QIODevice::WriteOnly))return 3;manifest.write(QJsonDocument(QJsonObject{{"schema","PGN_CORE_BUNDLE_V1"},{"deployment",deployment},{"files",QJsonArray{QJsonObject{{"path","pgn-core.exe"},{"bytes",bytes.size()},{"sha256",hash}}}}}).toJson());manifest.close();
 if(pgn::wallet::installedCoreBinding(root,profile,true).program.isEmpty()||QFileInfo::exists(profile))return 4;
 const auto oldDefault=pgn::wallet::defaultCoreDataDirectory();const auto fresh=pgn::wallet::defaultCoreDataDirectory(QString(64,'a'));
 if(fresh==oldDefault||!fresh.endsWith("chain/aaaaaaaaaaaaaaaa")||QFileInfo::exists(fresh))return 13;
 if(pgn::wallet::defaultCoreDataDirectory("invalid")!=oldDefault)return 14;
 // The folder Beta 69 suggested is still known, read-only, to find an old wallet.
 if(!pgn::wallet::legacyCoreDataDirectory(QString(64,'a')).endsWith("networks/aaaaaaaaaaaaaaaa"))return 15;
 if(!pgn::wallet::installedCoreBinding(root,profile,false).program.isEmpty())return 5;
 QFile explicitProfile(profile);if(!explicitProfile.open(QIODevice::WriteOnly))return 6;explicitProfile.write("{bad json");explicitProfile.close();
 if(!pgn::wallet::installedCoreBinding(root,profile,true).program.isEmpty())return 7;
 explicitProfile.open(QIODevice::WriteOnly);explicitProfile.write(QJsonDocument(QJsonObject{{"executable",root+"/missing.exe"}}).toJson());explicitProfile.close();
 if(!pgn::wallet::installedCoreBinding(root,profile,true).program.isEmpty())return 8;
 explicitProfile.remove();image.remove();if(!pgn::wallet::installedCoreBinding(root,profile,true).program.isEmpty())return 9;
 const auto wallet=t.filePath("old-node/testnet/wallets/Rob");QDir().mkpath(wallet);QFile key(wallet+"/wallet.dat");key.open(QIODevice::WriteOnly);key.write("PRESERVE");key.close();
 const auto error=pgn::wallet::validateWalletSetup({wallet,"Rob",true},root);if(!error.contains("wallet folder")||!error.contains("unchanged"))return 10;
 if(pgn::wallet::validateWalletSetup({wallet,"Rob",false},root).isEmpty())return 11;
 key.open(QIODevice::ReadOnly);if(key.readAll()!="PRESERVE")return 12;
 {
  // Light Miner mode (no wallet profile): naming the installed Core for the
  // versions view runs on the UI thread at startup and after each use of the
  // updates dialog, so it must not read the Core files. Starting Core still
  // requires every fingerprint, and a tampered file is still refused there.
  const auto light=t.filePath("light");QDir().mkpath(light+"/Core");const auto lightProfile=t.filePath("light-config/wallet-core.json");
  QByteArray large(48*1024*1024,'\x11');large.replace(0,23,"INERT CORE NOT EXECUTED");
  QFile core(light+"/Core/pgn-core.exe");if(!core.open(QIODevice::WriteOnly)||core.write(large)!=large.size())return 15;core.close();
  core.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);
  const auto largeHash=QString::fromLatin1(QCryptographicHash::hash(large,QCryptographicHash::Sha256).toHex());
  auto lightDeployment=deployment;lightDeployment.insert("executable_sha256",largeHash);
  QFile lightManifest(light+"/Core/core-template.json");if(!lightManifest.open(QIODevice::WriteOnly))return 16;
  lightManifest.write(QJsonDocument(QJsonObject{{"schema","PGN_CORE_BUNDLE_V1"},{"deployment",lightDeployment},{"files",QJsonArray{QJsonObject{{"path","pgn-core.exe"},{"bytes",large.size()},{"sha256",largeHash}}}}}).toJson());lightManifest.close();
  auto& statistics=pgn::update::codeFileDigestStatistics();const auto hashed=statistics.hashedBytes.load();
  const auto binding=pgn::wallet::installedCoreBinding(light,lightProfile,true);
  if(binding.program.isEmpty()||binding.genesis!=QString(64,'a')||statistics.hashedBytes.load()!=hashed)return 17;
  if(!pgn::wallet::readCoreBundle(light,"test").error.isEmpty()||statistics.hashedBytes.load()-hashed<large.size())return 18;
  if(!core.open(QIODevice::ReadWrite)||!core.seek(large.size()/2)||core.write("X",1)!=1)return 19;core.close();
  if(pgn::wallet::readCoreBundle(light,"test").error.isEmpty())return 20;          // Launch path refuses tampering.
  if(!core.open(QIODevice::Append)||core.write("X",1)!=1)return 21;core.close();
  if(!pgn::wallet::installedCoreBinding(light,lightProfile,true).program.isEmpty())return 22; // Size change is visible without hashing.
 }
 std::cout<<"PASS unconfigured bundled Core inventory without reading Core files; network mismatch, invalid explicit profile, missing executable fail closed; tampered Core refused before launch; wallet-subfolder diagnosis preserves keys\n";
}
