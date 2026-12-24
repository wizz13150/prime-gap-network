#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/exact_rpc_money.h"
#include <QColor>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTableWidget>
#include <QScrollBar>
#include <algorithm>
#include <functional>
#include <vector>
namespace pgn::ui {
// PGN Core exposes the three-argument label/count/skip API. In particular,
// Bitcoin's optional fourth include-watch-only argument is not supported.
inline QJsonArray walletHistoryParameters(int skip=0,int count=100){return {"*",std::max(1,count),std::max(0,skip)};}
// A coinbase output is spendable from its 101st confirmation (Core: COINBASE_MATURITY 100).
inline constexpr int WalletRewardConfirmations=101;
enum class WalletEntryKind {Other=0,Received,Sent,Reward};
// Data of the first cell of a row: when, identity, kind, text searched, and the entry itself.
enum WalletHistoryRole {HistoryWhen=Qt::UserRole,HistoryIdentity,HistoryKind,HistorySearch,HistoryEntry};
inline WalletEntryKind walletEntryKind(const QJsonObject& row){
 const auto category=row.value("category").toString();
 return category=="send"?WalletEntryKind::Sent:category=="receive"?WalletEntryKind::Received:
  category=="generate"||category=="immature"||category=="orphan"?WalletEntryKind::Reward:WalletEntryKind::Other;
}
// A received sum carries its plus: the direction is read without the colour (bitcoin.design, activity).
inline QString walletSignedAmount(qint64 atomic){return (atomic>0?QStringLiteral("+"):QString())+wallet::formatAtomicPgn(atomic);}
// It moved no coin and never will: given up in the wallet, replaced by another payment, or a reward the chain left behind.
inline bool walletEntryVoid(const QJsonObject& row){
 return row.value("confirmations").toInteger()<0||row.value("abandoned").toBool()||row.value("category")=="orphan";
}
// Core repeats the whole fee of a transaction on each of its recipients: it is counted at the first one.
inline qint64 walletFeeOnce(const QJsonObject& row,QSet<QString>& charged){
 const auto txid=row.value("txid").toString(),fee=QStringLiteral("fee");
 if(walletEntryVoid(row)||charged.contains(txid))return 0;
 const auto paid=wallet::exactAtomicField(row,fee);if(paid&&!txid.isEmpty())charged.insert(txid);
 return paid.value_or(0);
}
inline QString walletEntryState(const QJsonObject& row){
 const auto confirmations=row.value("confirmations").toInteger();
 if(row.value("abandoned").toBool())return QStringLiteral("Abandoned");
 if(confirmations<0)return QStringLiteral("Conflicted");
 if(row.value("category")=="orphan")return QStringLiteral("Orphaned");
 if(confirmations==0)return QStringLiteral("Unconfirmed");
 if(row.value("category")=="immature")return QStringLiteral("Matures: %1 of %2").arg(confirmations).arg(WalletRewardConfirmations);
 return QStringLiteral("Confirmed · %1").arg(confirmations);
}
// Received in the accent, still to come in amber or quiet, sent plain: never red, which is for errors.
inline QColor walletEntryColor(const QJsonObject& row){
 const auto confirmations=row.value("confirmations").toInteger();const auto kind=walletEntryKind(row);
 if(walletEntryVoid(row))return QColor("#6f9296");
 if(row.value("category")=="immature")return QColor("#9fc4c4");
 if(confirmations==0)return QColor("#ffad4a");
 return kind==WalletEntryKind::Received||kind==WalletEntryKind::Reward?QColor("#69efc5"):QColor("#e8fffb");
}
inline qint64 walletHistoryTime(const QJsonObject& row){
 for(const auto* key:{"time","timereceived","blocktime"}){
  const auto value=row.value(key).toInteger(-1);
  if(value>0&&value<=253402300799LL)return value;
 }
 return 0;
}
inline QString walletHistoryOutput(const QJsonObject& row){return row.value("txid").toString()+":"+QString::number(row.value("vout").toInteger(-1))+":"+row.value("address").toString();}
// nameOf: the name the user gave to an address, shown first; the address stays readable beside it.
inline bool presentWalletHistory(QTableWidget* table,const QJsonArray& input,const std::function<QString(const QString&)>& nameOf={}){
 std::vector<QJsonObject> rows;QSet<QString> sends,receives;
 for(const auto& value:input){if(!value.isObject())return false;const auto row=value.toObject();rows.push_back(row);const auto category=row.value("category").toString();if(!row.value("txid").toString().isEmpty()){if(category=="send")sends.insert(walletHistoryOutput(row));if(category=="receive")receives.insert(walletHistoryOutput(row));}}
 std::stable_sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){
  const auto at=walletHistoryTime(a),bt=walletHistoryTime(b);if(at!=bt)return at>bt;
  if(a.value("txid")!=b.value("txid"))return a.value("txid").toString()<b.value("txid").toString();
  if(a.value("vout")!=b.value("vout"))return a.value("vout").toInteger()<b.value("vout").toInteger();
  return a.value("category").toString()<b.value("category").toString();
 });
 const int scroll=table->verticalScrollBar()->value();QString selected;
 if(table->currentRow()>=0&&table->item(table->currentRow(),0))selected=table->item(table->currentRow(),0)->data(Qt::UserRole+1).toString();
 table->setUpdatesEnabled(false);table->setRowCount(int(rows.size()));int selectedRow=-1;
 for(int i=0;i<int(rows.size());++i){const auto& row=rows[size_t(i)];const auto when=walletHistoryTime(row);const auto instant=QDateTime::fromSecsSinceEpoch(when);const auto category=row.value("category").toString();const auto output=walletHistoryOutput(row);const bool internal=sends.contains(output)&&receives.contains(output);QString type=category;
  if(category=="send")type=internal?"Self-transfer · sent":"Sent";
  else if(category=="receive")type=internal?"Self-transfer · received":"Received";
  else if(category=="generate")type="Mining reward";
  else if(category=="immature")type="Immature reward";
  else if(category=="orphan")type="Orphaned reward";
  const auto amount=wallet::exactAtomicField(row,"amount");const auto address=row.value("address").toString(),known=nameOf&&!address.isEmpty()?nameOf(address):QString(),given=known.isEmpty()?row.value("label").toString():known,
   name=row.value("payee_probable").toBool()?"Probably "+(given.isEmpty()?address:given):given,note=row.value("note").toString();
  // The name and what the user wrote about it; without them the address, whole. The panel beside always gives it.
  const auto label=name.isEmpty()||note.isEmpty()?name+note:name+" · "+note;
  const QStringList cells{when?instant.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"):QString("Time unavailable"),type,label.isEmpty()?address:label,amount?walletSignedAmount(*amount):QString("—"),walletEntryState(row)};
  QString tooltip="Transaction: "+row.value("txid").toString();if(when)tooltip+="\nUTC: "+instant.toUTC().toString(Qt::ISODate);if(const auto fee=wallet::exactAtomicField(row,"fee"))tooltip+="\nFee: "+shownMoney(wallet::formatAtomicPgn(*fee));if(internal)tooltip+="\nCore reports the debit and credit separately; both entries are retained.";
  const auto identity=output+":"+category;
  for(int c=0;c<cells.size();++c){auto* item=table->item(i,c);if(!item){item=new QTableWidgetItem;table->setItem(i,c,item);}if(item->text()!=cells[c])item->setText(cells[c]);item->setToolTip(tooltip);if(c==0){item->setData(HistoryWhen,when);item->setData(HistoryIdentity,identity);item->setData(HistoryKind,int(walletEntryKind(row)));item->setData(HistorySearch,QString(cells.join(' ')+' '+address+' '+row.value("txid").toString()+' '+row.value("label").toString()+' '+row.value("note").toString()).toLower());item->setData(HistoryEntry,row);}
   if(c==3){item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);item->setForeground(walletEntryColor(row));}
   if(c==4)item->setForeground(row.value("confirmations").toInteger()<1?QColor("#ffad4a"):QColor("#9fc4c4"));}
  if(identity==selected)selectedRow=i;
 }
 if(selectedRow>=0)table->selectRow(selectedRow);table->verticalScrollBar()->setValue(scroll);table->setUpdatesEnabled(true);return true;
}
}
