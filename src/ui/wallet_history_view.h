#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/exact_rpc_money.h"
#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTableWidget>
#include <QScrollBar>
#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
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
// Replaced while it waited: another version of it, or another payment, holds its coins at this node. It may still be the
// one that arrives, so it is not deep.
inline bool walletEntryReplaced(const QJsonObject& row){
 return row.value("confirmations").toInteger()==0&&(!row.value("mempoolconflicts").toArray().isEmpty()||!row.value("replaced_by_txid").toString().isEmpty());
}
// It moved no coin and never will: given up in the wallet, replaced by another payment, or a reward the chain left behind.
inline bool walletEntryVoid(const QJsonObject& row){
 return row.value("confirmations").toInteger()<0||row.value("abandoned").toBool()||row.value("category")=="orphan"||walletEntryReplaced(row);
}
// The other payments this one shares its coins with, as Core names them.
inline QStringList walletEntryRivals(const QJsonObject& row){
 QStringList all;for(const auto* key:{"walletconflicts","mempoolconflicts"})for(const auto& one:row.value(key).toArray())if(!all.contains(one.toString()))all.append(one.toString());
 return all;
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
 if(walletEntryReplaced(row)||row.contains("faster"))return QStringLiteral("Replaced");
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
// One entry, read once: what the table shows, what the search looks in and what the filters ask. It is made on any thread.
struct WalletHistoryRow {
 QJsonObject entry;QString identity,name,script,search;qint64 when{};WalletEntryKind kind{};bool internal{};
 QDate day{}; // of this computer; none: the time is unknown
};
// Date, type, address or name and note, amount, state.
inline QStringList walletHistoryCells(const WalletHistoryRow& line){
 const auto& row=line.entry;const auto category=row.value("category").toString(),address=row.value("address").toString(),note=row.value("note").toString();QString type=category;
 if(category=="send")type=line.internal?"Self-transfer · sent":"Sent";
 else if(category=="receive")type=line.internal?"Self-transfer · received":"Received";
 else if(category=="generate")type="Mining reward";
 else if(category=="immature")type="Immature reward";
 else if(category=="orphan")type="Orphaned reward";
 const auto amount=wallet::exactAtomicField(row,"amount");
 // The name and what the user wrote about it; without them the address, whole. The panel beside always gives it.
 const auto given=line.name.isEmpty()?row.value("label").toString():line.name,name=row.value("payee_probable").toBool()?"Probably "+(given.isEmpty()?address:given):given;
 const auto label=name.isEmpty()||note.isEmpty()?name+note:name+" · "+note;
 return {line.when?QDateTime::fromSecsSinceEpoch(line.when).toLocalTime().toString("yyyy-MM-dd HH:mm:ss"):QString("Time unavailable"),type,label.isEmpty()?address:label,amount?walletSignedAmount(*amount):QString("—"),walletEntryState(row)};
}
// The entries of a wallet, newest first. nameOf: the name the user gave to an address, shown first; it is asked once for
// each address, and so is its script, since a miner receives everything on a few.
inline std::vector<WalletHistoryRow> walletHistoryRows(const std::vector<QJsonObject>& entries,const std::function<QString(const QString&)>& nameOf={},const std::function<QString(const QString&)>& scriptOf={}){
 std::vector<WalletHistoryRow> rows;rows.reserve(entries.size());QSet<QString> sends,receives;QHash<QString,std::pair<QString,QString>> known;
 for(const auto& entry:entries){
  const auto output=walletHistoryOutput(entry),category=entry.value("category").toString(),address=entry.value("address").toString();
  if(!entry.value("txid").toString().isEmpty()){if(category=="send")sends.insert(output);if(category=="receive")receives.insert(output);}
  if(!known.contains(address))known.insert(address,address.isEmpty()?std::pair<QString,QString>{}:std::pair<QString,QString>{nameOf?nameOf(address):QString(),scriptOf?scriptOf(address):QString()});
  const auto who=known.value(address);
  rows.push_back({entry,output+":"+category,who.first,who.second,{},walletHistoryTime(entry),walletEntryKind(entry),false});
 }
 std::stable_sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){
  if(a.when!=b.when)return a.when>b.when;
  const auto at=a.entry.value("txid").toString(),bt=b.entry.value("txid").toString();if(at!=bt)return at<bt;
  const auto av=a.entry.value("vout").toInteger(),bv=b.entry.value("vout").toInteger();if(av!=bv)return av<bv;
  return a.entry.value("category").toString()<b.entry.value("category").toString();
 });
 QDate day;qint64 first=0,next=0;
 for(auto& row:rows){
  const auto output=row.identity.left(row.identity.lastIndexOf(':'));
  row.internal=sends.contains(output)&&receives.contains(output);
  // They come in order: the calendar is asked once a day, not once an entry.
  if(row.when&&(row.when<first||row.when>=next)){day=QDateTime::fromSecsSinceEpoch(row.when).toLocalTime().date();first=day.startOfDay().toSecsSinceEpoch();next=day.addDays(1).startOfDay().toSecsSinceEpoch();}
  if(row.when)row.day=day;
  row.search=QString(walletHistoryCells(row).join(' ')+' '+row.entry.value("address").toString()+' '+row.entry.value("txid").toString()+' '+row.entry.value("label").toString()+' '+row.entry.value("note").toString()).toLower();
 }
 return rows;
}
// The cells written while it lives are told to the table once, at the end: told one by one, each of them makes it measure
// its columns again, and ten thousand entries stopped the window for minutes.
class QuietCells {
public:
 explicit QuietCells(QTableWidget* table):model_(table->model()),was_(model_->blockSignals(true)){}
 ~QuietCells(){model_->blockSignals(was_);if(!was_&&model_->rowCount()&&model_->columnCount())emit model_->dataChanged(model_->index(0,0),model_->index(model_->rowCount()-1,model_->columnCount()-1));}
 QuietCells(const QuietCells&)=delete;QuietCells& operator=(const QuietCells&)=delete;
private:
 QAbstractItemModel* model_;bool was_;
};
// Puts these rows on screen, and only these; the entry that was chosen stays chosen when it is among them.
inline void fillWalletHistory(QTableWidget* table,const std::vector<const WalletHistoryRow*>& rows){
 const int scroll=table->verticalScrollBar()->value();QString selected;
 if(table->currentRow()>=0&&table->item(table->currentRow(),0))selected=table->item(table->currentRow(),0)->data(HistoryIdentity).toString();
 table->setUpdatesEnabled(false);table->setRowCount(int(rows.size()));int selectedRow=-1;
 {const QuietCells quiet(table);
 for(int i=0;i<int(rows.size());++i){const auto& line=*rows[size_t(i)];const auto& row=line.entry;const auto cells=walletHistoryCells(line);
  QString tooltip="Transaction: "+row.value("txid").toString();if(line.when)tooltip+="\nUTC: "+QDateTime::fromSecsSinceEpoch(line.when).toUTC().toString(Qt::ISODate);if(const auto fee=wallet::exactAtomicField(row,"fee"))tooltip+="\nFee: "+shownMoney(wallet::formatAtomicPgn(*fee));if(line.internal)tooltip+="\nCore reports the debit and credit separately; both entries are retained.";
  for(int c=0;c<cells.size();++c){auto* item=table->item(i,c);if(!item){item=new QTableWidgetItem;table->setItem(i,c,item);}if(item->text()!=cells[c])item->setText(cells[c]);item->setToolTip(tooltip);if(c==0){item->setData(HistoryWhen,line.when);item->setData(HistoryIdentity,line.identity);item->setData(HistoryKind,int(line.kind));item->setData(HistorySearch,line.search);item->setData(HistoryEntry,row);}
   if(c==3){item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);item->setForeground(walletEntryColor(row));}
   if(c==4)item->setForeground(row.value("confirmations").toInteger()<1?QColor("#ffad4a"):QColor("#9fc4c4"));}
  if(line.identity==selected)selectedRow=i;
 }}
 if(selectedRow>=0)table->selectRow(selectedRow);table->verticalScrollBar()->setValue(scroll);table->setUpdatesEnabled(true);
}
inline bool presentWalletHistory(QTableWidget* table,const QJsonArray& input,const std::function<QString(const QString&)>& nameOf={}){
 std::vector<QJsonObject> entries;for(const auto& value:input){if(!value.isObject())return false;entries.push_back(value.toObject());}
 const auto rows=walletHistoryRows(entries,nameOf);std::vector<const WalletHistoryRow*> all;for(const auto& row:rows)all.push_back(&row);
 fillWalletHistory(table,all);return true;
}
// The Core wallet is read again at each block, and a long history does not change below its first pages: once a whole page
// is known and deep, the entries read before are kept, and their confirmations follow from the height of their block.
// Nothing: an older entry may still change, and must be read.
struct WalletHistoryJoin {std::vector<QJsonObject> entries;QSet<QString> known;};
inline QString walletHistoryIdentity(const QJsonObject& row){return walletHistoryOutput(row)+":"+row.value("category").toString();}
inline bool walletHistoryDeep(const QJsonObject& row){return (walletEntryVoid(row)&&!walletEntryReplaced(row))||row.value("confirmations").toInteger()>WalletRewardConfirmations;}
inline std::optional<WalletHistoryJoin> joinWalletHistory(const std::vector<QJsonObject>& fresh,const std::vector<QJsonObject>& former){
 QHash<QString,const QJsonObject*> read;qint64 tip=0;bool same=false;
 for(const auto& row:fresh){read.insert(walletHistoryIdentity(row),&row);if(const auto deep=row.value("confirmations").toInteger();deep>0&&row.value("blockheight").isDouble())tip=std::max(tip,row.value("blockheight").toInteger()+deep-1);}
 WalletHistoryJoin joined{fresh,{}};joined.entries.reserve(former.size()+fresh.size());
 for(const auto& row:former){
  const auto identity=walletHistoryIdentity(row);
  if(const auto again=read.constFind(identity);again!=read.cend()){
   if(walletHistoryDeep(row)&&!walletEntryVoid(row)){if((*again)->value("blockhash")!=row.value("blockhash"))return {};same=true;}
   continue;
  }
  if(!walletHistoryDeep(row))return {};
  joined.known.insert(identity);joined.entries.push_back(row);
  if(walletEntryVoid(row))continue;
  if(!row.value("blockheight").isDouble())return {};
  if(const auto deep=tip-row.value("blockheight").toInteger()+1;deep!=row.value("confirmations").toInteger())joined.entries.back().insert("confirmations",deep);
 }
 if(!same||!tip)return {};
 for(auto it=read.cbegin();it!=read.cend();++it)joined.known.insert(it.key());
 return joined;
}
}
