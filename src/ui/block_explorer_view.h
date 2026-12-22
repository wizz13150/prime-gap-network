#pragma once
// Block explorer of the wallet's 02 NETWORK page (Beta 137, redone from scratch on the earlier view's proven logic).
//
//   ┌ search: height · block hash · transaction ID · address · ticket ───────── [Blocks] [Rewards] ┐
//   │ cards: latest block · Gold blocks · coins issued · rosette pot · audit pot                    │
//   │ Blocks:  live list of blocks │ the selected block: height, Gold gap, what it paid, tabs       │
//   │ Rewards: every coin paid, ticket by ticket (Gold, rosettes, audits), "My miner" filter         │
//   └────────────────────────────────────────────────────────────────────────────────────────────────┘
// What the earlier view proved is kept: the latest request wins (generation tokens), a refresh keeps the selected
// block and the table items, amounts stay exact, pages never skip a block, a hash falls back to a transaction only on
// Core's missing-block answer, and the page turns vertical under 1120 px.
#include "wallet/core_runtime.h"
#include "wallet/currency_units.h"
#include "wallet/exact_rpc_money.h"
#include "wallet/explorer_projection.h"
#include "social/social_chain_gold.h"
#include "social/social_mining_operator.h"
#include "ui/block_rewards.h"
#include "ui/compute_lease_presentation.h"
#include "ui/reward_store.h"
#include "ui/waiting_rosettes.h"
#include "ui/gap_rosette.h"
#include "ui/loading_outline.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/render/chart_chip.h"
#include "ui/table_pager.h"
#include "ui/wallet_style.h"
#include <QElapsedTimer>
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QThreadPool>
#include <utility>
#include <atomic>
#include <memory>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <map>
namespace pgn::ui {
struct BlockExplorerServices {
 using Reply=std::function<void(QJsonObject,QString)>;
 using ValueReply=std::function<void(QJsonValue,QString)>;
 std::function<void(QString,Reply)> block;
 std::function<void(int,Reply)> height,page;
 std::function<void(QString,QString,Reply)> transaction;
 std::function<void(QString,int,Reply)> blockTransactions;
 std::function<void(QString,QString,int,Reply)> transactionPage;
 // Rewards and address search. Without them the explorer still lists and opens blocks and transactions.
 std::function<void(int,Reply)> coinbase;                 // {height, hash, previousblockhash, coinbase_hex}
 std::function<void(int,Reply)> tickets;                  // a getpgnworkview "tickets" page of 100 reports
 std::function<void(QString,QJsonArray,ValueReply)> call; // read-only Core reads: getblockheader, getblock, validateaddress, decodescript
 QString rewardsDirectory;                                // where the blocks already read are kept; empty keeps nothing
};
inline QString explorerAmountUnit(const QString& amount,const QString& unit){return amount=="—"||unit.isEmpty()?QString("—"):amount+" "+unit;}
inline QString explorerAtomicAmount(QString value,const QString& unit="PGN"){bool okay{};const auto atomic=value.toLongLong(&okay);if(!okay||QString::number(atomic)!=value||atomic<0)return "—";const auto text=wallet::formatAtomicPgn(atomic,true);return explorerAmountUnit(text,unit);}
// A hash cut in its middle, as every explorer shows it: the start and the end are what people compare.
inline QString explorerShortHash(const QString& hash,int keep=8){return hash.size()<=2*keep+1?hash:hash.left(keep)+QStringLiteral("…")+hash.right(keep);}
inline QString explorerAge(qint64 seconds,qint64 now=QDateTime::currentSecsSinceEpoch()){
 const auto age=std::max<qint64>(0,now-seconds);
 if(age<60)return QStringLiteral("just now");
 if(age<3600)return QString("%1 min ago").arg(age/60);
 if(age<86400)return QString("%1 h %2 min ago").arg(age/3600).arg(age%3600/60,2,10,QChar('0'));
 return QString("%1 d %2 h ago").arg(age/86400).arg(age%86400/3600);
}
inline QString explorerScientific(const QString& digits){
 if(digits.isEmpty())return QStringLiteral("—");
 QString mantissa=digits;while(mantissa.size()>1&&mantissa.endsWith('0'))mantissa.chop(1);
 if(mantissa.size()>7)mantissa=mantissa.left(7);
 return mantissa.left(1)+(mantissa.size()>1?"."+mantissa.mid(1):QString())+QString("e%1").arg(digits.size()-1);
}
inline QIcon rewardIcon(rewards::Kind kind){
 if(kind==rewards::Kind::Quadrigantium)return quadrigantiumRosetteIcon();
 if(kind==rewards::Kind::Audit)return {};
 return gapRosetteIcon(rewards::kindTier(kind),false);
}

// Silver, Bronze and Rust rosettes a block paid: one small coloured rosette and a count each.
class RosetteCountDelegate final:public QStyledItemDelegate {
public:
 using QStyledItemDelegate::QStyledItemDelegate;
 void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
  QStyleOptionViewItem plain(option);initStyleOption(&plain,index);plain.text.clear();plain.icon={};
  // The table's own style, so its cell rules (column separator, chosen row) also hold in this column.
  (option.widget?option.widget->style():QApplication::style())->drawControl(QStyle::CE_ItemViewItem,&plain,p,option.widget);
  const auto counts=index.data(Qt::UserRole+1).toList();
  if(counts.size()<3){QStyledItemDelegate::paint(p,option,index);return;}
  p->save();p->setRenderHint(QPainter::Antialiasing);int x=option.rect.left()+8;const int y=option.rect.center().y();
  const MeritTier tiers[]{MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};bool any=false;
  for(int i=0;i<3;++i){const int n=counts[i].toInt();if(n<=0)continue;any=true;
   gapRosetteIcon(tiers[i],false).paint(p,QRect(x,y-9,15,18));x+=17;
   p->setPen(QColor("#e8fffb"));const auto text=QString::number(n);p->drawText(QRect(x,option.rect.top(),28,option.rect.height()),Qt::AlignVCenter|Qt::AlignLeft,text);
   x+=QFontMetrics(p->font()).horizontalAdvance(text)+10;}
  if(!any){p->setPen(QColor("#6f9296"));p->drawText(option.rect.adjusted(8,0,0,0),Qt::AlignVCenter|Qt::AlignLeft,QStringLiteral("—"));}
  // Robert 20 Dec 2026: the coins the rosettes received, after their counts.
  else if(counts.size()>3&&!counts[3].toString().isEmpty()){p->setPen(QColor("#9fc5c8"));
   p->drawText(QRect(x,option.rect.top(),option.rect.right()-x-6,option.rect.height()),Qt::AlignVCenter|Qt::AlignRight,counts[3].toString());}
  p->restore();
 }
};

class BlockExplorerView final:public QWidget {
    BlockExplorerServices services_;QString unit_;quint64 detailGeneration_{},pageGeneration_{},rewardsGeneration_{},searchGeneration_{};bool detailBusy_{},splitInitialized_{},rewardsWanted_{},rowOpened_{};
    QSplitter* body_{};QStackedWidget* stack_{};QLabel *status_,*summary_,*chainHeight_,*goldHeight_,*minted_,*tipHeight_,*tipAge_,*rosettePot_,*auditPot_,*detailTitle_,*detailSubtitle_,*detailIcon_;
    QFrame* coordinationCard_{};QPushButton *previous_,*next_,*copy_;QLineEdit* search_;QTableWidget *blocks_,*transactions_,*blockRewards_,*rewards_;QTreeWidget *overview_,*outputs_;QTabWidget* details_;
    QLabel* detailPageLabel_;QPushButton *detailPrevious_,*detailNext_,*older_,*newer_;ChartChip *blocksMode_,*rewardsMode_,*allMiners_,*myMiner_,*queryChip_;QLabel *rewardsSummary_,*rewardsProgress_,*blockRewardsNote_;
    QGridLayout* factsGrid_{};QVector<QPair<QLabel*,QLabel*>> facts_;
    QJsonObject selected_,selectedTransaction_,snapshot_;int pageTop_{-1},listedTop_{-1};bool followLatest_{true};
    // Alex 20 Dec 2026: the same pager as tab 02 (TablePager), one page = one Core block page.
    static constexpr int BlockPageRows=25;int fillTip_{-1};TablePager* blockPager_{};QLabel* blockPageTotal_{};
    // Rewards, read block after block from 1 to the tip.
    struct RewardState { std::optional<rewards::Policy> policy;std::unique_ptr<rewards::Ledger> ledger;
        int tip{-1};QString genesis;bool reading{},ticketsRead{},retried{},fresh{},restored{};QString problem;int ticketOffset{};
        QElapsedTimer problemAt; };  // a problem is retried 30 s later, never kept for good (Fable audit of lots 141-142)
    RewardState rw_;QHash<QString,QString> addresses_;QSet<QString> addressPending_;bool mineLookup_{};QString mineScript_,mineAddress_,queryScript_,queryLabel_,queryTicket_;
    rewards::Kind kindFilter_{};bool kindFiltered_{};
    static constexpr int RewardRowsShown=2000;

    // ---- Transactions (kept from the earlier view) ----
    void transactionCells(int row,const QStringList& cells){
        for(int c=0;c<cells.size();++c){auto* item=new QTableWidgetItem(cells[c]);item->setToolTip(cells[c]);if(c!=1)item->setTextAlignment(c==0?Qt::AlignCenter:Qt::AlignRight|Qt::AlignVCenter);else item->setFont(QFont("Consolas"));transactions_->setItem(row,c,item);}
    }
    void transaction(int row){
        if(!selectedTransaction_.isEmpty()){transactionDetails(selectedTransaction_);return;}
        outputs_->clear();const auto txs=selected_.value("tx").toArray();if(row<0||row>=txs.size())return;const auto tx=txs[row].toObject();if(!tx.contains("vout")){rowOpened_=true;inspectTransaction(tx.value("txid").toString(),selected_.value("hash").toString());return;}transactionDetails(tx);
    }
    void transactionDetails(const QJsonObject& tx){
        outputs_->clear();new QTreeWidgetItem(outputs_,{"Transaction",tx.value("txid").toString()});new QTreeWidgetItem(outputs_,{"Size",QString::number(tx.value("size").toInteger())+" bytes"});new QTreeWidgetItem(outputs_,{"Weight",QString::number(tx.value("weight").toInteger())});
        const auto inputs=tx.value("vin").toArray();
        for(int i=0;i<inputs.size();++i){const auto in=inputs[i].toObject();
            auto* input=new QTreeWidgetItem(outputs_,{QString("Input %1").arg(in.contains("n")?in.value("n").toInteger():i),in.contains("coinbase")?QString("Coinbase"):in.value("txid").toString()+":"+QString::number(in.value("vout").toInt())});
            if(in.contains("txid")){input->setData(0,Qt::UserRole,in.value("txid"));input->setForeground(1,QColor("#69efc5"));input->setToolTip(1,"Double-click to open this input transaction");}
        }
        for(const auto& v:tx.value("vout").toArray()){const auto out=v.toObject(),script=out.value("scriptPubKey").toObject();auto* item=new QTreeWidgetItem(outputs_,{QString("Output %1").arg(out.value("n").toInt()),(wallet::exactAtomicField(out,"value")?explorerAmountUnit(wallet::formatAtomicPgn(*wallet::exactAtomicField(out,"value")),unit_):QString("—"))});
            const auto address=script.value("address").toString();auto* payee=new QTreeWidgetItem(item,{"Address",address.isEmpty()?QString("Unspendable data output"):address});
            if(!address.isEmpty()){payee->setData(0,Qt::UserRole+2,address);payee->setForeground(1,QColor("#69efc5"));payee->setToolTip(1,"Double-click to see what this address received");}
            const auto fields=script.value("asm").toString().split(' ');if(fields.size()>1&&fields[0]=="OP_RETURN"){const auto tag=QString::fromLatin1(QByteArray::fromHex(fields[1].toLatin1()));new QTreeWidgetItem(item,{"PGN operation",tag.left(100)});}
            if(script.contains("hex_preview")){new QTreeWidgetItem(item,{QString("Script preview · %1 bytes total").arg(script.value("bytes").toInteger()),script.value("hex_preview").toString()+(script.value("truncated").toBool()?"…":"")});}else new QTreeWidgetItem(item,{"Script",script.value("hex").toString().left(1024)});item->setExpanded(true);}
    }
    // ---- The selected block ----
    QLabel* fact(int index,const QString& caption,const QString& tip={}){
        while(facts_.size()<=index){auto* card=new QFrame;card->setObjectName("pgn-explorer-detail-fact");auto* box=new QVBoxLayout(card);box->setContentsMargins(12,8,12,9);box->setSpacing(2);
            auto* c=new QLabel;c->setStyleSheet(WalletCaptionStyle());auto* v=new QLabel("—");v->setStyleSheet(WalletFigureStyle());c->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);v->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);v->setTextInteractionFlags(Qt::TextSelectableByMouse);box->addWidget(c);box->addWidget(v);
            const int n=int(facts_.size());factsGrid_->addWidget(card,n/3,n%3);facts_.append(qMakePair(c,v));}
        facts_[index].first->setText(caption);facts_[index].first->parentWidget()->setToolTip(tip);facts_[index].first->parentWidget()->show();facts_[index].second->setToolTip({});facts_[index].second->setTextFormat(Qt::AutoText);facts_[index].second->setWordWrap(false);return facts_[index].second;
    }
    void hideFactsFrom(int index){for(int i=index;i<facts_.size();++i)facts_[i].first->parentWidget()->hide();}
    void presentBlockFacts(const QJsonObject& block){
        const int height=block.value("height").toInt();const bool gold=block.value("proof_type")=="prime_gap";
        const auto found=rewardStore_?rewardStore_->block(height,block.value("hash").toString()):std::nullopt;const bool known=found.has_value();
        int n=0;
        if(gold){auto* gap=fact(n++,"GOLD GAP","The prime gap that won this block, as published in its coinbase");
            if(known&&!found->awards.isEmpty()&&found->awards.first().gap){const auto& a=found->awards.first();
                gap->setText(QString("%1 · merit %2").arg(a.gap).arg(a.merit,0,'f',3));gap->setToolTip("Lower prime "+a.lower);}else gap->setText(rw_.reading||rw_.ledger?"Reading…":"—");}
        auto* paid=fact(n++,"PAID IN THIS BLOCK","Coins this block's coinbase pays: the Gold, the rosettes it settles and any audit pay");
        qint64 total=0,rosetteCoins=0,rosettes[3]{};if(known)for(const auto& a:found->awards){total+=a.coin;if(a.kind==rewards::Kind::Silver)++rosettes[0];if(a.kind==rewards::Kind::Bronze)++rosettes[1];if(a.kind==rewards::Kind::Rust)++rosettes[2];
            if(a.kind==rewards::Kind::Silver||a.kind==rewards::Kind::Bronze||a.kind==rewards::Kind::Rust)rosetteCoins+=a.coin;}
        if(known)paid->setText(explorerAmountUnit(wallet::formatAtomicPgn(total,true),unit_));
        else if(const auto issued=wallet::explorerAtomicString(block.value("coinbase_output_atomic")))paid->setText(explorerAmountUnit(wallet::formatAtomicPgn(*issued,true),unit_));else paid->setText("—");
        auto* ros=fact(n++,"ROSETTES PAID","Silver · Bronze · Rust rosettes settled by this block (claimed by the previous Gold)");ros->setTextFormat(Qt::RichText);
        // Alex 20 Dec 2026: with three colours paid the card cut "Rust" to "Ru"; the line wraps instead.
        ros->setWordWrap(true);
        // Only the colours paid, so the card stays whole in a narrow window; the full count is in the tooltip.
        QStringList paidColours;const char* colourNames[3]{"Silver","Bronze","Rust"};const char* colourInks[3]{"#c0c0c0","#cd7f32","#ff6474"};
        for(int c=0;c<3;++c)if(rosettes[c])paidColours<<QString("<span style='color:%1'>%2 %3</span>").arg(colourInks[c]).arg(rosettes[c]).arg(colourNames[c]);
        // Robert 20 Dec 2026: with the coins the rosettes received (a pot kept by Golds without rosettes shows here).
        const auto rosetteAmount=explorerAmountUnit(wallet::formatAtomicPgn(rosetteCoins,true),unit_);
        ros->setText(known?(paidColours.isEmpty()?QString("None"):paidColours.join(" · ")+QString("<br><span style='color:#9fc5c8'>%1</span>").arg(rosetteAmount.toHtmlEscaped()))
                          :QString(rw_.reading?"Reading…":"—"));
        if(known)ros->setToolTip(QString("%1 Silver · %2 Bronze · %3 Rust, settled by this block (claimed by the previous Gold)").arg(rosettes[0]).arg(rosettes[1]).arg(rosettes[2]));
        fact(n++,"TRANSACTIONS")->setText(QString::number(block.value("tx_total").toInt(block.value("nTx").toInt(block.value("tx").toArray().size()))));
        fact(n++,"CONFIRMATIONS")->setText(QString::number(block.value("confirmations").toInteger()));
        {auto* size=fact(n++,"SIZE");const auto bytes=block.value("size").toInteger();size->setText(QLocale(QLocale::English).formattedDataSize(bytes,1,QLocale::DataSizeSIFormat));size->setToolTip(QLocale(QLocale::English).toString(bytes)+" bytes");}
        hideFactsFrom(n);
        fillRewardTable(blockRewards_,height,block.value("hash").toString());
        blockRewardsNote_->setText(!gold?"This block carries no Gold, so it pays no reward.":known?(found->explained?QString("Every coin of this coinbase is explained."):"⚠ "+found->problem):rw_.policy?QString("Reading the rewards of the chain…"):QString("Rewards appear once the chain's reward policy has been read."));
        details_->setTabText(2,known?QString("Rewards · %1").arg(found->awards.size()):QString("Rewards"));
    }
    void presentBlock(QJsonObject block,QString error){
        if(!error.isEmpty()){status_->setText(error);return;}selectedTransaction_={};setProperty("pgn_explorer_selected_transaction",QJsonObject{});selected_=block;
        const bool gold=block.value("proof_type")=="prime_gap";const auto height=block.value("height").toInteger();
        detailTitle_->setText(QString("Block %1").arg(height));detailIcon_->setPixmap(gold?gapRosetteIcon(MeritTier::Gold,false).pixmap(24,28):QPixmap());detailIcon_->setVisible(gold);
        const auto time=block.value("time").toInteger();
        detailSubtitle_->setText(QString("%1 · %2 · %3").arg(gold?"Gold block":"Coordination block",explorerAge(time),QDateTime::fromSecsSinceEpoch(time).toLocalTime().toString("yyyy-MM-dd HH:mm:ss")));
        previous_->setEnabled(!block.value("previousblockhash").toString().isEmpty());next_->setEnabled(!block.value("nextblockhash").toString().isEmpty());setProperty("pgn_explorer_selected_block",block);copy_->setEnabled(true);
        overview_->clear();overview_->setHeaderLabels({"Block field","Value"});const auto field=[this](const QString& name,const QString& value){return new QTreeWidgetItem(overview_,{name,value});};
        field("Block hash",block.value("hash").toString());field("Ledger height",QString::number(height));field("Status",block.value("confirmations").toInteger(-1)>=0?"In the current chain":"Outside the current chain");field("Confirmations",QString::number(block.value("confirmations").toInteger()));field("Time",QDateTime::fromSecsSinceEpoch(time).toLocalTime().toString("yyyy-MM-dd HH:mm:ss"));field("Proof",gold?"Gold / prime-gap proof":"Ticket and audit coordination");
        if(auto* prev=field("Previous block",block.value("previousblockhash").toString());!block.value("previousblockhash").toString().isEmpty()){prev->setData(0,Qt::UserRole,block.value("previousblockhash"));prev->setForeground(1,QColor("#69efc5"));prev->setToolTip(1,"Double-click to open this block");}
        field("Merkle root",block.value("merkleroot").toString());field("Serialized size",QString::number(block.value("size").toInteger())+" bytes");field("Weight",QString::number(block.value("weight").toInteger()));
        const auto txs=block.value("tx").toArray();transactions_->setRowCount(std::min(4096,int(txs.size())));std::optional<qint64> issued;
        for(int i=0;i<transactions_->rowCount();++i){const auto tx=txs[i].toObject();const auto output=wallet::explorerOutputTotal(tx);if(i==0)issued=output;const QStringList cells{QString::number(i+block.value("tx_offset").toInt()),tx.value("txid").toString(),QString::number(tx.value("size").toInteger()),output?wallet::formatAtomicPgn(*output):QString("—")};transactionCells(i,cells);}
        if(block.contains("coinbase_output_atomic"))issued=wallet::explorerAtomicString(block.value("coinbase_output_atomic"));field("Coinbase outputs",issued?explorerAmountUnit(wallet::formatAtomicPgn(*issued),unit_):QString("—"));
        {const QSignalBlocker selection(blocks_);bool shown=false;for(int row=0;row<blocks_->rowCount();++row)if(blocks_->item(row,5)&&blocks_->item(row,5)->text()==block.value("hash").toString()){blocks_->selectRow(row);shown=true;break;}if(!shown)blocks_->clearSelection();}
        status_->setText("Verified native block · "+block.value("hash").toString());updateDetailPager();if(!txs.isEmpty()&&txs.first().toObject().contains("vout"))transaction(0);else outputs_->clear();
        presentBlockFacts(block);
    }
    void presentTransaction(QJsonObject tx,QString error){
        if(!error.isEmpty()){status_->setText(error);return;}
        const bool same=selectedTransaction_.value("txid")==tx.value("txid");selected_={};selectedTransaction_=tx;setProperty("pgn_explorer_selected_block",QJsonObject{});setProperty("pgn_explorer_selected_transaction",tx);
        {const QSignalBlocker selection(blocks_);blocks_->clearSelection();}
        detailTitle_->setText("Transaction");detailIcon_->hide();const auto hash=tx.value("blockhash").toString();const auto confirmations=tx.value("confirmations").toInteger();
        detailSubtitle_->setText(explorerShortHash(tx.value("txid").toString(),12)+(hash.isEmpty()?QString(" · unconfirmed"):QString(" · %1 confirmations").arg(confirmations)));
        previous_->setEnabled(false);next_->setEnabled(false);copy_->setEnabled(true);overview_->clear();overview_->setHeaderLabels({"Transaction field","Value"});
        const auto field=[this](const QString& name,const QString& value){return new QTreeWidgetItem(overview_,{name,value});};
        field("Transaction ID",tx.value("txid").toString());
        field("Status",hash.isEmpty()?"Unconfirmed / in mempool":tx.value("in_active_chain")==false||confirmations<0?"Outside the current chain":"Confirmed in a block");
        field("Confirmations",QString::number(confirmations));
        if(!hash.isEmpty()){auto* item=field("Block hash",hash);item->setData(0,Qt::UserRole,hash);item->setForeground(1,QColor("#69efc5"));item->setToolTip(1,"Double-click to open this block");}
        field("Serialized size",QString::number(tx.value("size").toInteger())+" bytes");
        field("Virtual size",QString::number(tx.value("vsize").toInteger())+" vbytes");field("Weight",QString::number(tx.value("weight").toInteger()));
        field("Version",QString::number(tx.value("version").toInteger()));field("Lock time",QString::number(tx.value("locktime").toInteger()));
        const auto amount=wallet::explorerOutputTotal(tx);field("Total outputs",amount?explorerAmountUnit(wallet::formatAtomicPgn(*amount),unit_):QString("—"));
        transactions_->setRowCount(1);const QStringList cells{"0",tx.value("txid").toString(),QString::number(tx.value("size").toInteger()),amount?wallet::formatAtomicPgn(*amount):QString("—")};
        transactionCells(0,cells);transactionDetails(tx);updateDetailPager();if(!same&&!std::exchange(rowOpened_,false))details_->setCurrentIndex(0);
        int n=0;fact(n++,"TOTAL OUTPUTS")->setText(amount?explorerAmountUnit(wallet::formatAtomicPgn(*amount),unit_):QString("—"));
        fact(n++,"INPUTS · OUTPUTS")->setText(QString("%1 · %2").arg(tx.value("vin_total").toInt(tx.value("vin").toArray().size())).arg(tx.value("vout_total").toInt(tx.value("vout").toArray().size())));
        {auto* size=fact(n++,"SIZE");const auto bytes=tx.value("size").toInteger();size->setText(QLocale(QLocale::English).formattedDataSize(bytes,1,QLocale::DataSizeSIFormat));size->setToolTip(QLocale(QLocale::English).toString(bytes)+" bytes");}hideFactsFrom(n);
        blockRewards_->setRowCount(0);details_->setTabText(2,"Rewards");blockRewardsNote_->setText("Open the block of this transaction to see the rewards it paid.");
        status_->setText("Native transaction · "+tx.value("txid").toString());
    }
    void updateDetailPager(){
        const bool isTx=!selectedTransaction_.isEmpty();const auto value=isTx?selectedTransaction_:selected_;
        const int offset=value.value(isTx?"io_offset":"tx_offset").toInt();const int total=isTx?std::max(value.value("vin_total").toInt(value.value("vin").toArray().size()),value.value("vout_total").toInt(value.value("vout").toArray().size())):value.value("tx_total").toInt(value.value("tx").toArray().size());
        detailPageLabel_->setText(isTx?QString("Inputs %1 · outputs %2 · rows %3–%4").arg(value.value("vin_total").toInt(value.value("vin").toArray().size())).arg(value.value("vout_total").toInt(value.value("vout").toArray().size())).arg(total?offset+1:0).arg(std::min(total,offset+25)):QString("Transactions %1–%2 of %3").arg(total?offset+1:0).arg(std::min(total,offset+25)).arg(total));
        const bool paged=value.contains(isTx?"io_offset":"tx_offset");detailPrevious_->setEnabled(paged&&offset>0);detailNext_->setEnabled(paged&&offset+25<total);
    }
    void turnDetailPage(int direction){
        if(!selectedTransaction_.isEmpty()){const auto tx=selectedTransaction_;inspectTransaction(tx.value("txid").toString(),tx.value("blockhash").toString(),std::max(0,tx.value("io_offset").toInt()+direction*25));return;}
        if(!services_.blockTransactions||selected_.isEmpty())return;const auto hash=selected_.value("hash").toString();const int offset=std::max(0,selected_.value("tx_offset").toInt()+direction*25);const auto token=++detailGeneration_;detailBusy_=true;const QPointer<BlockExplorerView> guard(this);
        services_.blockTransactions(hash,offset,[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});
    }
    void transactionRequest(const QString& txid,const QString& blockHash,quint64 token,int offset=0){
        if(!services_.transaction&&!services_.transactionPage){detailBusy_=false;status_->setText("Transaction lookup is unavailable");return;}
        status_->setText("Loading transaction…");const QPointer<BlockExplorerView> guard(this);
        auto consume=[guard,token](QJsonObject tx,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentTransaction(tx,error);}};
        if(services_.transactionPage)services_.transactionPage(txid,blockHash,offset,std::move(consume));else if(offset==0)services_.transaction(txid,blockHash,std::move(consume));else{detailBusy_=false;status_->setText("This Core cannot page transaction details");}
    }
    void page(int height){followLatest_=height<0;const auto token=++pageGeneration_;const QPointer<BlockExplorerView> guard(this);status_->setText("Loading block page…");pageBusy_=true;services_.page(height,[guard,token](QJsonObject value,QString error){if(guard&&guard->pageGeneration_==token){guard->pageBusy_=false;guard->presentSnapshot(value,error);}});}

    // ---- Rewards ----
    bool rewardsAvailable()const{return services_.coinbase&&services_.tickets&&services_.call;}
    QString minerText(const QString& script){
        if(script.isEmpty())return QStringLiteral("—");
        const auto address=addresses_.value(script);// Alex 20 Dec 2026: the whole address, there is room for it; a narrow window cuts it in the middle.
        const auto shown=address.isEmpty()?explorerShortHash(script,6):address;
        return script==mineScript_&&!mineScript_.isEmpty()?shown+QStringLiteral("  · You"):shown;
    }
    void resolveAddress(const QString& script){
        if(script.isEmpty()||addresses_.contains(script)||addressPending_.contains(script)||!services_.call)return;
        addressPending_.insert(script);const QPointer<BlockExplorerView> guard(this);
        services_.call("decodescript",{script},[guard,script](QJsonValue value,QString error){if(!guard)return;guard->addressPending_.remove(script);
            const auto address=value.toObject().value("address").toString();if(!error.isEmpty()||address.isEmpty())return;guard->addresses_.insert(script,address);guard->refreshMinerCells();});
    }
    void refreshMinerCells(){
        for(auto* table:{rewards_,blockRewards_})for(int row=0;row<table->rowCount();++row)if(auto* item=table->item(row,4)){const auto script=item->data(Qt::UserRole).toString();const auto text=minerText(script);if(item->text()!=text)item->setText(text);
            const auto address=addresses_.value(script);item->setToolTip(address.isEmpty()?"Script "+script:address+"\nScript "+script);}
    }
    rewards::RewardStore::Filter rewardFilter()const{
        rewards::RewardStore::Filter f;f.owner=myMiner_->isChecked()?mineScript_:queryScript_;f.ticket=queryTicket_;
        if(kindFiltered_)f.group=rewards::RewardStore::groupOf(kindFilter_);return f;
    }
    void setRewardRow(QTableWidget* table,int row,const rewards::Award& a){
        const auto meritText=std::isfinite(a.merit)?QString::number(a.merit,'f',3):QString("—");
        const QStringList cells{QString::number(a.height),leaseDateText(a.time,rewardZone_.isValid()?rewardZone_:leaseLocalZone()).mid(5),rewards::kindName(a.kind)+(a.shares>1?QString(" · 1/%1 of the pot").arg(a.shares):QString()),a.ticketNumber.isEmpty()?QString("—"):"Ticket "+a.ticketNumber,minerText(a.owner),a.gap?QString::number(a.gap):QString("—"),meritText,wallet::formatAtomicPgn(a.coin,true)};
        for(int c=0;c<cells.size();++c){auto* item=table->item(row,c);if(!item){item=new QTableWidgetItem;table->setItem(row,c,item);}item->setText(cells[c]);
            if(c==0||c>=5)item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);if(c==7){static const QFont mono("Consolas");item->setFont(mono);}}
        auto* kind=table->item(row,2);kind->setIcon(rewardIcon(a.kind));kind->setForeground(a.kind==rewards::Kind::Audit?QColor("#9fc4c4"):meritColor(rewards::kindTier(a.kind)));
        kind->setToolTip(a.kind==rewards::Kind::Gold||a.kind==rewards::Kind::Quadrigantium?QString("Won block %1").arg(a.height):a.kind==rewards::Kind::Audit?QString("A payment of this block that is neither its Gold nor a rosette: audit pay"):QString("Claimed by the Gold of block %1, paid by block %2").arg(a.claimedAt).arg(a.height));
        // Robert, 7 Dec 2026: an amount such as 85.33 or 256 must say where it comes from.
        table->item(row,7)->setToolTip(!a.shares?QString():a.shares==1?QString("The whole %1 pot of block %2").arg(rewards::kindName(a.kind)).arg(a.height)
            :QString("The %1 pot of block %2, %3, shared equally by %4 rosettes").arg(rewards::kindName(a.kind)).arg(a.height).arg(explorerAmountUnit(wallet::formatAtomicPgn(a.pot,true),unit_)).arg(a.shares));
        table->item(row,0)->setData(Qt::UserRole,a.block);table->item(row,4)->setData(Qt::UserRole,a.owner);
        if(!a.lower.isEmpty())table->item(row,5)->setToolTip("Lower prime "+a.lower);
        if(a.ticketNumber.isEmpty()&&(a.kind==rewards::Kind::Gold||a.kind==rewards::Kind::Quadrigantium))table->item(row,3)->setToolTip("The report of this Gold is not settled yet: its ticket appears once both audits pass");
        if(a.owner==mineScript_&&!mineScript_.isEmpty())table->item(row,4)->setForeground(QColor("#69efc5"));else table->item(row,4)->setData(Qt::ForegroundRole,QVariant{});
        resolveAddress(a.owner);
    }
    // The Rewards list holds up to 2000 rows. Measured on the testnet store, 22 Dec 2026: its reading takes 9 to 14 ms,
    // and each row then asks eight cells, a date and a width of the interface's thread. So it is read and drawn a slice
    // at a time, the window answering between two slices; the rows shown stay until theirs comes. A list that is not on
    // screen is neither read nor drawn: it is filled when it is shown (Alex, 22 Dec 2026: the window never waits).
    static constexpr int RewardSliceRows=100;
    quint64 rewardFill_{};bool rewardsStale_{},rewardsFilling_{},rewardsAsked_{};QTimeZone rewardZone_;
    bool rewardsOnScreen()const{return stack_&&stack_->currentIndex()==1&&isVisible();}
    void fillRewards(bool asked=true){
        ++rewardFill_;rewardsFilling_=false;
        if(!rewardsOnScreen()){rewardsStale_=true;return;}
        rewardsStale_=false;rewardsAsked_=asked;
        const bool unknownMiner=myMiner_->isChecked()&&mineScript_.isEmpty();const auto filter=rewardFilter();
        presentRewardsSummary(rewardStore_&&!unknownMiner?rewardStore_->totals(filter):rewards::RewardStore::Totals{});
        fillRewardSlice(rewardFill_,filter,0,!rewardStore_||unknownMiner);
    }
    void fillRewardSlice(quint64 fill,const rewards::RewardStore::Filter& filter,int from,bool none){
        if(fill!=rewardFill_)return;
        const int wanted=std::min(RewardSliceRows,RewardRowsShown-from);
        const auto shown=none||!rewardStore_||wanted<=0?QVector<rewards::Award>{}:rewardStore_->page(filter,from,wanted);
        const int upTo=from+int(shown.size());const bool last=none||shown.size()<RewardSliceRows||upTo>=RewardRowsShown;
        rewardZone_=leaseLocalZone();
        rewards_->setUpdatesEnabled(false);
        if(rewards_->rowCount()<upTo||last)rewards_->setRowCount(upTo);
        for(int i=0;i<shown.size();++i)setRewardRow(rewards_,from+i,shown[i]);
        // Alex 20 Dec 2026: the Reward text in full, never cut (« Rust rosette · 1/8 of the pot »).
        if(from==0||last){rewards_->resizeColumnToContents(2);rewards_->setColumnWidth(2,std::max(rewards_->columnWidth(2)+12,160));}
        rewards_->setUpdatesEnabled(true);
        rewardsFilling_=!last;if(last){rewardsAsked_=false;return;}
        QTimer::singleShot(0,this,[this,fill,filter,upTo]{fillRewardSlice(fill,filter,upTo,false);});
    }
    void fillRewardTable(QTableWidget* table,int onlyHeight=-1,const QString& onlyHash={}){
        if(table==rewards_&&onlyHeight<0){fillRewards();return;}
        rewardZone_=leaseLocalZone();
        // Only the rows shown are read (Alex 20 Dec 2026: the same speed after three years of blocks).
        const bool unknownMiner=onlyHeight<0&&myMiner_->isChecked()&&mineScript_.isEmpty();QVector<rewards::Award> shown;const auto filter=rewardFilter();
        if(rewardStore_&&!unknownMiner){if(onlyHeight<0)shown=rewardStore_->page(filter,0,RewardRowsShown);else if(auto block=rewardStore_->block(onlyHeight,onlyHash))shown=std::move(block->awards);}
        table->setUpdatesEnabled(false);table->setRowCount(int(shown.size()));for(int row=0;row<table->rowCount();++row)setRewardRow(table,row,shown[row]);
        // Alex 20 Dec 2026: the Reward text in full, never cut (« Rust rosette · 1/8 of the pot »).
        table->resizeColumnToContents(2);table->setColumnWidth(2,std::max(table->columnWidth(2)+12,160));table->setUpdatesEnabled(true);
        if(table==rewards_)presentRewardsSummary(rewardStore_&&!unknownMiner?rewardStore_->totals(filter):rewards::RewardStore::Totals{});
    }
    void presentRewardsSummary(const rewards::RewardStore::Totals& sum){
        const auto money=[this](qint64 v){return explorerAmountUnit(wallet::formatAtomicPgn(v,true),unit_);};
        QString who=myMiner_->isChecked()?QString("Your miner"):!queryLabel_.isEmpty()?queryLabel_:QString("All miners");
        rewardsSummary_->setText(QString("<span style='color:#e8fffb;font-weight:600'>%1</span> · <b style='color:#ffd700'>%2</b> Gold (%3) · <b style='color:#c0c0c0'>%4</b> rosettes (%5) · <b>%6</b> audit pay (%7) · total <b style='color:#e8fffb'>%8</b>")
            .arg(who.toHtmlEscaped()).arg(sum.golds).arg(money(sum.gold)).arg(sum.rosettes).arg(money(sum.rosette)).arg(sum.audits).arg(money(sum.audit)).arg(money(sum.gold+sum.rosette+sum.audit)));
        if(sum.rows()>RewardRowsShown)rewardsSummary_->setText(rewardsSummary_->text()+QString(" · <span style='color:#6f9296'>the newest %1 of %2 rows are listed</span>").arg(RewardRowsShown).arg(sum.rows()));
        if(myMiner_->isChecked()&&mineScript_.isEmpty())rewardsSummary_->setText("Your mining address is not known yet: start mining once, or search an address above.");
    }
    void presentRewardsProgress(){
        if(!rw_.problem.isEmpty()&&!rw_.problemAt.isValid())rw_.problemAt.start();
        QString text;
        if(!rewardsAvailable())text="Rewards need a full node of this chain.";
        else if(!rw_.problem.isEmpty())text="⚠ "+rw_.problem;
        else if(!rw_.policy)text="Reading the chain's reward policy…";
        else if(rw_.ledger&&rw_.ledger->height()<rw_.tip)text=QString("Reading rewards · block %1 of %2").arg(rw_.ledger->height()).arg(rw_.tip);
        else if(rw_.ledger){const int unexplained=rewardStore_->unexplained();
            text=QString("Every Gold block from 1 to %1 read · %2 · rosettes claimed by the last Gold are paid by the next one (%3 waiting)").arg(rw_.tip).arg(unexplained?QString("%1 blocks not fully explained").arg(unexplained):QString("every coin explained")).arg(rw_.ledger->pendingClaims());}
        rewardsProgress_->setText(text);
        // The first reading of the chain is named in the buttons of the explorer and of tab 02; a new block is read in silence.
        const bool reading=rewardsAvailable()&&rw_.problem.isEmpty()&&rw_.reading;
        if(rw_.ledger&&rw_.tip>0&&rw_.ledger->height()>=rw_.tip)rewardsOnce_=true;
        const auto step=!reading||rewardsOnce_?QString{}:rw_.ledger&&rw_.ledger->height()>0?QString("Reading rosettes \u00b7 %1 of %2").arg(rw_.ledger->height()).arg(rw_.tip):QString("Reading rosettes\u2026");
        if(step!=rewardsStep_){rewardsStep_=step;if(onRewardsStep)onRewardsStep(step);}
    }
    bool rewardsOnce_{},pageBusy_{};QString rewardsStep_;
    QString loadingStep()const{
        if(pageBusy_)return "Reading blocks\u2026";
        if(detailBusy_)return "Reading details\u2026";
        if(rewardsFilling_&&rewardsAsked_)return "Reading rewards\u2026";
        return rewardsStep_;
    }
    std::unique_ptr<rewards::RewardStore> rewardStore_;bool rewardsInMemory_{};QByteArray genesisCoinbase_;
    void startRewards(){
        if(!rewardsAvailable()||rw_.reading||rw_.genesis.isEmpty())return;
        if(!rw_.problem.isEmpty()){
            // A passing error (a slow Core, a block changed during the read) is read again at the next chance.
            if(rw_.problemAt.isValid()&&rw_.problemAt.elapsed()<30000)return;
            rw_.problem.clear();rw_.problemAt.invalidate();rw_.retried=false;
        }
        if(rw_.restored&&rw_.tip<rw_.ledger->height())return;  // this node is still catching up with the blocks kept
        if(!rw_.restored&&rw_.ledger&&rw_.ledger->height()>=rw_.tip)return;  // nothing new since the last read
        rw_.reading=true;const auto token=rewardsGeneration_;const QPointer<BlockExplorerView> guard(this);presentRewardsProgress();
        if(!rw_.policy){
            services_.call("getblock",{rw_.genesis,2},[guard,token](QJsonValue value,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;rw.reading=false;
                const auto hex=value.toObject().value("tx").toArray().first().toObject().value("hex").toString();
                if(!error.isEmpty()||hex.isEmpty()){rw.problem=error.isEmpty()?QString("The genesis block carries no reward policy"):error;guard->presentRewardsProgress();return;}
                rw.policy=rewards::policyFromGenesis(QByteArray::fromHex(hex.toLatin1()));
                if(!rw.policy){rw.problem="This chain's reward policy is unreadable";guard->presentRewardsProgress();return;}
                rw.ledger=std::make_unique<rewards::Ledger>(*rw.policy);guard->openRewardStore(QByteArray::fromHex(hex.toLatin1()));guard->startRewards();});return;}
        if(rw_.restored){verifyRestored(token);return;}
        if(!rw_.ticketsRead){readTickets(token);return;}
        nextRewardBlock(token);
    }
    // The blocks read by an earlier opening, then only the new ones.
    void openRewardStore(const QByteArray& genesisCoinbase){
        genesisCoinbase_=genesisCoinbase;const auto policy=QCryptographicHash::hash(genesisCoinbase,QCryptographicHash::Sha256);rewardStore_=std::make_unique<rewards::RewardStore>();
        // A disk that refuses is replaced by the memory of this run: the views read one place only.
        if((rewardsInMemory_||!rewardStore_->open(services_.rewardsDirectory,rw_.genesis,policy))&&!rewardStore_->open({},rw_.genesis,policy)){rw_.problem="The rewards cannot be kept: "+rewardStore_->lastError();return;}
        const auto kept=rewardStore_->last();if(!kept)return;
        if(!rw_.ledger->restore(kept->ledger)||rw_.ledger->height()!=kept->height||rw_.ledger->hash()!=kept->hash){rw_.ledger=std::make_unique<rewards::Ledger>(*rw_.policy);return rewardStore_->clear();}
        rw_.restored=true;
    }
    // Nothing read from the disk is shown before the chain confirms its last block.
    void verifyRestored(quint64 token){
        const QPointer<BlockExplorerView> guard(this);
        services_.call("getblockhash",{rw_.ledger->height()},[guard,token](QJsonValue value,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;rw.reading=false;
            if(error.isEmpty()&&value.toString()==rw.ledger->hash()){rw.restored=false;guard->rewardsRead();guard->startRewards();return;}
            // Another branch: the chain is read again.
            if(error.isEmpty()){guard->resetRewards();guard->startRewards();return;}
            rw.problem="Rewards: "+error;guard->presentRewardsProgress();});
    }
    void readTickets(quint64 token){
        const QPointer<BlockExplorerView> guard(this);
        // The node lists the newest reports first: a page that reaches the reports of an earlier pass ends this one.
        // A report the last pass did not bring (retried) has the whole list read once.
        if(rw_.ticketOffset==0&&!rewardStore_->beginReports(rw_.retried))return storeFailed();
        services_.tickets(rw_.ticketOffset,[guard,token](QJsonObject page,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;
            if(!error.isEmpty()){rw.reading=false;rw.problem="Tickets unavailable: "+error;guard->presentRewardsProgress();return;}
            const auto read=rewards::ReportBook{}.addPage(page);const int count=int(read.size());rw.ticketOffset+=count;bool joined=false;
            if(!guard->rewardStore_->addReports(read,&joined))return guard->storeFailed();
            if(count>=100&&!joined){guard->readTickets(token);return;}
            if(!guard->rewardStore_->endReports())return guard->storeFailed();
            rw.ticketsRead=true;guard->nextRewardBlock(token);});
    }
    void nextRewardBlock(quint64 token){
        auto& rw=rw_;const int height=rw.ledger->height()+1;
        if(height>rw.tip){rw.reading=false;presentRewardsProgress();
            // New blocks may settle the reports of recent Golds: their tickets are read again before the next blocks.
            if(rw.fresh){rw.fresh=false;rw.ticketsRead=false;rw.ticketOffset=0;rewardsRead();}
            return;}
        const QPointer<BlockExplorerView> guard(this);
        services_.coinbase(height,[guard,token,height](QJsonObject block,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;
            if(!error.isEmpty()){rw.reading=false;rw.problem=QString("Block %1: %2").arg(height).arg(error);guard->presentRewardsProgress();return;}
            // A branch change under the blocks already read: read everything again.
            if(height>1&&block.value("previousblockhash").toString()!=rw.ledger->hash()){guard->resetRewards();guard->startRewards();return;}
            const auto hash=block.value("hash").toString();
            guard->services_.call("getblockheader",{hash,true},[guard,token,height,block,hash](QJsonValue header,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;
                if(!error.isEmpty()){rw.reading=false;rw.problem=QString("Block %1: %2").arg(height).arg(error);guard->presentRewardsProgress();return;}
                const auto head=header.toObject();const auto target=head.value("merit_target_q16").toInteger(-1);const auto& store=*guard->rewardStore_;
                rewards::BlockRewards out;
                if(!rw.ledger->add(height,hash,head.value("time").toInteger(),QByteArray::fromHex(block.value("coinbase_hex").toString().toLatin1()),
                    rewards::Ledger::Lookup{[&](int h){return h==height?target:store.target(h);},[&](const QString& r){return store.report(r);},[&](const QString& r){return store.ticketReports(r);}},&out)){
                    // A claim names a report published after the tickets were read: read the new ones once.
                    if(rw.retried){rw.reading=false;rw.problem=QString("Block %1 pays a rosette of an unknown report").arg(height);guard->presentRewardsProgress();return;}
                    rw.retried=true;rw.ticketsRead=false;rw.ticketOffset=0;guard->readTickets(token);return;}
                rw.retried=false;rw.fresh=true;
                if(!guard->rewardStore_->add(out,target,rw.ledger->save()))return guard->storeFailed();
                if(height%10==0||height==rw.tip)guard->presentRewardsProgress();
                guard->nextRewardBlock(token);});});
    }
    // A store that can no longer be written (a full disk) gives way to the memory of this run, read again from block 1.
    void storeFailed(){
        rw_.reading=false;if(rewardsInMemory_){rw_.problem="The rewards cannot be kept";presentRewardsProgress();return;}
        rewardsInMemory_=true;++rewardsGeneration_;rewardStore_.reset();resetRewards();openRewardStore(genesisCoinbase_);startRewards();
    }
    void rewardsRead(){
        fillRewards(false);refreshBlockRosettes();
        if(!selected_.isEmpty())presentBlockFacts(selected_);
        emitGoldMerits();
    }
    void resetRewards(){++rewardsGeneration_;if(rewardStore_)rewardStore_->clear();auto genesis=rw_.genesis;auto policy=rw_.policy;const int tip=rw_.tip;rw_=RewardState{};rw_.genesis=genesis;rw_.policy=policy;rw_.tip=tip;if(policy)rw_.ledger=std::make_unique<rewards::Ledger>(*policy);}
    void refreshBlockRosettes(){
        for(int row=0;row<blocks_->rowCount();++row){auto* item=blocks_->item(row,3);auto* height=blocks_->item(row,0);auto* hash=blocks_->item(row,5);if(!item||!height||!hash)continue;
            const auto found=rewardStore_?rewardStore_->block(height->text().toInt(),hash->text()):std::nullopt;if(!found){item->setData(Qt::UserRole+1,QVariant{});item->setText(rw_.reading?"…":"");continue;}
            int s{},b{},r{};qint64 coins{};for(const auto& a:found->awards){if(a.kind==rewards::Kind::Silver)++s;if(a.kind==rewards::Kind::Bronze)++b;if(a.kind==rewards::Kind::Rust)++r;
                if(a.kind==rewards::Kind::Silver||a.kind==rewards::Kind::Bronze||a.kind==rewards::Kind::Rust)coins+=a.coin;}
            const auto paid=coins>0?explorerAmountUnit(wallet::formatAtomicPgn(coins,true),unit_):QString{};
            item->setText({});item->setData(Qt::UserRole+1,QVariantList{s,b,r,paid});
            item->setToolTip(QString("Rosettes paid by this block: %1 Silver, %2 Bronze, %3 Rust").arg(s).arg(b).arg(r)+(paid.isEmpty()?QString{}:QString(" · %1 to the rosettes").arg(paid)));}
        blocks_->viewport()->update();
    }
    void emitGoldMerits(){
        // For the chat's cards (Alex, 19 Dec 2026): the newest Golds and merit records, as many as a channel shows.
        readCardGolds();
        if(onRewardsRead)onRewardsRead();
    }
    // Read beside the interface by a connection that only reads (up to a quarter of a second on a busy disk), one at a
    // time: asked for again meanwhile, it starts over and only the last answer is shown. Not read: the cards stay.
    bool cardsReading_{},cardsAgain_{};
    void readCardGolds(){
        if(!onChainGolds||!rewardStore_)return;const auto kept=rewardStore_->file();if(kept.isEmpty()){onChainGolds(rewardStore_->cardGolds(200));return;}
        if(cardsReading_){cardsAgain_=true;return;}cardsReading_=true;
        QThreadPool::globalInstance()->start([kept,guard=QPointer<BlockExplorerView>(this)]{
            QVector<social::ChainGold> golds;bool read=false;{rewards::RewardStore store;read=store.openToRead(kept);if(read)golds=store.cardGolds(200);}
            auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,golds,read]{if(!guard)return;guard->cardsReading_=false;
                if(std::exchange(guard->cardsAgain_,false)){guard->readCardGolds();return;}
                if(read&&guard->onChainGolds)guard->onChainGolds(golds);},Qt::QueuedConnection);});
    }
    void setQuery(const QString& label,const QString& script,const QString& ticket){
        queryLabel_=label;queryScript_=script;queryTicket_=ticket;queryChip_->setText(label.isEmpty()?QString():label+QStringLiteral("  ✕"));queryChip_->setVisible(!label.isEmpty());
        if(!label.isEmpty()){const QSignalBlocker b1(allMiners_),b2(myMiner_);allMiners_->setChecked(false);myMiner_->setChecked(false);}
        else if(!myMiner_->isChecked())allMiners_->setChecked(true);
        // The status line spoke of the ticket or address searched: it no longer does once the filter goes.
        if(label.isEmpty()&&(status_->text().startsWith("Ticket ")||status_->text().startsWith("Address ")))status_->setText("Rewards, newest first");
        fillRewardTable(rewards_);
    }
    void applyChrome(){
        setStyleSheet(WalletAccountStyle()+QStringLiteral(
            "QFrame#pgn-explorer-fact,QFrame#pgn-explorer-detail-fact{background:#061b22;border:1px solid #17434d;border-radius:8px;}"
            "QFrame#pgn-explorer-detail{background:transparent;}"
            "QLineEdit#pgn-explorer-search{font:13px 'Segoe UI';min-height:32px;padding:0 12px;border-radius:8px;border:1px solid #256573;background:#061b22;color:#e8fffb;}"
            "QLineEdit#pgn-explorer-search:focus{border-color:#69efc5;}"
            "QTreeWidget{font:13px 'Segoe UI';background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;border:1px solid #17434d;border-radius:8px;}"
            "QTreeWidget::item{padding:3px 2px;}"
            "QTableWidget#pgn-native-network-blocks::item{padding:3px 6px;border-right:1px solid #17434d;}"
            // Each value sits visibly in its column: the paid sum belongs to Rosettes paid, never to Transactions (Alex, 21 Dec 2026).
            "QTableWidget#pgn-native-network-blocks QHeaderView::section{border-right:1px solid #17434d;}"));
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);const auto orientation=width()<1120?Qt::Vertical:Qt::Horizontal;if(!splitInitialized_||body_->orientation()!=orientation){body_->setOrientation(orientation);body_->setSizes(orientation==Qt::Horizontal?QList<int>{width()*40/100,width()*60/100}:QList<int>{height()*40/100,height()*60/100});splitInitialized_=true;}}
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);startRewards();
        // The list left alone while it was out of sight is filled now, after this event.
        if(rewardsStale_)QTimer::singleShot(0,this,[this]{if(rewardsStale_)fillRewards();});}

public:
    // "Reading rosettes · 120 of 495" during the first reading of the chain, empty once done.
    std::function<void(QString)> onRewardsStep;
    std::function<void(QVector<social::ChainGold>)> onChainGolds;
    // New rewards are read. Tab 02 then asks for the tickets it shows, and for nothing else.
    std::function<void()> onRewardsRead;
    rewards::RewardStore::Ticket ticketRewards(const QString& number)const{return rewardStore_&&!rw_.restored?rewardStore_->ticket(number):rewards::RewardStore::Ticket{};}
    // The rosettes these tickets found and are not paid yet, read from this node's own file beside the interface. done
    // is called once, later, and only when the file could be read. One reading at a time: on a slow disk they would
    // pile up, so a request made during a reading is left unanswered and its view asks again. When what is already paid
    // cannot be read, nothing is answered either and the reason is kept in pgn_waiting_rosettes_problem.
    std::shared_ptr<std::atomic_bool> waitingReading_{std::make_shared<std::atomic_bool>(false)};
    void readWaitingRosettes(const QString& file,const QJsonArray& leases,std::function<void(QHash<QString,QList<int>>)> done){
        if(file.isEmpty()||!rewardStore_||rw_.restored||!done)return;
        if(waitingReading_->exchange(true))return;
        const auto reading=waitingReading_;bool paidRead=true;
        const auto kept=rewardStore_->file();const auto inMemory=kept.isEmpty()?waitingTickets(*rewardStore_,leases,&paidRead):QVector<rewards::WaitingTicket>{};
        if(!paidRead)setProperty("pgn_waiting_rosettes_problem","The rosettes already paid could not be read");
        if(kept.isEmpty()&&(inMemory.isEmpty()||!paidRead)){reading->store(false);return;}
        QThreadPool::globalInstance()->start([file,kept,inMemory,leases,reading,genesis=rw_.genesis,done=std::move(done),guard=QPointer<BlockExplorerView>(this)]{
            struct Over{std::shared_ptr<std::atomic_bool> flag;~Over(){flag->store(false);}} over{reading};
            auto tickets=inMemory;bool read=true;if(!kept.isEmpty()){rewards::RewardStore store;if(!store.openToRead(kept))return;tickets=waitingTickets(store,leases,&read);}
            if(!read){if(auto* app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[guard]{if(guard)guard->setProperty("pgn_waiting_rosettes_problem","The rosettes already paid could not be read");},Qt::QueuedConnection);return;}
            if(tickets.isEmpty())return;const auto found=rewards::waitingRosettes(file,genesis,tickets);auto* app=QCoreApplication::instance();if(!found||!app)return;
            QMetaObject::invokeMethod(app,[guard,done,counts=*found]{if(guard)done(counts);},Qt::QueuedConnection);});
    }
    // What the store knows of each ticket handed back: its report once settled, its Gold target, what is already paid.
    // read, when given, is set to false if what is already paid could not be read for one of them.
    static QVector<rewards::WaitingTicket> waitingTickets(const rewards::RewardStore& store,const QJsonArray& leases,bool* read=nullptr){
        QVector<rewards::WaitingTicket> tickets;const auto last=store.last();if(!last)return tickets;const auto today=store.target(last->height);
        for(const auto& value:leases){const auto lease=value.toObject();if(lease.value("report_root").toString().isEmpty())continue;
            rewards::WaitingTicket t;t.number=lease.value("ticket_number").toString();t.request=lease.value(lease.contains("ticket_request")?"ticket_request":"request").toString();
            t.start=lease.value("start").toString();t.end=lease.value("end").toString();t.target=today;if(t.number.isEmpty())continue;
            auto reports=store.ticketReports(t.request);if(reports.isEmpty())if(const auto one=store.report(t.request);!one.request.isEmpty())reports.append(one);
            for(const auto& report:reports)if(report.owner==lease.value("miner_script").toString()&&!report.ticket.isEmpty()&&!report.detailsRoot.isEmpty()){
                t.report=report;if(const auto target=store.target(report.targetHeight);target>0)t.target=target;break;}
            t.paid=store.paidRosettes(t.number,read);tickets.append(t);}
        return tickets;
    }
    QList<qint64> goldBlocksOf(const QString& request)const{return rewardStore_&&!rw_.restored?rewardStore_->goldBlocks(request):QList<qint64>{};}
    // Tab 02 shows the Gold merits read here: once it is opened, the read runs even while this view is hidden.
    // Social's Record ranges; nothing before the blocks are read.
    std::optional<QVector<social::RankedRange>> bestRanges(qint64 from)const{if(!rewardStore_)return {};return rewardStore_->bestRanges(from,100);}
    // The same ranges read beside the interface, by a connection of their own that only reads; answered later on the
    // interface's thread. false: the file could not be read now. A store kept in memory answers at once.
    void readBestRanges(qint64 from,std::function<void(std::optional<QVector<social::RankedRange>>,bool)> done){
        if(!done)return;if(!rewardStore_){done({},true);return;}
        const auto kept=rewardStore_->file();if(kept.isEmpty()){done(rewardStore_->bestRanges(from,100),true);return;}
        QThreadPool::globalInstance()->start([kept,from,done=std::move(done),guard=QPointer<BlockExplorerView>(this)]{
            QVector<social::RankedRange> found;bool read=false;{rewards::RewardStore store;read=store.openToRead(kept);if(read)found=store.bestRanges(from,100);}
            auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,done,found,read]{if(guard)done(read?std::optional(found):std::nullopt,read);},Qt::QueuedConnection);});
    }
    // What tab 02 shows of its tickets, by ticket number, and the Gold blocks of their reports, by request: read in one
    // go beside the interface by a connection that only reads. false: the file could not be read now.
    void readTicketsRewards(const QStringList& numbers,const QStringList& requests,std::function<void(QHash<QString,rewards::RewardStore::Ticket>,QHash<QString,QList<qint64>>,bool)> done){
        if(!done)return;if(!rewardStore_||rw_.restored){done({},{},true);return;}
        using Found=std::pair<QHash<QString,rewards::RewardStore::Ticket>,QHash<QString,QList<qint64>>>;
        const auto all=[numbers,requests](const rewards::RewardStore& store){Found found;
            for(const auto& number:numbers)found.first.insert(number,store.ticket(number));
            for(const auto& request:requests)found.second.insert(request,store.goldBlocks(request));return found;};
        const auto kept=rewardStore_->file();if(kept.isEmpty()){const auto found=all(*rewardStore_);done(found.first,found.second,true);return;}
        QThreadPool::globalInstance()->start([kept,all,done=std::move(done),guard=QPointer<BlockExplorerView>(this)]{
            Found found;bool read=false;{rewards::RewardStore store;read=store.openToRead(kept);if(read)found=all(store);}
            auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,done,found,read]{if(guard)done(found.first,found.second,read);},Qt::QueuedConnection);});
    }
    void wantRewards(){rewardsWanted_=true;startRewards();}
    // Tab 02 sees the new blocks while this view is hidden and its own snapshot stays old (Alex, 21 Dec 2026: Golds of the
    // last blocks without their merit).
    void followTip(int tip){if(tip>rw_.tip)rw_.tip=tip;if(rewardsWanted_)startRewards();}

    explicit BlockExplorerView(pgn::wallet::CoreRuntime* runtime,QWidget* parent=nullptr):BlockExplorerView(BlockExplorerServices{
      [runtime](QString hash,auto done){runtime->readBlockDetails(hash,std::move(done));},
      [runtime](int height,auto done){runtime->readBlockAtHeight(height,std::move(done));},
      [runtime](int height,auto done){runtime->readBlockPage(height,std::move(done));},
      [runtime](QString txid,QString blockHash,auto done){runtime->readTransactionDetails(txid,blockHash,std::move(done));},
      [runtime](QString hash,int offset,auto done){runtime->readBlockTransactions(hash,offset,std::move(done));},
      [runtime](QString id,QString hash,int offset,auto done){runtime->readTransactionPage(id,hash,offset,std::move(done));},
      [runtime=QPointer(runtime)](int height,auto done){if(runtime)runtime->readCoinbase(height,std::move(done));else done({},"Core is unavailable");},
      [runtime=QPointer(runtime)](int offset,auto done){if(runtime)runtime->readPublicTicketView(offset,std::move(done));else done({},"Core is unavailable");},
      // Read-only calls through the console path, which accepts any read and returns Core's own answer.
      [runtime=QPointer(runtime)](QString method,QJsonArray params,BlockExplorerServices::ValueReply done){
        static const QStringList reads{"getblockheader","getblock","getblockhash","validateaddress","decodescript"};
        if(!runtime||!reads.contains(method)){done({},"Core read unavailable");return;}
        runtime->consoleRequest(method,QJsonDocument(params).toJson(QJsonDocument::Compact),false,[done](QByteArray raw,QString error){
          const auto answer=QJsonDocument::fromJson(raw).object();
          if(error.isEmpty()&&answer.value("error").isObject())error=answer.value("error").toObject().value("message").toString("Core RPC error");
          done(answer.value("result"),error);});},runtime->runtimeDirectory()},parent,runtime->chainName()){}
    explicit BlockExplorerView(BlockExplorerServices services,QWidget* parent=nullptr,QString chain="main"):QWidget(parent),services_(std::move(services)),unit_(wallet::currencyTickerForChain(chain.toStdString())){
        setObjectName("pgn-block-explorer");applyChrome();auto* box=new QVBoxLayout(this);box->setContentsMargins(18,14,18,12);box->setSpacing(10);
        // Search and views.
        auto* bar=new QHBoxLayout;bar->setSpacing(8);search_=new QLineEdit;search_->setObjectName("pgn-explorer-search");search_->setClearButtonEnabled(true);
        search_->setPlaceholderText(services_.call?"Search a block height, block hash, transaction ID, address or ticket (#290)":"Search a block height, block hash or transaction ID");
        auto* find=new QPushButton("Search");find->setObjectName("pgn-explorer-find");find->setProperty("pgn_primary",true);
        auto* latest=new QPushButton("Latest");latest->setObjectName("pgn-explorer-latest");latest->setToolTip("Back to the newest blocks");new LoadingOutline(latest,[this]{return loadingStep();});
        bar->addWidget(search_,1);bar->addWidget(find);bar->addWidget(latest);bar->addSpacing(14);
        blocksMode_=new ChartChip("Blocks");blocksMode_->setObjectName("pgn-explorer-mode-blocks");rewardsMode_=new ChartChip("Rewards");rewardsMode_->setObjectName("pgn-explorer-mode-rewards");
        rewardsMode_->setToolTip("Every coin the chain paid, ticket by ticket: Gold, rosettes and audit pay");
        auto* modes=new QButtonGroup(this);modes->setExclusive(true);modes->addButton(blocksMode_);modes->addButton(rewardsMode_);blocksMode_->setChecked(true);
        bar->addWidget(blocksMode_);bar->addWidget(rewardsMode_);box->addLayout(bar);
        // Chain facts, on the wallet's cards.
        auto* facts=new QHBoxLayout;facts->setSpacing(10);
        const auto metric=[facts](const QString& caption,const char* name,const QString& tip,QLabel** secondary=nullptr,QFrame** frame=nullptr){
            auto* panel=new QFrame;panel->setObjectName("pgn-explorer-fact");panel->setToolTip(tip);auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(14,8,14,9);layout->setSpacing(1);
            auto* title=new QLabel(caption);title->setStyleSheet(WalletCaptionStyle());auto* value=new QLabel("—");value->setObjectName(name);value->setStyleSheet("font:600 20px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;");
            for(auto* label:{title,value})label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            layout->addWidget(title);layout->addWidget(value);if(secondary){*secondary=new QLabel;(*secondary)->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");layout->addWidget(*secondary);}if(secondary)(*secondary)->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            facts->addWidget(panel,1);if(frame)*frame=panel;return value;};
        tipHeight_=metric("LATEST BLOCK","pgn-explorer-tip-height","Height of the newest block of the verified chain",&tipAge_);
        goldHeight_=metric("GOLD BLOCKS","pgn-explorer-gold-height","Blocks won by a Gold prime gap");
        chainHeight_=metric("COORDINATION BLOCKS","pgn-explorer-coordination-blocks","Blocks that carry tickets and audits without a Gold",nullptr,&coordinationCard_);coordinationCard_->hide();
        minted_=metric("COINS ISSUED","pgn-explorer-issued","Every coin the chain has created so far");
        rosettePot_=metric("ROSETTE POT","pgn-explorer-rosette-pot","Coins set aside by the Gold blocks to pay rosettes, and not paid yet.\nThe next Gold blocks pay the audited rosettes from it. 0: everything set aside so far is paid.");
        auditPot_=metric("AUDIT POT","pgn-explorer-audit-pot","Coins set aside for the weekly audit pay");
        box->addLayout(facts);
        status_=new QLabel("Waiting for the verified native chain");status_->setObjectName("pgn-explorer-status");status_->setStyleSheet("font:12px 'Segoe UI';color:#6f9296;");status_->setWordWrap(false);status_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        summary_=new QLabel;summary_->setObjectName("pgn-explorer-summary");summary_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");summary_->hide();
        stack_=new QStackedWidget;stack_->setObjectName("pgn-explorer-pages");box->addWidget(stack_,1);
        // Blocks: the live list, and the selected block beside it.
        body_=new QSplitter(Qt::Horizontal);body_->setChildrenCollapsible(false);body_->setHandleWidth(12);stack_->addWidget(body_);
        auto* listPage=new QWidget;listPage->setMinimumWidth(440);auto* listBox=new QVBoxLayout(listPage);listBox->setContentsMargins(0,0,0,0);listBox->setSpacing(6);
        auto* listTitle=new QLabel("Latest blocks");listTitle->setStyleSheet("font:600 14px 'Segoe UI';color:#e8fffb;");listBox->addWidget(listTitle);
        blocks_=new QTableWidget(0,6);blocks_->setObjectName("pgn-native-network-blocks");blocks_->setHorizontalHeaderLabels({"Height","Age","Block","Rosettes paid","Transactions","Block hash"});
        blocks_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);blocks_->horizontalHeader()->setSectionResizeMode(3,QHeaderView::Stretch);blocks_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        blocks_->verticalHeader()->hide();blocks_->setSelectionBehavior(QAbstractItemView::SelectRows);blocks_->setEditTriggers(QAbstractItemView::NoEditTriggers);blocks_->setColumnHidden(5,true);blocks_->setAlternatingRowColors(true);blocks_->setShowGrid(false);
        blocks_->setSelectionMode(QAbstractItemView::SingleSelection);blocks_->verticalHeader()->setDefaultSectionSize(34);blocks_->setIconSize(QSize(18,21));blocks_->setItemDelegateForColumn(3,new RosetteCountDelegate(blocks_));blocks_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);blocks_->setMouseTracking(true);
        listBox->addWidget(blocks_,1);
        // Alex 20 Dec 2026: paged like tab 02 (same TablePager, page total on the left), never "Newer / Older".
        // The two buttons stay as hidden steps: the next page starts right below the last block shown.
        newer_=new QPushButton("← Newer",this);older_=new QPushButton("Older →",this);older_->setObjectName("pgn-explorer-older");newer_->setObjectName("pgn-explorer-newer");newer_->hide();older_->hide();
        auto* paging=new QGridLayout;paging->setContentsMargins(0,0,0,0);paging->setHorizontalSpacing(10);paging->setColumnStretch(0,1);paging->setColumnStretch(2,1);
        blockPageTotal_=new QLabel;blockPageTotal_->setObjectName("pgn-explorer-page-total");blockPageTotal_->setStyleSheet("color:#7fa9ad;font:12px 'Segoe UI';");paging->addWidget(blockPageTotal_,0,0);
        blockPager_=new TablePager;blockPager_->setObjectName("pgn-explorer-pager");paging->addWidget(blockPager_,0,1);
        blockPager_->onPage=[this](int wanted){
            const int tip=snapshot_.value("height").toInt(-1);if(tip<0)return;const int current=std::max(0,(tip-pageTop_)/BlockPageRows);
            if(wanted==current+1&&older_->isEnabled())older_->click();else if(wanted==current-1&&newer_->isEnabled())newer_->click();
            else page(wanted<=0?-1:std::max(0,tip-wanted*BlockPageRows));};
        listBox->addLayout(paging);
        auto* detailPage=new QFrame;detailPage->setObjectName("pgn-explorer-detail");auto* detailBox=new QVBoxLayout(detailPage);detailBox->setContentsMargins(0,0,0,0);detailBox->setSpacing(8);
        auto* detailBar=new QHBoxLayout;detailBar->setSpacing(8);detailIcon_=new QLabel;detailIcon_->hide();
        auto* titles=new QVBoxLayout;titles->setSpacing(0);detailTitle_=new QLabel("Select a block");detailTitle_->setObjectName("pgn-explorer-detail-title");detailTitle_->setStyleSheet("font:600 22px 'Segoe UI';color:#e8fffb;");
        detailSubtitle_=new QLabel;detailSubtitle_->setObjectName("pgn-explorer-detail-subtitle");detailSubtitle_->setStyleSheet("font:13px 'Segoe UI';color:#9fc4c4;");detailSubtitle_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);detailTitle_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);titles->addWidget(detailTitle_);titles->addWidget(detailSubtitle_);
        previous_=new QPushButton("‹ Previous");next_=new QPushButton("Next ›");copy_=new QPushButton("Copy details");previous_->setObjectName("pgn-explorer-previous-block");next_->setObjectName("pgn-explorer-next-block");copy_->setObjectName("pgn-explorer-copy");
        previous_->setEnabled(false);next_->setEnabled(false);copy_->setEnabled(false);copy_->setToolTip("Copy every field of this block or transaction as JSON");
        detailBar->addWidget(detailIcon_,0,Qt::AlignTop);detailBar->addLayout(titles,1);detailBar->addWidget(previous_);detailBar->addWidget(next_);detailBar->addWidget(copy_);detailBox->addLayout(detailBar);
        factsGrid_=new QGridLayout;factsGrid_->setHorizontalSpacing(8);factsGrid_->setVerticalSpacing(8);detailBox->addLayout(factsGrid_);
        auto* details=details_=new QTabWidget;details->setObjectName("pgn-explorer-detail-tabs");overview_=new QTreeWidget;overview_->setObjectName("pgn-explorer-overview");overview_->setHeaderLabels({"Block field","Value"});overview_->setColumnWidth(0,190);overview_->setRootIsDecorated(false);overview_->setAlternatingRowColors(true);details->addTab(overview_,"Overview");
        auto* txPage=new QWidget;auto* txBox=new QVBoxLayout(txPage);txBox->setContentsMargins(0,8,0,0);auto* pager=new QHBoxLayout;detailPageLabel_=new QLabel;detailPageLabel_->setObjectName("pgn-explorer-detail-page-label");detailPrevious_=new QPushButton("Previous page");detailPrevious_->setObjectName("pgn-explorer-detail-page-previous");detailNext_=new QPushButton("Next page");detailNext_->setObjectName("pgn-explorer-detail-page-next");detailPrevious_->setEnabled(false);detailNext_->setEnabled(false);pager->addWidget(detailPageLabel_,1);pager->addWidget(detailPrevious_);pager->addWidget(detailNext_);txBox->addLayout(pager);
        connect(detailPrevious_,&QPushButton::clicked,this,[this]{turnDetailPage(-1);});connect(detailNext_,&QPushButton::clicked,this,[this]{turnDetailPage(1);});
        transactions_=new QTableWidget(0,4);transactions_->setObjectName("pgn-explorer-transactions");transactions_->setHorizontalHeaderLabels({"Index","Transaction ID","Bytes","Output · "+(unit_.isEmpty()?QString("—"):unit_)});transactions_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);transactions_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::ResizeToContents);transactions_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);transactions_->horizontalHeader()->setSectionResizeMode(3,QHeaderView::ResizeToContents);transactions_->verticalHeader()->hide();transactions_->setEditTriggers(QAbstractItemView::NoEditTriggers);transactions_->setShowGrid(false);transactions_->setSelectionBehavior(QAbstractItemView::SelectRows);
        outputs_=new QTreeWidget;outputs_->setObjectName("pgn-explorer-outputs");outputs_->setHeaderLabels({"Transaction field","Value"});outputs_->setColumnWidth(0,190);txBox->addWidget(transactions_,1);txBox->addWidget(outputs_,1);details->addTab(txPage,"Transactions");
        const auto rewardTable=[this](const char* name){auto* table=new QTableWidget(0,8);table->setObjectName(name);table->setHorizontalHeaderLabels({"Block","Time","Reward","Ticket","Miner","Gap","Merit","Amount · "+(unit_.isEmpty()?QString("—"):unit_)});
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);table->horizontalHeader()->setSectionResizeMode(4,QHeaderView::Stretch);{int c=0;for(const int w:{70,100,215,100,0,70,80,140}){if(w)table->setColumnWidth(c,w);++c;}}for(const int c:{0,5,6,7})table->horizontalHeaderItem(c)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
            table->verticalHeader()->hide();table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);table->setAlternatingRowColors(true);table->setShowGrid(false);table->verticalHeader()->setDefaultSectionSize(32);table->setIconSize(QSize(16,19));table->setWordWrap(false);table->setTextElideMode(Qt::ElideMiddle);return table;};
        auto* rewardsTab=new QWidget;auto* rewardsTabBox=new QVBoxLayout(rewardsTab);rewardsTabBox->setContentsMargins(0,8,0,0);blockRewardsNote_=new QLabel;blockRewardsNote_->setObjectName("pgn-explorer-block-rewards-note");blockRewardsNote_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");blockRewardsNote_->setWordWrap(true);
        blockRewards_=rewardTable("pgn-explorer-block-rewards");blockRewards_->setColumnHidden(0,true);blockRewards_->setColumnHidden(1,true);rewardsTabBox->addWidget(blockRewardsNote_);rewardsTabBox->addWidget(blockRewards_,1);details->addTab(rewardsTab,"Rewards");
        detailBox->addWidget(details,1);body_->addWidget(listPage);body_->addWidget(detailPage);body_->setStretchFactor(0,2);body_->setStretchFactor(1,3);
        // Rewards: every coin paid, ticket by ticket.
        auto* rewardsPage=new QWidget;rewardsPage->setObjectName("pgn-explorer-rewards-page");auto* rewardsBox=new QVBoxLayout(rewardsPage);rewardsBox->setContentsMargins(0,0,0,0);rewardsBox->setSpacing(8);
        auto* filters=new QHBoxLayout;filters->setSpacing(6);allMiners_=new ChartChip("All miners");allMiners_->setObjectName("pgn-explorer-rewards-all");myMiner_=new ChartChip("My miner");myMiner_->setObjectName("pgn-explorer-rewards-mine");
        myMiner_->setToolTip("Only what the address this Horizon mines with received");allMiners_->setChecked(true);
        filters->addWidget(allMiners_);filters->addWidget(myMiner_);
        queryChip_=new ChartChip({},false);queryChip_->setObjectName("pgn-explorer-rewards-query");queryChip_->setToolTip("Clear this filter");queryChip_->hide();filters->addWidget(queryChip_);filters->addSpacing(16);
        auto* kinds=new QButtonGroup(this);kinds->setExclusive(true);
        for(const auto& [label,kind,filtered]:{std::tuple{"All rewards",rewards::Kind::Gold,false},std::tuple{"Gold",rewards::Kind::Gold,true},std::tuple{"Rosettes",rewards::Kind::Silver,true},std::tuple{"Audit pay",rewards::Kind::Audit,true}}){
            auto* chip=new ChartChip(label);chip->setObjectName(QString("pgn-explorer-rewards-kind-%1").arg(QString(label).toLower().replace(' ','-')));kinds->addButton(chip);filters->addWidget(chip);if(!filtered)chip->setChecked(true);
            connect(chip,&QPushButton::clicked,this,[this,kind,filtered]{kindFilter_=kind;kindFiltered_=filtered;fillRewardTable(rewards_);});}
        filters->addStretch();rewardsBox->addLayout(filters);
        rewardsSummary_=new QLabel;rewardsSummary_->setObjectName("pgn-explorer-rewards-summary");rewardsSummary_->setTextFormat(Qt::RichText);rewardsSummary_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);rewardsSummary_->setStyleSheet("font:13px 'Segoe UI';color:#9fc4c4;");rewardsBox->addWidget(rewardsSummary_);
        rewards_=rewardTable("pgn-explorer-rewards");rewardsBox->addWidget(rewards_,1);
        rewardsProgress_=new QLabel;rewardsProgress_->setObjectName("pgn-explorer-rewards-progress");rewardsProgress_->setStyleSheet("font:12px 'Segoe UI';color:#6f9296;");rewardsProgress_->setWordWrap(true);rewardsBox->addWidget(rewardsProgress_);
        stack_->addWidget(rewardsPage);box->addWidget(status_);
        presentRewardsProgress();
        connect(blocksMode_,&QPushButton::clicked,this,[this]{showBlocks();});connect(rewardsMode_,&QPushButton::clicked,this,[this]{showRewards();});
        connect(allMiners_,&QPushButton::clicked,this,[this]{allMiners_->setChecked(true);myMiner_->setChecked(false);setQuery({},{},{});});
        connect(myMiner_,&QPushButton::clicked,this,[this](bool on){setRewardsMineOnly(on);});
        connect(queryChip_,&QPushButton::clicked,this,[this]{setQuery({},{},{});});
        const auto openReward=[this](QTableWidget* table,int row){if(auto* item=table->item(row,0)){const auto hash=item->data(Qt::UserRole).toString();if(!hash.isEmpty()){showBlocks();inspectHash(hash);}}};
        connect(rewards_,&QTableWidget::cellDoubleClicked,this,[this,openReward](int row,int){openReward(rewards_,row);});
        connect(blockRewards_,&QTableWidget::cellDoubleClicked,this,[this](int row,int column){if(column==4)if(auto* item=blockRewards_->item(row,4)){const auto script=item->data(Qt::UserRole).toString();showAddress(script,addresses_.value(script,explorerShortHash(script,6)));}});
        connect(rewards_,&QTableWidget::cellClicked,this,[this](int row,int column){if(column==4)if(auto* item=rewards_->item(row,4)){const auto script=item->data(Qt::UserRole).toString();if(script!=queryScript_)showAddress(script,addresses_.value(script,explorerShortHash(script,6)));}});
        connect(previous_,&QPushButton::clicked,this,[this]{inspectHash(selected_.value("previousblockhash").toString());});connect(next_,&QPushButton::clicked,this,[this]{inspectHash(selected_.value("nextblockhash").toString());});
        connect(overview_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* item,int){const auto hash=item->data(0,Qt::UserRole).toString();if(!hash.isEmpty())inspectHash(hash);else QApplication::clipboard()->setText(item->text(1));});
        connect(blocks_,&QTableWidget::cellClicked,this,[this](int row,int){if(auto* item=blocks_->item(row,5))inspectHash(item->text());});connect(transactions_,&QTableWidget::cellClicked,this,[this](int row,int){transaction(row);});
        connect(outputs_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* item,int){const auto id=item->data(0,Qt::UserRole).toString();if(!id.isEmpty()){inspectTransaction(id);return;}const auto address=item->data(0,Qt::UserRole+2).toString();if(!address.isEmpty())inspect(address);});
        connect(find,&QPushButton::clicked,this,[this]{inspect(search_->text());});connect(search_,&QLineEdit::returnPressed,this,[this]{inspect(search_->text());});connect(latest,&QPushButton::clicked,this,[this]{pageTop_=-1;showBlocks();page(-1);});
        connect(older_,&QPushButton::clicked,this,[this]{if(auto* last=blocks_->item(blocks_->rowCount()-1,0))page(std::max(0,last->text().toInt()-1));});connect(newer_,&QPushButton::clicked,this,[this]{const int tip=snapshot_.value("height").toInt(-1);page(tip>=0&&pageTop_+BlockPageRows>=tip?-1:pageTop_+BlockPageRows);});
        connect(copy_,&QPushButton::clicked,this,[this]{const auto value=selectedTransaction_.isEmpty()?selected_:selectedTransaction_;if(!value.isEmpty())QApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Indented)));});
    }
    bool rewardsReading()const{return rw_.reading;}
    void showAllRewards(){setRewardsMineOnly(false);setQuery({},{},{});}
    void showBlocks(){blocksMode_->setChecked(true);stack_->setCurrentIndex(0);}
    void showRewards(){rewardsMode_->setChecked(true);stack_->setCurrentIndex(1);fillRewardTable(rewards_);startRewards();}
    void setRewardsMineOnly(bool on){
        myMiner_->setChecked(on);allMiners_->setChecked(!on);if(on){queryLabel_.clear();queryScript_.clear();queryTicket_.clear();queryChip_->hide();}
        fillRewardTable(rewards_);
    }
    // The address this Horizon mines with: "My miner" and the "You" marks follow it.
    void setMiningIdentity(const QString& address){
        if(address==mineAddress_)return;mineAddress_=address;mineScript_.clear();
        // A segwit v0 address gives its script at once; any other form asks the Core, again later if the Core is not up yet.
        if(const auto script=pgn::social::segwitV0Script(address);!script.isEmpty()){mineScript_=script;refreshMinerCells();}
        fillRewardTable(rewards_);lookupMine();
    }
    void lookupMine(){
        if(mineAddress_.isEmpty()||!mineScript_.isEmpty()||mineLookup_||!services_.call)return;
        const QPointer<BlockExplorerView> guard(this);const auto address=mineAddress_;mineLookup_=true;
        services_.call("validateaddress",{address},[guard,address](QJsonValue value,QString error){if(!guard)return;guard->mineLookup_=false;if(guard->mineAddress_!=address)return;const auto info=value.toObject();
            if(!error.isEmpty()||!info.value("isvalid").toBool())return;guard->mineScript_=info.value("scriptPubKey").toString();guard->addresses_.insert(guard->mineScript_,info.value("address").toString(address));
            guard->fillRewardTable(guard->rewards_);guard->refreshMinerCells();});
    }
    void showAddress(const QString& script,const QString& label){showRewards();setQuery(label,script,{});status_->setText("Address "+addresses_.value(script,label)+" · every reward it received from a Gold block");}
    void inspectHash(const QString& hash){const auto token=++detailGeneration_;detailBusy_=true;status_->setText("Loading block details…");const QPointer<BlockExplorerView> guard(this);services_.block(hash.trimmed().toLower(),[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});}
    void inspectTransaction(const QString& txid,const QString& blockHash={},int offset=0){const auto token=++detailGeneration_;detailBusy_=true;transactionRequest(txid.trimmed().toLower(),blockHash.toLower(),token,offset);}
    void inspect(const QString& query){rowOpened_=false;const auto text=query.trimmed();bool ok=false;const auto number=text.toInt(&ok);++searchGeneration_;
        static const QRegularExpression ticket("^(?:#|ticket\\s*)(\\d{1,9})$",QRegularExpression::CaseInsensitiveOption);
        if(ok&&number>=0){showBlocks();const auto token=++detailGeneration_;detailBusy_=true;status_->setText("Loading block details…");const QPointer<BlockExplorerView> guard(this);services_.height(number,[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});return;}
        if(const auto m=ticket.match(text);m.hasMatch()){++detailGeneration_;detailBusy_=false;showRewards();setQuery("Ticket "+m.captured(1),{},m.captured(1));status_->setText("Ticket "+m.captured(1)+" · every coin it was paid");return;}
        const auto hash=text.toLower();const auto token=++detailGeneration_;
        static const QRegularExpression id("^[0-9a-f]{64}$");
        if(!id.match(hash).hasMatch()){detailBusy_=false;
            if(!services_.call||text.isEmpty()){status_->setText("Enter a block height or a 64-character block / transaction ID");return;}
            // Not a number nor a hash: an address, if Core says it is one.
            status_->setText("Looking up address…");const QPointer<BlockExplorerView> guard(this);const auto generation=searchGeneration_;
            services_.call("validateaddress",{text},[guard,generation,text](QJsonValue value,QString error){if(!guard||guard->searchGeneration_!=generation)return;const auto info=value.toObject();
                if(!error.isEmpty()||!info.value("isvalid").toBool()){guard->status_->setText("Not a block height, block hash, transaction ID, ticket (#290) or address of this chain");return;}
                const auto script=info.value("scriptPubKey").toString();guard->addresses_.insert(script,info.value("address").toString(text));guard->showAddress(script,explorerShortHash(info.value("address").toString(text),7));});
            return;}
        showBlocks();detailBusy_=true;status_->setText("Looking up block or transaction…");const QPointer<BlockExplorerView> guard(this);
        services_.block(hash,[guard,token,hash](QJsonObject block,QString error){if(!guard||guard->detailGeneration_!=token)return;
            if(error.startsWith("Core RPC error (-5):")){guard->transactionRequest(hash,{},token);return;}
            guard->detailBusy_=false;guard->presentBlock(block,error);
        });
    }
    // Alex 20 Dec 2026 16:55: the live snapshot reads the last 12 blocks only, so the first page stopped half way until a
    // page was clicked. Its older rows come from the page already shown, by parent hash; what is still missing is read once.
    QJsonArray completedLiveRows(QJsonArray rows)const{
        const auto shown=snapshot_.value("blocks").toArray();
        for(const auto& entry:shown){if(rows.size()>=BlockPageRows)break;const auto last=rows.last().toObject(),row=entry.toObject();
            if(row.value("height").toInteger(-1)==last.value("height").toInteger()-1&&row.value("hash")==last.value("previousblockhash"))rows.append(row);}
        return rows;
    }
    void fillLivePage(int tip){
        if(fillTip_==tip||!services_.page)return;fillTip_=tip;const QPointer<BlockExplorerView> guard(this);
        services_.page(-1,[guard](QJsonObject value,QString error){if(!guard)return;if(!error.isEmpty()){guard->fillTip_=-1;return;}
            if(guard->followLatest_&&value.contains("tip_height")&&value.value("height").toInt(-1)>=guard->pageTop_)guard->presentSnapshot(value);});
    }
    void presentSnapshot(QJsonObject value,QString error={}){
        if(!error.isEmpty()){status_->setText(error);return;}lookupMine();if(!followLatest_&&!value.contains("tip_height"))return;
        auto rows=value.value("blocks").toArray();if(rows.size()>25){status_->setText("Block page exceeds its verified bound");return;}
        bool shortPage=false;if(!value.contains("tip_height")&&!rows.isEmpty()){rows=completedLiveRows(rows);value.insert("blocks",rows);
            shortPage=rows.size()<BlockPageRows&&rows.last().toObject().value("height").toInteger()>0;}
        snapshot_=value;const auto selectedHash=selected_.value("hash").toString();const QSignalBlocker blockSignals(blocks_);const int scroll=blocks_->verticalScrollBar()->value();blocks_->setUpdatesEnabled(false);blocks_->setRowCount(rows.size());if(!rows.isEmpty())pageTop_=rows.first().toObject().value("height").toInt();int selectedRow=-1;
        const auto now=QDateTime::currentSecsSinceEpoch();
        for(int i=0;i<rows.size();++i){const auto row=rows[i].toObject();const QString hash=row.value("hash").toString();const bool gold=row.value("proof_type")=="prime_gap";const auto time=row.value("time").toInteger();
            const QStringList cells{QString::number(row.value("height").toInteger()),explorerAge(time,now),gold?"Gold":"Coordination",QString{},QString::number(row.value("nTx").toInteger()),hash};
            for(int c=0;c<cells.size();++c){auto* item=blocks_->item(i,c);if(!item){item=new QTableWidgetItem;blocks_->setItem(i,c,item);}if(c!=3&&item->text()!=cells[c])item->setText(cells[c]);}
            auto* proof=blocks_->item(i,2);if(proof->data(Qt::UserRole).toBool()!=gold||proof->icon().isNull()==gold){proof->setData(Qt::UserRole,gold);proof->setIcon(gold?gapRosetteIcon(MeritTier::Gold,false):QIcon{});}
            proof->setForeground(gold?QColor("#ffd700"):QColor("#9fc4c4"));proof->setToolTip(gold?"A Gold prime gap won this block":"Tickets and audits, without a Gold");
            blocks_->item(i,0)->setFont(QFont("Consolas",10,QFont::DemiBold));blocks_->item(i,1)->setToolTip(QDateTime::fromSecsSinceEpoch(time).toLocalTime().toString("yyyy-MM-dd HH:mm:ss"));
            blocks_->item(i,0)->setToolTip(hash);if(hash==selectedHash)selectedRow=i;}
        if(selectedRow>=0)blocks_->selectRow(selectedRow);else blocks_->clearSelection();blocks_->verticalScrollBar()->setValue(scroll);blocks_->setUpdatesEnabled(true);
        refreshBlockRosettes();if(shortPage)fillLivePage(value.value("height").toInt(-1));
        // A block that just arrived lights up for a moment at the top of the list.
        if(followLatest_&&!rows.isEmpty()){const int top=rows.first().toObject().value("height").toInt();
            if(listedTop_>=0&&top>listedTop_){for(int c=0;c<5;++c)if(auto* item=blocks_->item(0,c))item->setBackground(QColor("#0d4948"));const QPointer<BlockExplorerView> guard(this);
                QTimer::singleShot(2600,this,[guard]{if(!guard)return;for(int c=0;c<5;++c)if(auto* item=guard->blocks_->item(0,c))item->setBackground(QBrush());});}
            listedTop_=std::max(listedTop_,top);}
        const int bottom=rows.isEmpty()?0:rows.last().toObject().value("height").toInt();older_->setEnabled(!rows.isEmpty()&&bottom>0);newer_->setEnabled(pageTop_<value.value("height").toInt());
        if(blockPager_){const int tip=value.value("height").toInt(-1);const int pages=tip<0?1:std::max(1,(tip+BlockPageRows)/BlockPageRows);
            const int current=tip<0||rows.isEmpty()?0:std::clamp((tip-pageTop_+BlockPageRows-1)/BlockPageRows,0,pages-1);
            blockPager_->setPages(current,pages,tip>=0);blockPageTotal_->setText(tip<0?QString{}:pages==1?QStringLiteral("1 page"):QString("%L1 pages").arg(pages));}const auto ledger=value.value("height").toInteger(-1);const bool exactLedger=wallet::explorerCount(value,"height",2147483647);const bool exactGold=exactLedger&&wallet::explorerCount(value,"gold_blocks",ledger);const auto gold=value.value("gold_blocks").toInteger();goldHeight_->setText(exactGold?QString::number(gold):"—");chainHeight_->setText(exactGold?QString::number(ledger-gold):"—");coordinationCard_->setVisible(exactGold&&ledger-gold>0);const auto heightTip=exactLedger?QString("Total chain height: %1. Gold and coordination counts exclude genesis.").arg(ledger):QString("Total chain height unavailable");goldHeight_->setToolTip(heightTip);chainHeight_->setToolTip(heightTip);minted_->setText(explorerAtomicAmount(value.value("minted_atomic").toString(),unit_));
        rosettePot_->setText(value.contains("near_miss_pool_atomic")?explorerAtomicAmount(value.value("near_miss_pool_atomic").toString(),unit_):QString("—"));auditPot_->setText(value.contains("audit_pool_atomic")?explorerAtomicAmount(value.value("audit_pool_atomic").toString(),unit_):QString("—"));
        tipHeight_->setText(exactLedger?QString::number(ledger):"—");
        if(followLatest_&&!rows.isEmpty())tipAge_->setText(explorerAge(rows.first().toObject().value("time").toInteger(),now));
        summary_->setText("Gold closes a mining epoch. Coordination records carry tickets and audits.");if(selectedTransaction_.isEmpty()&&!detailBusy_)status_->setText("Verified chain snapshot · "+value.value("observed_utc").toString());
        if(selected_.isEmpty()&&selectedTransaction_.isEmpty()&&!detailBusy_&&!rows.isEmpty())inspectHash(rows.first().toObject().value("hash").toString());
        // Rewards follow the tip: the new blocks are read after the ones already read.
        if(exactLedger){if(value.contains("genesis"))rw_.genesis=value.value("genesis").toString();rw_.tip=std::max<int>(rw_.tip,int(value.value("tip_height").toInteger(ledger)));if(isVisible()||rewardsWanted_)startRewards();}
    }
};
}
