// Task 82: the optional wallet folder of a node profile (Core -walletdir).
// It is read only from deployment-3 profiles, must be absolute, must sit beside
// the chain folder (never inside it, never around it) and outside the
// application folder, and it is part of the ownership binding.
#include "wallet/core_profile.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 QTemporaryDir temp;if(!temp.isValid())return 2;
 int checks=0;
 const auto fail=[&](int code,const char* what){std::cerr<<"FAIL "<<code<<": "<<what<<"\n";return code;};
 const QString product=temp.filePath("application"),home=temp.filePath("home");
 const QString chain=home+"/chain/aaaaaaaaaaaaaaaa",wallets=home+"/wallet/aaaaaaaaaaaaaaaa";
 if(!QDir().mkpath(product+"/Core")||!QDir().mkpath(chain))return 3;
 const QString executable=product+"/Core/pgn-core-qt.exe";
 {QFile file(executable);if(!file.open(QIODevice::WriteOnly)||file.write("fixture, never executed")<=0)return 4;}
 const QJsonObject base{{"schema","pgn-core-deployment-3"},{"product","PGN Core"},{"chain","test"},
  {"genesis_hash",QString(64,'a')},{"executable",executable},{"executable_sha256",QString(64,'0')},
  {"data_directory",chain},{"approved_data_directory",chain},{"data_directory_origin","user_setup"},
  {"create_wallet",false},{"wallet","gold"},{"rpc_port",28401},{"peer_port",28402}};

 // Reading.
 auto json=base;json.insert("wallet_directory",wallets);
 auto profile=pgn::wallet::CoreProfile::fromJson(json);++checks;
 if(profile.genesisHash!=QString(64,'a')||profile.walletDirectory!=wallets)return fail(10,"deployment-3 wallet folder not read");
 ++checks;if(!pgn::wallet::CoreProfile::fromJson(base).walletDirectory.isEmpty())return fail(11,"wallet folder invented for an older profile");
 auto relative=base;relative.insert("wallet_directory","wallet/aaaa");++checks;
 if(!pgn::wallet::CoreProfile::fromJson(relative).genesisHash.isEmpty())return fail(12,"relative wallet folder accepted");
 auto number=base;number.insert("wallet_directory",7);++checks;
 if(!pgn::wallet::CoreProfile::fromJson(number).genesisHash.isEmpty())return fail(13,"non-text wallet folder accepted");
 auto older=base;older["schema"]="pgn-core-deployment-2";older.insert("wallet_directory",wallets);++checks;
 if(!pgn::wallet::CoreProfile::fromJson(older).genesisHash.isEmpty())return fail(14,"wallet folder accepted outside deployment-3");

 // Validation: beside the chain behaves exactly like no wallet folder at all.
 const auto baseline=pgn::wallet::CoreProfile::fromJson(base).validate(product);
 ++checks;if(!baseline.isEmpty()){std::cerr<<baseline.toStdString()<<"\n";return fail(19,"fixture profile is not valid");}
 ++checks;if(profile.validate(product)!=baseline)return fail(20,"a wallet folder beside the chain changed validation");
 const auto with=[&](const QString& folder){auto p=profile;p.walletDirectory=folder;return p.validate(product);};
 ++checks;if(!with(chain+"/testnet/wallets").contains("beside the chain"))return fail(21,"wallet folder inside the chain accepted");
 ++checks;if(!with(chain).contains("beside the chain"))return fail(22,"wallet folder equal to the chain accepted");
 ++checks;if(!with(home+"/chain").contains("beside the chain"))return fail(23,"wallet folder around the chain accepted");
 ++checks;if(!with(product+"/wallets").contains("application folder"))return fail(24,"wallet folder inside the application accepted");
 ++checks;if(!with("wallet/aaaa").contains("absolute"))return fail(25,"relative wallet folder validated");
 {QFile file(home+"/not-a-folder");if(!file.open(QIODevice::WriteOnly)||file.write("x")<=0)return 5;}
 ++checks;if(!with(home+"/not-a-folder").contains("not a directory"))return fail(26,"a file accepted as the wallet folder");
 ++checks;if(with(home+"/wallet/new-and-absent")!=baseline)return fail(27,"an absent wallet folder beside the chain refused");

 // Ownership binding: present only when set, cleaned.
 ++checks;if(pgn::wallet::coreOwnershipBinding(profile,42,"1").value("wallet_directory").toString()!=QDir::cleanPath(wallets))return fail(30,"binding lacks the wallet folder");
 ++checks;if(pgn::wallet::coreOwnershipBinding(pgn::wallet::CoreProfile::fromJson(base),42,"1").contains("wallet_directory"))return fail(31,"binding invents a wallet folder");
 std::cout<<"PASS node profile wallet folder: read from deployment-3 only, absolute, beside the chain, outside the application, bound to ownership; checks="<<checks<<"\n";
 return 0;
}
