#pragma once
#include "wallet/exact_rpc_money.h"
#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>
#include <QRegularExpression>
#include <cmath>
#include <optional>
namespace pgn::wallet {
struct CoreEpoch {
 qint64 pid{};QString birth;quint64 generation{};
 bool matches(const CoreEpoch& other)const{return pid>0&&!birth.isEmpty()&&pid==other.pid&&birth==other.birth&&generation==other.generation;}
};
struct CoreRpcResult {QJsonValue value;QString error;bool applicationError{};std::optional<int> applicationCode;};
// One block is the unit of the raw chain reads (the published-gap reader asks for one block
// at a time, 16 per batch), and Core refuses any block above MAX_BLOCK_SERIALIZED_SIZE bytes
// (consensus/consensus.h of the Core this node is built from). A transaction cannot be
// split across calls, so the bound for reading one is that of a block, not a larger guess:
// it does not grow with the chain. The coinbase of a Gold block carries the winning proof
// and the near-miss claims; the largest on the real chain (block 34) is 434,000 bytes.
inline constexpr qsizetype CoreMaxBlockBytes=2000000;  // MAX_BLOCK_SERIALIZED_SIZE, witness included
// getrawtransaction of one transaction as hex: a serialised transaction is at most
// as long as its block.
inline constexpr qsizetype CoreBlockTransactionResponseBytes=2*CoreMaxBlockBytes+1024;
// getblock with verbosity 1: the header fields plus one 64-digit id per transaction, and a
// valid transaction has at least 60 bytes (MIN_TRANSACTION_WEIGHT is 240 units, four a byte).
inline constexpr qsizetype CoreBlockIdListResponseBytes=(CoreMaxBlockBytes/60)*70+4096;
// A read passes `explicitLimit` only when its response is one block's worth of data.
// What a wallet answers grows with its rewards: a payment carries the whole first transaction of each Gold block it
// spends from, and a miner holds a coin of nearly every block. The bound is the one Core sets to a question (MAX_SIZE).
inline constexpr qsizetype CoreWalletResponseBytes=0x02000000;
inline qsizetype coreRpcResponseLimit(const QString& method,qsizetype explicitLimit=0){
 if(explicitLimit>0)return explicitLimit;
 for(const char* grows:{"walletcreatefundedpsbt","walletprocesspsbt","gettransaction","listunspent","listreceivedbyaddress"})
  if(method==QLatin1String(grows))return CoreWalletResponseBytes;
 // These native payloads have a512KiB server budget. The JSON-RPC envelope
 // adds its own result/id/error fields outside that payload.
 return method=="getpgnauditactivity"||method=="getpgnworkview"||method=="getpgnticketatlas"?524288+1024:262144;
}
inline CoreRpcResult decodeCoreRpcResponse(const QByteArray& bytes,const QString& expectedId,const QString& method={},qsizetype explicitLimit=0){
 if(bytes.size()>coreRpcResponseLimit(method,explicitLimit)||expectedId.isEmpty())return {{},"Core RPC response exceeds bound or request identity is missing"};
 QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes,&parse);
 if(parse.error!=QJsonParseError::NoError||!document.isObject())return {{},"Core RPC returned invalid JSON"};
 const auto object=document.object();
 // JSON-RPC2 success can omit error; legacy1 success includes null error.
 // Both must echo this unique string id and contain a result. Never turn an
 // actual RPC error, foreign id or unsupported protocol into a value.
 const bool v2=object.contains("jsonrpc");
 if(v2&&(!object.value("jsonrpc").isString()||object.value("jsonrpc").toString()!="2.0"))
  return {{},"Core RPC version mismatch"};
 if(!object.value("id").isString()||object.value("id").toString()!=expectedId)
  return {{},"Core RPC response identity/result/error mismatch"};
 if(object.contains("error")&&!object.value("error").isNull()){
  const auto failure=object.value("error").toObject();const auto code=failure.value("code");
  if(!code.isDouble()||!std::isfinite(code.toDouble())||code.toDouble()!=code.toInt()||!failure.value("message").isString()||
     object.contains("result")&&!object.value("result").isNull())return {{},"Core RPC error envelope invalid"};
  auto message=failure.value("message").toString().left(1000);message.replace(QRegularExpression("prv[0-9a-fA-F]{64}"),"[private key]");
  return {{},QString("Core RPC error (%1): %2").arg(code.toInt()).arg(message),true,code.toInt()};
 }
 if(!object.contains("result")||(!v2&&!object.contains("error")))return {{},"Core RPC response identity/result/error mismatch"};
 const auto exact=annotateExactRpcMoney(bytes,expectedId,method,object.value("result"));return {exact.value,exact.error};
}
inline bool verifiedRpcHttpError(const CoreRpcResult& decoded,int status){return decoded.applicationError&&(status==400||status==404||status==500);}
}
