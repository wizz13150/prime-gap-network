#pragma once
#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <algorithm>
namespace pgn::wallet {
// Horizon's console only reads (Fable audit of lots 141-142, 19 Dec 2026): a command that changes the node, the
// chain or the wallet, shows a private key, holds the Core for a long time or talks to the Work network is refused,
// and so is any name not listed here (hidden RPCs included). The wallet tab sends coins; Stop has its own button.
inline bool consoleCommandReads(const QString& method){
 static const QSet<QString> reads{
  "analyzepsbt","combinepsbt","combinerawtransaction","converttopsbt","createmultisig","createpsbt","createrawtransaction",
  "decodepsbt","decoderawtransaction","decodescript","deriveaddresses","enumeratesigners","estimatesmartfee",
  "getaddednodeinfo","getaddressesbylabel","getaddressinfo","getaddrmaninfo","getbalance","getbalances","getbestblockhash",
  "getblock","getblockchaininfo","getblockcount","getblockfilter","getblockhash","getblockheader","getblockstats",
  "getchainstates","getchaintips","getchaintxstats","getconnectioncount","getdeploymentinfo","getdescriptoractivity",
  "getdescriptorinfo","getdifficulty","gethdkeys","getindexinfo","getmemoryinfo","getmempoolancestors","getmempoolcluster",
  "getmempooldescendants","getmempoolentry","getmempoolinfo","getmininginfo","getnettotals","getnetworkinfo",
  "getnetworkminingpower","getnodeaddresses","getpeerinfo","getpgnauditactivity","getpgnauditevent",
  "getpgnauditpaymentstate","getpgnauditstate","getpgncoverage","getpgnexplorerview","getpgnleaderboard",
  "getpgnnetworkmetrics","getpgnparticipants","getpgnreports","getpgnstate","getpgnticketatlas","getpgnworkdutystatus",
  "getpgnworkpeers","getpgnworkview","getprioritisedtransactions","getprivatebroadcastinfo","getrawmempool",
  "getrawtransaction","getreceivedbyaddress","getreceivedbylabel","getrpcinfo","gettransaction","gettxout","gettxoutproof",
  "gettxspendingprevout","getwalletinfo","help","joinpsbts","listaddressgroupings","listbanned","listdescriptors",
  "listlabels","listlockunspent","listreceivedbyaddress","listreceivedbylabel","listsinceblock","listtransactions",
  "listunspent","listwalletdir","listwallets","ping","simulaterawtransaction","testmempoolaccept","uptime",
  "utxoupdatepsbt","validateaddress","verifymessage","verifytxoutproof"};
 return reads.contains(method);
}
inline QString validateConsoleCommand(const QString& method,const QByteArray& parameters){
 if(!QRegularExpression("^[a-z][a-z0-9_]{0,63}$").match(method).hasMatch())return "Enter a Core RPC method, for example getblockchaininfo";
 if(parameters.size()>65536)return "Parameters exceed the 64 KiB limit";
 QJsonParseError error;const auto parsed=QJsonDocument::fromJson(parameters,&error);
 if(error.error!=QJsonParseError::NoError||!parsed.isArray())return "Parameters must be a valid JSON array";
 if(!consoleCommandReads(method))
  return method+" is not available here: this console only reads. It never changes the node, the chain or the wallet, "
                "and never shows a private key";
 const auto args=parsed.array();
 // The two reads that can print private keys run only without that option.
 if(method=="listdescriptors"&&!args.isEmpty()&&!(args.at(0).isBool()&&!args.at(0).toBool()))
  return "listdescriptors runs here only without private keys (no argument, or false)";
 // No argument at all: an options object is read by Qt (last duplicate key wins) and by Core (first wins), so
 // {"private":true,"private":false} would pass here and print keys there (Fable audit, 19 Dec 2026).
 if(method=="gethdkeys"&&!args.isEmpty())
  return "gethdkeys runs here only without arguments (never with private keys)";
 return {};
}
// Validation never supplies the wire representation: retain the user's exact
// number tokens rather than serializing a QJson double back onto the network.
inline QByteArray consoleRpcEnvelope(const QString& requestId,const QString& method,const QByteArray& parameters){
 const QJsonObject prefix{{"jsonrpc","2.0"},{"id",requestId},{"method",method}};
 auto bytes=QJsonDocument(prefix).toJson(QJsonDocument::Compact);bytes.chop(1);
 return bytes+",\"params\":"+parameters+"}";
}
inline QString formatConsoleJson(const QByteArray& bytes){
 const auto raw=QString::fromUtf8(bytes);QString output;output.reserve(raw.size());
 int depth=0;bool quoted=false,escaped=false;
 const auto newline=[&]{output+='\n';output+=QString(std::min(depth,32)*2,' ');};
 for(const auto c:raw){
  if(quoted){output+=c;if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')quoted=false;continue;}
  if(c=='"'){quoted=true;output+=c;}
  else if(c=='{'||c=='['){output+=c;++depth;newline();}
  else if(c=='}'||c==']'){depth=std::max(0,depth-1);newline();output+=c;}
  else if(c==','){output+=c;newline();}
  else if(c==':')output+=QString(": ");
  else if(!c.isSpace())output+=c;
  if(output.size()>300000)return raw; // Exact compact response, never a partial value.
 }
 return output;
}
}
