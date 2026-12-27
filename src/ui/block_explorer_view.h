#pragma once
// Block explorer of the wallet's 02 NETWORK page (redone on 23 Dec 2026 on the earlier view's proven logic).
//
//   ┌ ‹ back · search with suggestions ───────────────── [Blocks][Rewards][Miners][Records][Charts] ┐
//   │ cards: latest block · Gold blocks · coins issued · rosette pot · audit pot                     │
//   │ Blocks:  who found each block │ the block: its Gold, who was paid, what it inscribed, tickets  │
//   │ Rewards: every coin paid, or everything one miner or one ticket received                       │
//   │ Miners: shares of the Golds · Records: the best merits · Charts: the history of the chain      │
//   └─────────────────────────────────────────────────────────────────────────────────────────────────┘
// Everything that names a block, a miner, a ticket or a transaction opens it with one click or Enter, and Back returns.
// What the earlier view proved is kept: the latest request wins (generation tokens), a refresh keeps the selected
// block and the table items, amounts stay exact, pages never skip a block, a hash falls back to a transaction only on
// Core's missing-block answer, and the page turns vertical under 1120 px. The store is read beside the interface.
#include "wallet/core_runtime.h"
#include "wallet/currency_units.h"
#include "wallet/exact_rpc_money.h"
#include "wallet/explorer_projection.h"
#include "wallet/public_work_merge.h"
#include "social/social_chain_gold.h"
#include "social/social_mining_operator.h"
#include "ui/block_rewards.h"
#include "ui/explorer_chart.h"
#include "ui/explorer_duel.h"
#include "ui/explorer_words.h"
#include "science/published_gaps_json.h"
#include <QFileDialog>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QCalendarWidget>
#include <QWidgetAction>
#include "ui/menu_content.h"
#include <QTextCharFormat>
#include "ui/explorer_life.h"
#include "ui/kept_explorer.h"
#include "ui/network_power.h"
#include "ui/chain_catch_up.h"
#include "ui/explorer_widgets.h"
#include "ui/node_presence.h"
#include "ui/screen_motion.h"
#include "ui/compute_lease_presentation.h"
#include "ui/reward_store.h"
#include "ui/waiting_rosettes.h"
#include "ui/gap_rosette.h"
#include "ui/loading_outline.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/render/chart_chip.h"
#include "ui/tab_pages.h"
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
#include <QKeySequence>
#include <QListWidget>
#include <QShortcut>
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
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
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
// Every figure of this page is written the English way, as its words are, whatever the language of the computer.
inline QString explorerNumber(qint64 n){return QLocale(QLocale::English).toString(n);}
// Two decimals are enough to read an amount; "≈" says it was rounded, the exact one is on hover and in every export.
inline QString explorerCoins(qint64 atomic,bool column=false){
 constexpr qint64 Coin=10000000000,Cent=Coin/100;const qint64 cents=atomic/Cent+(atomic%Cent>=Cent/2?1:0);
 if(atomic>0&&!cents)return QStringLiteral("< 0.01");
 const auto whole=(atomic%Cent?QStringLiteral("≈ "):QString())+explorerNumber(cents/100);return !column&&atomic%Coin==0?whole:whole+QString(".%1").arg(cents%100,2,10,QChar('0'));
}
// A height or a ticket typed or pasted with its thousands apart, whatever the country writes between them: 12,345 · 12.345 · 12 345.
inline QString explorerTyped(const QString& typed){
 static const QRegularExpression grouped(QStringLiteral("^(?:#|ticket\\s*)?\\d{1,3}(?:[ ,.'\u2019\u00a0\u202f]\\d{3})+$"),QRegularExpression::CaseInsensitiveOption),between(QStringLiteral("(?<=\\d)[ ,.'\u2019\u00a0\u202f](?=\\d)"));
 auto text=typed.trimmed();return grouped.match(text).hasMatch()?text.remove(between):text;
}
// A Gold beside the public list, for the same gap: the smaller start has the higher merit. The two starts are compared exactly,
// so a Gold that is itself in the list never beats itself. Without the start of the list, the merits need a margin to differ.
enum class PublicPlace{Unlisted,Below,Itself,Above};
inline PublicPlace explorerPublicPlace(const QString& lower,double merit,const QString& listedLower,double listed){
 if(!std::isfinite(listed)||!std::isfinite(merit))return PublicPlace::Unlisted;
 if(!lower.isEmpty()&&!listedLower.isEmpty())return lower==listedLower?PublicPlace::Itself:lower.size()<listedLower.size()||(lower.size()==listedLower.size()&&lower<listedLower)?PublicPlace::Above:PublicPlace::Below;
 return merit>listed*(1+1e-9)?PublicPlace::Above:PublicPlace::Below;
}
// A hash cut in its middle, as every explorer shows it: the start and the end are what people compare.
inline QString explorerConfirmations(qint64 n){return explorerNumber(n)+(n==1?" confirmation":" confirmations");}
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

// The age of a block in a column already named Age.
inline QString explorerShortAge(qint64 seconds,qint64 now){auto text=explorerAge(seconds,now);if(text.endsWith(" ago"))text.chop(4);return text;}

// "49 min", "1 h 12 min": a length of time, as a person says it.
inline QString explorerDuration(qint64 seconds){
 if(seconds<60)return QString("%1 s").arg(std::max<qint64>(0,seconds));if(seconds<3600)return QString("%1 min").arg(seconds/60);
 if(seconds<86400)return seconds%3600/60?QString("%1 h %2 min").arg(seconds/3600).arg(seconds%3600/60):QString("%1 h").arg(seconds/3600);
 return seconds%86400/3600?QString("%1 d %2 h").arg(seconds/86400).arg(seconds%86400/3600):QString("%1 d").arg(seconds/86400);
}
// A day as people type it: "2026-12-20", "2026-12-20 14:30", "20 Dec", "today", "yesterday". Not a day: invalid.
inline QDateTime explorerDay(const QString& typed,const QTimeZone& zone,const QDateTime& now=QDateTime::currentDateTime()){
 const auto text=typed.trimmed().toLower();const auto today=now.toTimeZone(zone).date();if(text=="today")return today.startOfDay(zone);if(text=="yesterday")return today.addDays(-1).startOfDay(zone);
 static const QRegularExpression stamp("^(\\d{4})-(\\d{1,2})-(\\d{1,2})(?:[ t](\\d{1,2}):(\\d{2}))?$"),spoken("^(\\d{1,2}) ?([a-z]{3,9})\\.?(?: (\\d{4}))?$");
 if(const auto m=stamp.match(text);m.hasMatch()){const QDate day(m.captured(1).toInt(),m.captured(2).toInt(),m.captured(3).toInt());return m.captured(4).isEmpty()?day.startOfDay(zone):QDateTime(day,QTime(m.captured(4).toInt(),m.captured(5).toInt()),zone);}
 if(const auto m=spoken.match(text);m.hasMatch()){const auto months=QLocale(QLocale::English);for(int i=1;i<=12;++i)if(months.monthName(i,QLocale::LongFormat).toLower().startsWith(m.captured(2))){QDate day(m.captured(3).isEmpty()?today.year():m.captured(3).toInt(),i,m.captured(1).toInt());if(m.captured(3).isEmpty()&&day>today)day=day.addYears(-1);return day.startOfDay(zone);}}
 return {};
}
inline QString explorerOrdinal(qint64 n){const int last=int(n%10),teen=int(n%100);return QString::number(n)+(teen>=11&&teen<=13?"th":last==1?"st":last==2?"nd":last==3?"rd":"th");}
// Was this block found just now, or is the node catching up? The clock of the computer says it when it is right. When it is
// wrong, the rhythm does: a live block comes as long after the one before as their two dates are apart (age, waited, apart: seconds).
inline bool explorerNews(qint64 age,qint64 waited,qint64 apart,int more){
 if(more<1)return false;if(age>=-120&&age<=600)return true;return more==1&&waited>=120&&std::abs(waited-apart)<=120;
}
// One or two sentences a person would say of this Gold, from the numbers of the store and nothing else.
inline QString explorerStory(const rewards::RewardStore::Story& s,int height,const QString& who,bool you){
 if(!s.read)return {};const auto their=you?QString("your"):QString("their");
 // A block may be dated before the one it follows, and the date of that one may be missing: nothing is then said of the time.
 auto text=who+" found this Gold"+(height==1?QString(" at the start of the chain"):!s.timed||s.since<0?QString():s.since==0?QString(" in the same second as block %1").arg(height-1):QString(" %1 after block %2").arg(explorerDuration(s.since)).arg(height-1));
 if(height>1&&!s.chainBetter)text+=". It had the best merit of the whole chain when it was found";
 else if(s.weekGolds>=20&&s.weekBetter<10)text+=QString(". It had the %1 merit of the %2 Golds found in the 7 days up to it").arg(s.weekBetter?explorerOrdinal(s.weekBetter+1)+" best":QString("best")).arg(s.weekGolds);
 QStringList more;if(s.nth==1)more<<their+" first Gold on this chain";else if(s.streak>=3)more<<their+" "+explorerOrdinal(s.streak)+" Gold in a row";else if(s.nth%50==0)more<<their+" "+explorerOrdinal(s.nth)+" Gold";
 if(height%100==0)more<<QString("block %1 of the chain").arg(height);
 return text+(more.isEmpty()?QString("."):". It is "+more.join(", and ")+".");
}

class BlockExplorerView final:public QWidget {
    BlockExplorerServices services_;QString unit_;quint64 detailGeneration_{},pageGeneration_{},rewardsGeneration_{},searchGeneration_{};bool detailBusy_{},splitInitialized_{},rewardsWanted_{},rowOpened_{};
    QSplitter* body_{};QStackedWidget* stack_{};QLabel *status_,*summary_,*chainHeight_,*goldHeight_,*minted_,*tipHeight_,*tipAge_,*rosettePot_,*auditPot_,*detailTitle_,*detailSubtitle_,*detailIcon_;
    QFrame* coordinationCard_{};QPushButton *previous_,*next_,*copy_,*back_,*openBlock_;QLineEdit* search_;ExplorerTable *blocks_,*blockRewards_,*rewards_,*payees_,*inscribed_,*settled_,*miners_,*records_;QTableWidget* transactions_;QTreeWidget *overview_,*outputs_;QTabWidget* details_;
    QLabel* detailPageLabel_;QPushButton *detailPrevious_,*detailNext_,*older_,*newer_;ChartChip *blocksMode_,*rewardsMode_,*minersMode_,*recordsMode_,*chartsMode_,*allMiners_,*myMiner_,*queryChip_,*byMiner_,*everyCoin_;QLabel *rewardsSummary_,*rewardsProgress_,*blockRewardsNote_,*inscribedNote_,*settledNote_;
    QLabel *goldPace_,*mintedNote_,*rosetteNote_,*goldMerit_,*goldGap_,*goldFacts_;QFrame *goldPanel_,*subject_;MeritScale* scale_;QStackedWidget* paidStack_;
    QVector<ExplorerTile*> tiles_,subjectTiles_;QLabel* subjectTitle_;QPushButton* subjectCopy_;QString subjectAddress_;TablePager *rewardsPager_{},*recordsPager_{};QListWidget* suggestions_{};ExplorerChart* chart_{};
    QJsonObject selected_,selectedTransaction_,snapshot_;int pageTop_{-1},listedTop_{-1};bool followLatest_{true};
    // Alex 20 Dec 2026: the same pager as tab 02 (TablePager), one page = one Core block page.
    bool listHeld_{},workBehind_{};int awaited_{};QString tipOwner_;QLabel* absent_{};
    static constexpr int BlockPageRows=25;int fillTip_{-1};TablePager* blockPager_{};QLabel* blockPageTotal_{};
    // Rewards, read block after block from 1 to the tip.
    struct RewardState { std::optional<rewards::Policy> policy;std::unique_ptr<rewards::Ledger> ledger;
        int tip{-1};QString genesis;bool reading{},ticketsRead{},retried{},fresh{};QString problem;int ticketOffset{};
        // restored: the blocks come from the disk and the chain has not confirmed the last one yet. They are shown, nothing is
        // written. astray: the chain has another block at a height kept: nothing of the disk is shown any more.
        bool restored{},astray{};int askedTip{-1};
        QElapsedTimer problemAt; };  // a problem is retried 30 s later, never kept for good (Fable audit of lots 141-142)
    RewardState rw_;QHash<QString,QString> addresses_;QSet<QString> addressPending_;bool mineLookup_{};QStringList linkedScripts_;QString mineScript_,mineAddress_,queryScript_,queryLabel_,queryTicket_;
    rewards::Kind kindFilter_{};bool kindFiltered_{};
    enum Page{BlocksPage,RewardsPage,MinersPage,RecordsPage,ChartsPage};
    enum Part{Details,Transactions,Paid,Inscribed,Tickets};   // the parts of a block, as the tiles open them
    // ---- Reading the store beside the interface ----
    // The store kept in memory answers at once; the file is read by a thread and a connection of its own.
    template<class Found> void beside(std::function<Found(const rewards::RewardStore&)> read,std::function<void(Found)> show,bool away=false,std::function<void()> failed={}){
        if(!rw_.astray)readStore<Found>(std::move(read),std::move(show),away,std::move(failed));
    }
    template<class Found> void readStore(std::function<Found(const rewards::RewardStore&)> read,std::function<void(Found)> show,bool away=false,std::function<void()> failed={}){
        if(!rewardStore_)return;const auto kept=rewardStore_->file();if(kept.isEmpty()&&!away){show(read(*rewardStore_));return;}
        // away: a long reading or a file to write, never on the thread of the window, even when the store is in memory.
        QThreadPool::globalInstance()->start([kept,image=kept.isEmpty()?rewardStore_->image():QByteArray(),read=std::move(read),show=std::move(show),failed=std::move(failed),guard=QPointer<BlockExplorerView>(this)]{
            Found found{};bool opened=false;{rewards::RewardStore store;opened=kept.isEmpty()?store.openImage(image):store.openToRead(kept);if(opened)found=read(store);}
            auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,show,failed,found,opened]{if(!guard)return;if(opened){show(found);return;}if(failed)failed();guard->say("The rewards kept on this disk could not be read just now",true);},Qt::QueuedConnection);});
    }
    void say(const QString& text,bool problem=false){if(problem)sought_.clear();status_->setStyleSheet(problem?"font:12px 'Segoe UI';color:#ffad4a;":"font:12px 'Segoe UI';color:#6f9296;");status_->setText(text);}
    QString money(qint64 atomic)const{return explorerAmountUnit(explorerCoins(atomic),unit_);}
    QString exactly(qint64 atomic)const{return explorerAmountUnit(wallet::formatAtomicPgn(atomic,true),unit_);}
    void coinCell(ExplorerTable* table,int row,int column,qint64 atomic)const{table->cell(row,column,explorerCoins(atomic,true),true)->setToolTip(exactly(atomic));}
    void coinLabel(QLabel* label,const QJsonValue& value)const{const auto exact=explorerAtomicAmount(value.toString(),unit_);label->setText(exact==QStringLiteral("—")?exact:money(value.toString().toLongLong()));label->setToolTip(exact);label->setProperty("pgn_coins",value.toString().toDouble());}

    // ---- Going back ----
    // Where the user is: a page, and the block, transaction, miner or ticket open in it.
    struct Place { int page{},part{};QString block,transaction,label,script,ticket;bool mine{},live{};
        bool operator==(const Place& o)const{return page==o.page&&live==o.live&&block==o.block&&transaction==o.transaction&&script==o.script&&ticket==o.ticket&&mine==o.mine;} };
    QVector<Place> visited_,ahead_;int wantedPart_{-1};
    Place place()const{Place p;p.page=stack_->currentIndex();p.part=details_->currentIndex();
        if(p.page==BlocksPage&&liveOpen())p.live=true;
        else if(p.page==BlocksPage){p.block=selected_.value("hash").toString();p.transaction=selectedTransaction_.value("txid").toString();}
        else if(p.page==RewardsPage){p.label=queryLabel_;p.script=queryScript_;p.ticket=queryTicket_;p.mine=myMiner_->isChecked();}return p;}
    // Called before the view goes elsewhere at the user's request.
    // The search field speaks of what it opened: any other way of moving empties it.
    QString sought_;
    void leave(){if(const auto kept=std::exchange(sought_,QString{});search_->text()!=kept)search_->clear();const auto here=place();if(here.page==BlocksPage&&!here.live&&here.block.isEmpty()&&here.transaction.isEmpty())return;ahead_.clear();if(visited_.isEmpty()||!(visited_.last()==here))visited_.append(here);back_->setEnabled(true);}
    void travel(QVector<Place>& from,QVector<Place>& to){
        sought_.clear();search_->clear();
        const auto here=place();while(!from.isEmpty()&&from.last()==here)from.removeLast();
        if(!from.isEmpty()){to.append(here);const auto p=from.takeLast();
            if(p.live)openLive();
            else if(p.page==BlocksPage){openPage(BlocksPage);wantedPart_=p.part;if(!p.transaction.isEmpty())openTransaction(p.transaction);else openHash(p.block);}
            else if(p.page==RewardsPage){openPage(RewardsPage);{const QSignalBlocker quiet(myMiner_),still(allMiners_);myMiner_->setChecked(p.mine);allMiners_->setChecked(!p.mine);}setQuery(p.label,p.script,p.ticket);}
            else openPage(Page(p.page));}
        back_->setEnabled(!visited_.isEmpty());
    }
    void openPage(Page page){
        if(page!=BlocksPage)noteSeen();
        const QVector<ChartChip*> chips{blocksMode_,rewardsMode_,minersMode_,recordsMode_,chartsMode_};chips[page]->setChecked(true);stack_->setCurrentIndex(page);hideSuggestions();
        if(page==RewardsPage)fillRewards();else if(page!=BlocksPage)fillPage();
        // The line below speaks of this page, not of the one just left.
        static const char* about[]{"Every block of the verified chain, newest first","Every coin the chain paid, newest first","Every miner who received a Gold or a rosette, the most Golds of the last 100 blocks first","The best merits of the chain, beside the best merits of the public list","Move over the chart to read a block, click to open it"};say(QString::fromUtf8(about[page]));
        if(page!=BlocksPage)startRewards();else{noteSeen();presentWork();askWork();}
    }
    // One click on anything named: a block, a miner, a ticket or a transaction.
    void follow(const QString& link){
        const auto id=link.mid(1);if(id.isEmpty())return;
        switch(link[0].toLatin1()){
        case 'b':inspectHash(id);break;case 'x':inspectTransaction(id);break;case 'h':case 'a':inspect(id);break;
        case 'd':goTo(QDateTime::fromSecsSinceEpoch(id.toLongLong(),localZone()));break;
        case 't':if(stack_->currentIndex()!=RewardsPage||id!=queryTicket_){leave();showTicket(id);}break;
        case 'm':if(stack_->currentIndex()!=RewardsPage||id!=queryScript_){leave();showAddress(id,shortMiner(id));}break;default:break;}
    }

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
            if(in.contains("txid")){input->setData(0,Qt::UserRole,in.value("txid"));input->setForeground(1,QColor("#69efc5"));input->setToolTip(1,"Open this input transaction");}
        }
        for(const auto& v:tx.value("vout").toArray()){const auto out=v.toObject(),script=out.value("scriptPubKey").toObject();auto* item=new QTreeWidgetItem(outputs_,{QString("Output %1").arg(out.value("n").toInt()),(wallet::exactAtomicField(out,"value")?explorerAmountUnit(wallet::formatAtomicPgn(*wallet::exactAtomicField(out,"value")),unit_):QString("—"))});
            const auto address=script.value("address").toString();
            // Who the output pays, on its own line: amounts and names come before any script.
            if(address.isEmpty())item->setText(2,outputData(script));
            else{item->setText(2,addressText(address));item->setData(0,Qt::UserRole+2,address);item->setForeground(2,QColor("#69efc5"));item->setToolTip(2,address+"\nOpen what this address received");}
            new QTreeWidgetItem(item,{"Address",address.isEmpty()?QString("Unspendable data output"):address});
            const auto fields=script.value("asm").toString().split(' ');if(fields.size()>1&&fields[0]=="OP_RETURN"){const auto tag=QString::fromLatin1(QByteArray::fromHex(fields[1].toLatin1()));new QTreeWidgetItem(item,{"PGN operation",tag.left(100)});}
            if(script.contains("hex_preview")){new QTreeWidgetItem(item,{QString("Script preview · %1 bytes total").arg(script.value("bytes").toInteger()),script.value("hex_preview").toString()+(script.value("truncated").toBool()?"…":"")});}else new QTreeWidgetItem(item,{"Script",script.value("hex").toString().left(1024)});}
    }
    // What a data output carries: the name its first field writes in clear.
    static QString outputData(const QJsonObject& script){
        const auto raw=QByteArray::fromHex(script.value(script.contains("hex_preview")?"hex_preview":"hex").toString().toLatin1());if(raw.size()<3||quint8(raw[0])!=0x6a)return "Data";
        int at=1,length=quint8(raw[at++]);if(length==0x4c)length=quint8(raw[at++]);const auto tag=raw.mid(at,length);if(length<3||length>75||tag.size()!=length)return "Data";
        for(const char c:tag)if(c<0x20||c>0x7e)return "Data";return "Data · "+QString::fromLatin1(tag);
    }
    QString addressText(const QString& address)const{
        const auto script=pgn::social::segwitV0Script(address);const auto name=nameOf(script);
        return (name.isEmpty()?address:name+" · "+explorerShortHash(address,7))+(mine(script)?QStringLiteral("  · You"):QString{});
    }
    // ---- The selected block ----
    // Everything the store knows of one block, read in one go.
    struct BlockFacts { std::optional<rewards::BlockRewards> rewards;QVector<rewards::Award> inscribed;QVector<rewards::RewardStore::Settled> settled;rewards::RewardStore::Summary line;rewards::RewardStore::Story story; };
    quint64 factsAsked_{};QString factsShown_;
    void markTiles(){for(auto* tile:tiles_)tile->setChecked(tile->page()>=0&&tile->page()==details_->currentIndex());}
    void presentBlockFacts(const QJsonObject& block){
        const auto hash=block.value("hash").toString();const int height=block.value("height").toInt();const auto asked=++factsAsked_;
        if(factsShown_!=hash)showBlockFacts(block,{},false);
        beside<BlockFacts>([height,hash](const rewards::RewardStore& store){BlockFacts f;f.rewards=store.block(height,hash);
                if(f.rewards){f.inscribed=store.inscribed(height);f.settled=store.settled(height);if(const auto line=store.summaries(height,height,true);!line.isEmpty())f.line=line.first();f.story=store.story(height);}return f;},
            [this,asked,block,hash](BlockFacts f){if(asked!=factsAsked_||selected_.value("hash").toString()!=hash)return;factsShown_=hash;
                // The last Gold's rosettes wait in the ledger until the next one pays them.
                if(f.rewards&&f.inscribed.isEmpty()&&rw_.ledger&&rw_.ledger->hash()==hash)f.inscribed=rw_.ledger->inscribed();showBlockFacts(block,f,true);});
    }
    void showBlockFacts(const QJsonObject& block,const BlockFacts& f,bool read){
        using rewards::Kind;using Awards=QVector<rewards::Award>;const int height=block.value("height").toInt();const bool gold=block.value("proof_type")=="prime_gap",known=f.rewards.has_value(),last=known&&rw_.ledger&&rw_.ledger->hash()==block.value("hash").toString();
        const bool waits=!known&&rewardsAvailable()&&rw_.problem.isEmpty()&&(rw_.reading||rw_.restored||!read);const auto later=waits?QString("Reading…"):QString("—");
        goldPanel_->setVisible(gold);if(gold)showGold(block,known&&!f.rewards->awards.isEmpty()&&f.rewards->awards.first().gap?&f.rewards->awards.first():nullptr,f.line,known?QString("—"):later);
        story_=f.story;goldGapLength_=f.line.gap;tellStory(height);
        // The tiles: what the block pays, inscribes, settles and carries.
        qint64 total=0;int rosettes=0,audits=0;QVariantList inscribed{0,0,0};if(known)for(const auto& a:f.rewards->awards){total+=a.coin;audits+=a.kind==Kind::Audit;rosettes+=a.kind==Kind::Silver||a.kind==Kind::Bronze||a.kind==Kind::Rust;}
        for(const auto& a:f.inscribed)for(int c=0;c<3;++c)if(int(a.kind)==int(Kind::Silver)+c)inscribed[c]=inscribed[c].toInt()+1;
        const auto issued=wallet::explorerAtomicString(block.value("coinbase_output_atomic"));QStringList paid;if(gold)paid<<"Gold";if(rosettes)paid<<QString("%1 rosettes").arg(rosettes);if(audits)paid<<"audit pay";
        tiles_[0]->present(Paid,"PAID HERE",known?money(total):issued?money(*issued):later,known?(paid.isEmpty()?QString("nothing"):paid.join(" + ")):QString("Gold, rosettes, audit pay"),(known?exactly(total)+"\n":issued?exactly(*issued)+"\n":QString())+"Coins this block pays: its Gold, the rosettes the Gold before it inscribed, and any audit pay",{},known&&rosettes?QString("%1%2 rosettes").arg(gold?"1 + ":"").arg(rosettes):QString());
        tiles_[1]->present(Inscribed,"INSCRIBED",f.inscribed.isEmpty()?(known?QString("None"):later):QString(),!known?QString("rosettes"):last?QString("wait for the next Gold"):QString("paid by block %1").arg(height+1),"Rosettes this block inscribed: the next Gold block pays them",f.inscribed.isEmpty()?QVariantList{}:inscribed,!known?QString():last?QString("next Gold pays"):QString("paid in %1").arg(height+1));
        tiles_[2]->present(Tickets,"TICKETS",known?QString::number(f.settled.size()):later,known?QString("%1 audits").arg(f.settled.size()*2):QString("reports and audits"),"Tickets whose report and two audits this block carries");
        const auto bytes=block.value("size").toInteger();const auto size=QLocale(QLocale::English).formattedDataSize(bytes,1,QLocale::DataSizeSIFormat);
        tiles_[3]->present(Transactions,"TRANSACTIONS",QString::number(block.value("tx_total").toInt(block.value("nTx").toInt(block.value("tx").toArray().size()))),size,QLocale(QLocale::English).toString(bytes)+" bytes");
        tiles_[4]->present(Details,"DETAILS",explorerShortHash(block.value("hash").toString(),4),explorerConfirmations(block.value("confirmations").toInteger()),block.value("hash").toString(),{},explorerNumber(block.value("confirmations").toInteger())+" conf.");markTiles();
        // Who received what.
        const auto& awards=known?f.rewards->awards:Awards{};fillPayees(awards);showAwards(blockRewards_,awards);everyCoin_->setText(known?QString("Every coin · %1").arg(awards.size()):QString("Every coin"));
        const auto nothing=!gold?QString("This block carries no Gold, so it pays no reward."):!rewardsAvailable()?QString("Rewards need a full node of this chain."):waits?QString("Reading the rewards of the chain…"):known?QString("This block pays no reward."):QString("The rewards of this block have not been read.")+(rw_.problem.isEmpty()?QString():"\n"+rw_.problem);
        for(auto* table:{payees_,blockRewards_})table->setEmptyText(nothing);const bool problem=known&&!f.rewards->explained;
        blockRewardsNote_->setStyleSheet(problem?"font:12px 'Segoe UI';color:#ffad4a;":"font:12px 'Segoe UI';color:#9fc4c4;");
        blockRewardsNote_->setText(!known?nothing:problem?"⚠ "+f.rewards->problem:QString("Every coin of this block is explained.")+(rosettes?" Its rosettes were inscribed in "+blockLink(height-1)+".":QString()));
        if(known){const auto life=sealedLife(*f.rewards,f.inscribed,f.settled);const bool other=lifeShown_!=f.rewards->hash;lifeShown_=f.rewards->hash;life_->mine=ownScripts();const bool changed=!(life==shownLife_);shownLife_=life;if(other){const QSignalBlocker quiet(photo_);photo_->setChecked(false);}life_->tip=tip_;shownAfter_=block.value("previousblockhash").toString();photo_->setVisible(photos_.contains(shownAfter_));if(!photo_->isChecked()&&(other||changed))life_->present(life,false);lifeUnseen_|=other;}
        else if(lifeShown_!=block.value("hash").toString()){lifeShown_.clear();life_->setEmptyText(nothing);life_->present({},false);lifeUnseen_=false;}if(!waits)arrangePaid();playLife();  // while the next block is read, the page keeps its shape
        // What it inscribed, and the tickets it settled.
        inscribed_->setRowCount(int(f.inscribed.size()));
        for(int row=0;row<f.inscribed.size();++row){const auto& a=f.inscribed[row];rewardCell(inscribed_,row,0,a);ticketCell(inscribed_,row,1,a.ticketNumber);minerCell(inscribed_,row,2,a.owner);inscribed_->cell(row,3,QString::number(a.gap),true)->setToolTip("Lower prime "+a.lower);
            inscribed_->cell(row,4,QString::number(a.merit,'f',3),true);if(a.height)coinCell(inscribed_,row,5,a.coin);else inscribed_->cell(row,5,"next Gold",true)->setToolTip({});}
        inscribed_->setEmptyText(known?QString("This block inscribed no rosette."):nothing);inscribed_->fitValues();inscribedNote_->setText(f.inscribed.isEmpty()?QString():last?QString("The next Gold block pays these rosettes."):"These rosettes were paid by "+blockLink(height+1)+".");
        settled_->setRowCount(int(f.settled.size()));
        for(int row=0;row<f.settled.size();++row){const auto& s=f.settled[row];ticketCell(settled_,row,0,s.report.ticketNumber);settled_->cell(row,1,explorerScientific(s.report.start))->setToolTip("Range "+s.report.start+" to "+s.report.end);minerCell(settled_,row,2,s.report.owner);
            for(int slot=0;slot<2;++slot)minerCell(settled_,row,3+slot,slot<s.report.auditors.size()?s.report.auditors[slot]:QString());
            auto* found=settled_->cell(row,5,s.paid[0]?QString::number(s.paid[0]):QString("—"));found->setIcon(s.paid[0]?rewardIcon(Kind::Gold):QIcon{});settled_->cell(row,6,{})->setData(ExplorerRosettesRole,QVariantList{s.paid[1],s.paid[2],s.paid[3]});}
        settled_->setEmptyText(known?QString("This block settled no ticket."):nothing);settled_->fitValues();const bool auditors=std::all_of(f.settled.begin(),f.settled.end(),[](const auto& s){return s.report.auditors.size()==2;});
        settledNote_->setText(f.settled.isEmpty()?QString():auditors?QString("The report and both audits of these tickets are in this block. Later blocks pay their rosettes."):QString("Reading who audited these tickets from your node…"));
    }
    static QString link(const QString& to,const QString& text){return explorerLink(to,text);}
    static QString blockLink(int height){return link(QString("h%1").arg(height),QString("block %1").arg(height));}
    // Its Gold: who found it, from which ticket, and how good it is.
    // A name that changes in the address book is written again here too, as in the lists and in the sentence.
    std::function<void()> goldAgain_;
    void showGold(const QJsonObject& block,const rewards::Award* award,const rewards::RewardStore::Summary& line,const QString& later){
        goldAgain_=[this,block,known=award!=nullptr,kept=award?*award:rewards::Award{},line,later]{showGold(block,known?&kept:nullptr,line,later);};
        goldMerit_->setText(award?QString::number(award->merit,'f',3):later);goldGap_->setText(award?QString("gap of %1").arg(award->gap):QString("gap"));goldPanel_->setToolTip(award?"Lower prime "+award->lower:QString());
        const auto row=[](const QString& name,const QString& value){return QString("<tr><td style='color:#9fc4c4;padding-right:12px'>%1</td><td style='color:#e8fffb'>%2</td></tr>").arg(name,value);};
        const auto cards=line.time>0?cardsPower({line.time}).front():std::nullopt;
        goldFacts_->setText("<table cellspacing='0' cellpadding='1'>"+row("Found by",award?link("m"+award->owner,shortMiner(award->owner))+(mine(award->owner)?" · You":""):later)
            +row("Ticket",!award?later:award->ticketNumber.isEmpty()?QString("Not known yet"):link("t"+award->ticketNumber,award->ticketNumber))+row("Network power",cards?networkPowerText(cards):line.searched>0?networkPowerText(line.power()):later)+"</table>");
        goldFacts_->setToolTip(cards?"Network power: what the graphics cards at work computed at this block.\nThe ranges each miner started in an hour, divided by that time.":"Network power, approximate: the ranges settled in the three hours before this block, divided by those three hours.\nThe tickets of that time were not read by this computer.");if(award)resolveAddress(award->owner);
        // A Gold is judged by the difficulty its range started with. Until the audits tell it, the block's own is shown only where it can be true.
        auto target=line.target>0?double(line.target):block.value("merit_target_q16").toDouble();if(line.target<=0&&award&&award->merit*65536.<target)target=0;scale_->present(target>0?target/65536.:std::nan(""),award?award->merit:std::nan(""),award?recordMerit(award->gap):std::nan(""));
        if(award&&target>0&&goldOpened_.change(block.value("hash").toString()))scale_->climb();
    }
    motion::Watched<QString> goldOpened_;   // the first block of the session is no event, each one opened after it is
    // The block told in one or two sentences. The finder is a link, as everywhere.
    rewards::RewardStore::Story story_;QLabel* detailStory_{};
    QString storyText(int height)const{const bool you=mine(story_.owner);return explorerStory(story_,height,you?QString("You"):shortMiner(story_.owner),you);}
    void tellStory(int height){
        detailStory_->setVisible(goldPanel_->isVisibleTo(this));auto text=storyText(height).toHtmlEscaped();if(!text.isEmpty()){const bool you=mine(story_.owner);const auto who=(you?QString("You"):shortMiner(story_.owner)).toHtmlEscaped();text=link("m"+story_.owner,you?QString("You"):shortMiner(story_.owner))+text.mid(who.size());resolveAddress(story_.owner);}
        detailStory_->setText(text.isEmpty()?QStringLiteral("&nbsp;"):text);
    }
    // ---- The life of a block ----
    // A block of the chain, from what the store read of it: nothing is added.
    static BlockLife sealedLife(const rewards::BlockRewards& block,const QVector<rewards::Award>& inscribed,const QVector<rewards::RewardStore::Settled>& settled){
        BlockLife l;l.height=block.height;l.hash=block.hash;QHash<QString,int> at;
        for(const auto& s:settled)l.tickets.append({s.report.ticketNumber,s.report.owner,"audits_passed",2,s.report.auditors});
        for(const auto& a:block.awards){if(!at.contains(a.owner)){at.insert(a.owner,int(l.payees.size()));BlockLife::Payee p;p.owner=a.owner;l.payees.append(p);}auto& p=l.payees[at[a.owner]];p.coins+=a.coin;
            if(a.kind==rewards::Kind::Audit)p.audit+=a.coin;else if(rewards::RewardStore::groupOf(a.kind)==rewards::RewardStore::Group::Golds){++p.golds;l.finder=a.owner;l.ticket=a.ticketNumber;l.gap=a.gap;l.merit=a.merit;}else ++p.rosettes[int(a.kind)-int(rewards::Kind::Silver)];}
        std::stable_sort(l.payees.begin(),l.payees.end(),[](const auto& a,const auto& b){return a.coins>b.coins;});
        for(const auto& a:inscribed)for(int c=0;c<3;++c)l.inscribed[c]+=int(a.kind)==int(rewards::Kind::Silver)+c;return l;
    }
    // The block being built: the tickets the network has not settled yet, in the status tab 02 gives them, and what the
    // next Gold will pay: its own coins, and the rosettes the last block inscribed.
    BlockLife openLife(const QJsonObject& page)const{
        BlockLife l;l.live=true;l.height=tip_+1;const auto leases=(page.contains("leases")?page:page.value("state").toObject()).value("leases").toArray();QHash<QString,QJsonObject> audits;QSet<QString> seen;
        for(const auto& v:page.value("audits").toArray()){const auto a=v.toObject();for(const auto* key:{"request_id","ticket_request"})if(const auto id=a.value(key).toString();!id.isEmpty()&&!audits.contains(id))audits.insert(id,a);}
        for(const auto& v:leases){const auto lease=v.toObject();if(lease.value("source")!="gateway_pending"&&lease.value("settlement_height").toInteger(-1)>0)continue;const auto number=lease.value("ticket_number").toString(),owner=lease.value("miner_script").toString();if(number.isEmpty()||owner.isEmpty()||seen.contains(number))continue;seen.insert(number);
            const auto audit=audits.value(lease.value("request").toString());BlockLife::Ticket t;t.number=number;t.owner=owner;const bool submitted=lease.contains("report_root");
            t.stage=ticketLegendKey({},audit,lease.value("audited").toBool()||audit.value("audited").toBool(),submitted,submitted&&audit.isEmpty(),rangeBegun(lease));if(t.stage.isEmpty())continue;
            for(const auto& j:audit.value("jobs").toArray()){const auto job=j.toObject();const auto state=job.value("state");const bool held=state=="assigned"&&!job.value("expired").toBool();if(state=="committed"||state=="passed"){++t.passed;t.auditors<<job.value("actor").toString();}else if(held)t.held<<job.value("actor").toString();}
            t.passed=std::min(t.passed,2);l.tickets.append(t);}
        if(rw_.policy&&rw_.ledger&&!rw_.restored&&rw_.ledger->height()==tip_){BlockLife::Payee gold;gold.waiting=true;gold.golds=1;gold.coins=rw_.policy->gold;l.payees.append(gold);QHash<QString,int> at;
            for(const auto& a:rw_.ledger->inscribed()){if(!at.contains(a.owner)){at.insert(a.owner,int(l.payees.size()));BlockLife::Payee p;p.owner=a.owner;p.waiting=true;l.payees.append(p);}if(const int c=int(a.kind)-int(rewards::Kind::Silver);c>=0&&c<3)++l.payees[at[a.owner]].rosettes[c];}}
        return l;
    }
    bool liveOpen()const{return side_&&side_->currentIndex()==1;}
    // The block being built, on the right: what the network is doing now.
    void openLive(){pageOpened_.clear();++detailGeneration_;detailBusy_=false;openPage(BlocksPage);{const QSignalBlocker quiet(blocks_);blocks_->clearSelection();}side_->setCurrentIndex(1);nextBlock_->setChecked(true);presentWork();askWork();say("What your node sees now. Every movement is something it reported.");}
    void openDetail(){if(side_->currentIndex()!=0)side_->setCurrentIndex(0);nextBlock_->setChecked(false);}
    bool blocksOnScreen()const{return isVisible()&&stack_->currentIndex()==BlocksPage;}
    // The node is asked while this page is on screen, less often when it answers slowly, and never twice at once.
    void askWork(){
        if(!blocksOnScreen())return;
        // No answer at all is said like an error, then the question is asked again: the scene never waits for ever in silence.
        // The silence is counted from the last page that came in: a slow node that gives its pages one by one is not silent.
        if(workBusy_){const auto since=ms()-workHeard_;if(since>WorkSilentMs&&workProblem_.isEmpty()){workProblem_=nodeSilent();workSilent_=true;presentWork();}if(since<WorkLostMs)return;}
        workBusy_=true;workSilent_=false;workAsked_=workHeard_=ms();workCalls_=0;workTimer_.setInterval(WorkPollMs);const auto asked=++workToken_;
        if(readWorkList){
            const int tip=tip_;const QPointer<BlockExplorerView> guard(this);
            // Only a list of this reader carries a number: one read elsewhere meanwhile is never taken for it.
            const qint64 held=workWhole_&&!workBehind_?work_.value("list").toInteger():0;
            if(readWorkList(WorkMost,held,[guard,asked]{return guard&&guard->workHears(asked);},[guard,asked,tip,held](QJsonObject page,QString error){
                if(!guard||guard->workToken_!=asked)return;auto& v=*guard;
                if(!v.blocksOnScreen()){v.workBusy_=false;return;}
                if(v.tip_!=tip){v.workBusy_=false;v.askWork();return;}
                v.workCalls_=std::max(1,page.value("requests").toInt());
                // Nothing was ever shown: the Core of this computer knows the tickets of the chain.
                if(!error.isEmpty()&&v.work_.isEmpty()&&v.readWork){v.readWorkPage(v.readWork,asked,tip,{});return;}
                if(held>0&&page.value("same").toBool()){v.workSame();return;}
                v.workNext_={};v.workRead(page,error,page.value("missing").toString());
            }))return;
        }
        const auto read=readWork?readWork:services_.tickets;if(!read){workBusy_=false;workProblem_="The work in progress needs a node of this chain.";presentWork();return;}
        readWorkPage(read,asked,tip_,{});
    }
    // A page came in for this reading. false: nobody waits for it any more, or nobody looks.
    bool workHears(quint64 asked){
        if(workToken_!=asked)return false;workHeard_=ms();if(!blocksOnScreen()){workBusy_=false;return false;}
        if(std::exchange(workSilent_,false)){workProblem_.clear();presentWork();}return true;
    }
    // The pages of the tickets in progress, one after the other until a settled one shows. Pages of two different moments
    // are never put together: the reading starts again once, then what was read of it is shown, and the page says so.
    // The first page, alone, tells whether anything moved: the others are read again only then, and once a minute, because
    // an audit of an older ticket changes neither that page nor the total.
    void readWorkPage(std::function<void(int,BlockExplorerServices::Reply)> read,quint64 asked,int tip,QJsonObject known,bool again=true){
        const int from=int(known.value("leases").toArray().size());const QPointer<BlockExplorerView> guard(this);++workCalls_;
        read(from,[guard,read,asked,tip,known,again,from](QJsonObject page,QString error)mutable{
            if(!guard||guard->workToken_!=asked)return;auto& v=*guard;
            if(!v.workHears(asked))return;   // nobody looks: the node is left alone
            // Asked before a Gold and answered after it: these are the tickets of the block before.
            if(v.tip_!=tip){v.workBusy_=false;v.askWork();return;}
            if(!page.contains("leases")){auto state=page.value("state").toObject();state.insert("audits",page.value("audits"));page=state;}
            const auto rows=page.value("leases").toArray();
            if(!known.isEmpty()){bool same=error.isEmpty()&&!rows.isEmpty();for(const auto* key:{"genesis","bestblockhash","active_lease_count","ticket_page_revision"})same&=page.value(key)==known.value(key);
                if(!same){if(again)v.readWorkPage(read,asked,tip,{},false);else v.workRead(known,{},error.isEmpty()?QString("the others changed meanwhile"):QString("your node did not give the others"));return;}
                auto leases=known.value("leases").toArray(),audits=known.value("audits").toArray();for(const auto& one:rows)leases.append(one);for(const auto& one:page.value("audits").toArray())audits.append(one);known.insert("leases",leases);known.insert("audits",audits);
            }else{
                const auto first=error.isEmpty()?wallet::publicWorkFace(page,page.value("audits").toArray()):QJsonObject{};
                if(error.isEmpty()&&v.workWhole_&&!v.workBehind_&&first==v.workFirst_&&v.ms()-v.workWholeAt_<WorkWholeMs){v.workSame();return;}v.workNext_=first;known=page;
            }
            const auto settled=[](const QJsonValue& one){const auto lease=one.toObject();return lease.value("source")!="gateway_pending"&&lease.value("settlement_height").toInteger(-1)>0;};
            const bool more=error.isEmpty()&&rows.size()>=WorkPageRows&&std::none_of(rows.begin(),rows.end(),settled)&&known.value("active_lease_count").toInteger()>from+rows.size();
            if(more&&from+rows.size()<WorkMost)v.readWorkPage(read,asked,tip,known,again);else v.workRead(known,error,more?QString("Horizon stops there, to spare your node"):QString());
        });
    }
    // Twelve questions a minute at most, whatever the number of tickets: the time to the next reading follows the pages of this one.
    // workLate_: that time, and the reading itself when it is long. It is what the page says.
    qint64 workLate_{};
    void workPause(bool many){const auto reading=ms()-workAsked_;const auto next=std::max({std::min<qint64>(reading*10,30000),qint64(workCalls_)*WorkPollMs,qint64(many?WorkManyMs:WorkPollMs)});workTimer_.setInterval(int(next));workLate_=next+(reading>WorkPollMs?reading:0);}
    void workSame(){workBusy_=false;workPause(work_.value("leases").toArray().size()>WorkPageRows);workAt_=QDateTime::currentSecsSinceEpoch();workPartials_=0;if(std::exchange(workKept_,false)||!workProblem_.isEmpty()){workProblem_.clear();presentWork();}}
    // missing: why the tickets are not all there; empty when they are.
    void workRead(const QJsonObject& page,const QString& error,const QString& missing){
        workBusy_=false;const bool whole=missing.isEmpty();workPause(page.value("leases").toArray().size()>WorkPageRows);
        workProblem_=error.isEmpty()?QString():work_.isEmpty()?"The work in progress cannot be read: "+NodePresence::plain(error):page.value("slow").toBool()?nodeSlow():page.value("answered").toBool()?nodeRefuses():nodeSilent();
        if(error.isEmpty()){
            // Another source, or one node more or less: tickets come and go, and nothing happened to them.
            if(const auto nodes=page.value("nodes").toString();nodes!=workNodes_){workNodes_=nodes;live_->forget();}
            // A source one block behind this node speaks of tickets already settled: they are not shown as the new block's.
            if(const auto at=page.value("height").toInteger(-1);at>=0&&at<tip_){if(tipMs_>=0&&ms()-tipMs_>WorkSilentMs)workProblem_=QString("The tickets of this block are not known yet: their source still answers for block %1.").arg(at);workBehind_=true;}
            // What was read whole stays for one reading cut short, with its hour: the other tickets would come and go. Not longer:
            // on a busy network every reading is cut short, and an old state would pass for live.
            else if(whole||work_.isEmpty()||workBehind_||!workWhole_||++workPartials_>=2||ms()-workWholeAt_>=WorkKeptMs){if(!whole||!workWhole_)live_->forget();work_=page;workWhole_=whole;workMissing_=missing;workBehind_=false;workKept_=false;workAt_=QDateTime::currentSecsSinceEpoch();workFresh_=true;if(whole){workPartials_=0;workWholeAt_=ms();workFirst_=workNext_;}}
            else workKept_=true;
        }
        presentWork();
    }
    QString workHour()const{return hourText(workAt_);}
    QString hourText(qint64 at)const{const auto when=QDateTime::fromSecsSinceEpoch(at).toLocalTime();return when.toString(when.date()==QDateTime::fromSecsSinceEpoch(today()).toLocalTime().date()?"HH:mm:ss":"d MMM, HH:mm:ss");}
    // With many tickets the node is asked less often: how late a change may show.
    QString workPace()const{
        if(work_.value("leases").toArray().size()<=WorkPageRows)return {};const auto rows=work_.value("leases").toArray().size();
        const auto late=(std::max({qint64(WorkWholeMs),qint64(rows/WorkPageRows+1)*WorkPollMs,workLate_})+59999)/60000;   // never less than the wait itself
        return QString(" With this many tickets, a change can take about %1 to show.").arg(late<=1?QString("a minute"):QString("%1 minutes").arg(late));
    }
    QString nodeSilent()const{
        if(nodeQuiet_&&nodeStarting_)return workAt_>0?"Your node is starting. What is shown is from "+workHour()+".":QString("Your node is starting. The scene starts with its first answer.");
        return workAt_>0?"The node has not answered since "+workHour()+(workBehind_?". A Gold came since: the tickets of this block appear with its next answer.":". What is shown is its last answer."):QString("The node has not answered yet. The scene starts with its first answer.");
    }
    QString nodeSlow()const{return "Your node answers too slowly: its tickets did not come in within a minute. What is shown is from "+workHour()+".";}
    QString nodeRefuses()const{return "Your node answers, but it cannot give the tickets of this block now. What is shown is from "+workHour()+".";}
    // Some of the known nodes gave no list: their tickets are not here, and the page does not say that nobody works.
    QString workAbsent()const{const int absent=work_.value("absent").toInt(),asked=work_.value("asked").toInt();return absent>0?QString("%1 of %2 nodes gave no list").arg(absent).arg(asked):QString();}
    void presentWork(){
        if(tip_<0||!live_||!blocksOnScreen())return;nextBlock_->show();
        // A new Gold settled part of what was known: nothing is said of the next block before the node is asked again.
        if(workBehind_&&workProblem_.isEmpty()){nextBlock_->present(QString("Block %1").arg(tip_+1),"reading the work in progress…");return;}
        const bool read=!work_.isEmpty()&&!workBehind_;const auto now=read?openLife(work_):BlockLife{};const auto part=read&&!workWhole_?QString("first %1 tickets only · ").arg(now.tickets.size()):QString();if(read&&workWhole_)keepPhoto(now);int searching=0,audit=0,ready=0,failed=0,rosettes=0;QSet<QString> miners;for(const auto& t:now.tickets){const int r=BlockLifeView::rank(t.stage);if(r==0||r==1){++searching;miners.insert(t.owner);}else if(r==5)++ready;else if(r>=2)++audit;else if(t.stage=="audit_failed")++failed;}
        for(const auto& p:now.payees)rosettes+=p.rosettes[0]+p.rosettes[1]+p.rosettes[2];const auto many=[](int n,const QString& one,const QString& more){return explorerNumber(n)+" "+(n==1?one:more);};
        const bool counted=!now.payees.isEmpty();   // the waiting rosettes are known once every block is read: before, nothing is said of them
        QStringList parts;for(const auto& [n,what]:{std::pair{searching,"searching"},std::pair{audit,"in audit"},std::pair{ready,"ready"},std::pair{failed,"failed an audit"}})if(n)parts<<explorerNumber(n)+" "+what;
        nextBlock_->present(QString("Block %1").arg(tip_+1),!read?(workProblem_.isEmpty()?QString("reading the work in progress…"):QString("work in progress not available")):now.tickets.isEmpty()?QString(workAbsent().isEmpty()?"no ticket in progress":"no ticket seen")+(counted?" · "+many(rosettes,"rosette","rosettes")+" waiting":QString()):part+parts.join(" · "));
        // The Gold first: the scene goes on with the next block once it has shown the one that just arrived.
        if(awaited_&&liveOpen()&&blocksOnScreen())return;if(liveHold_.isValid()&&liveHold_.elapsed()<LiveHoldMs)return;liveHold_.invalidate();
        liveTitle_->setText(QString("Block %1").arg(tip_+1));refreshAges();
        liveStory_->setText(!workProblem_.isEmpty()?workProblem_:!read?QString("Reading what the network is working on…"):now.tickets.isEmpty()?(workAbsent().isEmpty()?QString("Nobody has a ticket in progress. As soon as a miner reserves one, it appears here."):"No ticket in progress on the nodes that answered, but "+workAbsent()+".")+(counted?QString(" The next Gold also pays %1.").arg(many(rosettes,"rosette","rosettes")):QString())
            :(!part.isEmpty()?QString("Only the first %1 tickets are shown, read at %2: %3. ").arg(explorerNumber(now.tickets.size()),workHour(),workMissing_):workKept_?QString("As read at %1: the tickets change faster than they can be read. ").arg(workHour()):QString())+(workAbsent().isEmpty()?QString():workAbsent()+": some tickets may be missing. ")+QString("%1%2The next Gold pays %3 to its finder%4.%5").arg(searching?QString("%1 %2 %3. ").arg(many(int(miners.size()),"miner","miners"),miners.size()==1?"is computing":"are computing",many(searching,"range","ranges")):QString(),
                ((audit&&ready?QString("%1 in audit, %2 ready to be settled. ").arg(many(audit,"ticket is","tickets are"),explorerNumber(ready)):audit?many(audit,"ticket is","tickets are")+" in audit. ":ready?many(ready,"ticket is","tickets are")+" ready to be settled. ":QString())+(failed?many(failed,"ticket has","tickets have")+" an audit that does not match. ":QString())),rw_.policy?money(rw_.policy->gold):QString("its coins"),counted?", and "+many(rosettes,"waiting rosette","waiting rosettes"):QString(),workPace()));
        liveStory_->setStyleSheet(workProblem_.isEmpty()?"font:14px 'Segoe UI';color:#e8fffb;":"font:14px 'Segoe UI';color:#ffad4a;");
        if(!liveOpen()||!blocksOnScreen()){live_->forget();return;}
        live_->mine=ownScripts();for(const auto& t:now.tickets){resolveAddress(t.owner);for(const auto& a:t.auditors+t.held)resolveAddress(a);}
        if(!read){live_->setEmptyText(work_.isEmpty()?"The scene starts with the first answer of your node.":"The scene goes on with the next answer of your node.");live_->present({},false);live_->forget();return;}
        {const auto facts=live_->observe(now);if(!facts.isEmpty())heard_->beforeArrival();heard_->setUpdatesEnabled(false);for(qsizetype i=std::max<qsizetype>(0,facts.size()-HeardRows);i<facts.size();++i)tell(facts[i]);heard_->setUpdatesEnabled(true);heard_->arrive(int(facts.size()),false);}if(std::exchange(workFresh_,false))setProperty("pgn_explorer_live_tickets",now.tickets.size());
    }
    // What the node reported, newest first, at the time this Horizon saw it.
    void tell(const LifeFact& fact){
        heard_->insertRow(0);heard_->cell(0,0,QDateTime::currentDateTime().toString("HH:mm:ss"))->setToolTip("When this Horizon saw it, local time");auto* what=heard_->cell(0,1,fact.text);explorerLink(what,fact.link);what->setForeground(fact.color);minerCell(heard_,0,2,fact.owner);heard_->fitValues(2);
        if(heard_->rowCount()>HeardRows)heard_->setRowCount(HeardRows);
    }
    // A new Gold: the live view plays the block that just arrived from its own data, then goes on with the next one.
    void arrived(int height){
        if(!liveOpen()||!blocksOnScreen()){awaited_=0;return;}
        beside<BlockFacts>([height](const rewards::RewardStore& store){BlockFacts f;if(const auto line=store.summaries(height,height);!line.isEmpty()){f.line=line.first();f.rewards=store.block(height,f.line.hash);f.settled=store.settled(height);}return f;},
            [this,height](BlockFacts f){if(awaited_<=height)awaited_=0;if(!f.rewards||!liveOpen())return presentWork();const auto life=sealedLife(*f.rewards,rw_.ledger&&rw_.ledger->height()==height?rw_.ledger->inscribed():QVector<rewards::Award>{},f.settled);resolveAddress(life.finder);
                tell({QString("Gold! Block %1 found, gap %2, merit %3").arg(height).arg(life.gap).arg(life.merit,0,'f',3),QString("h%1").arg(height),life.finder,QColor("#ffd700")});if(BlockLifeView::calm())return presentWork();
                liveTitle_->setText(QString("Block %1").arg(height));{const auto age=today()-tipTime_;liveAge_->setText(age>=60&&age<=600?"found "+explorerAge(tipTime_):QString("just arrived"));}
                liveStory_->setText(QString("%1 found the Gold. The block settles %2 and pays %3.").arg(shortMiner(life.finder),QString(life.tickets.size()==1?"%1 ticket":"%1 tickets").arg(life.tickets.size()),QString(life.payees.size()==1?"%1 miner":"%1 miners").arg(life.payees.size())));live_->arrive(life);liveHold_.start();QTimer::singleShot(LiveHoldMs+50,this,[this]{presentWork();});});
    }
    // How far the reader has seen: the newest block in the list under their eyes.
    void noteSeen(){if(tip_>=0&&blocksOnScreen()&&followLatest_&&blocks_->verticalScrollBar()->value()==0)seenTip_=tip_;presentNews();}
    void presentNews(){const int more=seenTip_<0?0:std::max(0,tip_-seenTip_);tipCaption_->setText(more?QString("LATEST BLOCK · %1 NEW").arg(more):QString("LATEST BLOCK"));tipCaption_->setStyleSheet(more?WalletCaptionStyle()+"color:#ffd700;":WalletCaptionStyle());setProperty("pgn_explorer_new_blocks",more);}
    // Six times the usual wait without a block has two readings, and this page cannot tell them apart: it says both.
    // The silence is counted from the moment the block came in, on a clock that never goes back: the hour of the computer may be wrong.
    static constexpr int UsualPace=600;
    double longWait()const{return 6*std::max(60.,pace_>0?pace_:double(UsualPace));}
    // That clock stops while a Linux computer sleeps, the hour of the computer does not: the longer of the two is the true one.
    qint64 waited()const{return tipMs_<0?0:std::max((ms()-tipMs_)/1000,today()-tipSeenAt_);}
    bool quiet()const{return double(waited())>longWait();}
    // The page has just opened on a block with an old date: that date is all there is to say, with what it can mean.
    bool dated()const{return !quiet()&&!tipNews_&&tipTime_>0&&double(today()-tipTime_)>longWait();}
    // The date the ages are counted from: that of the block, or of its arrival when the hour of the computer contradicts it.
    qint64 tipFrom(qint64 now)const{const auto age=now-tipTime_;return tipNews_&&(age<waited()-120||age>waited()+600)?now-waited():tipTime_;}
    QElapsedTimer steady_;qint64 ms()const{return clock?clock():steady_.elapsed();}qint64 today()const{return wall?wall():QDateTime::currentSecsSinceEpoch();}
    bool nodeQuiet_{},nodeStarting_{};qint64 nodeSeenAt_{},nodeSeenMs_{};static constexpr int NodeSilentMs=10000;
    bool nodeLost()const{return nodeQuiet_&&nodeSeenAt_>0&&ms()-nodeSeenMs_>=NodeSilentMs;}
    // Every age on the page follows the clock, not only the next block.
    void refreshAges(){
        const auto now=today();const bool off=nodeLost(),still=!off&&quiet(),old=!off&&dated(),said=off||still||old;const auto since=off?hourText(nodeSeenAt_):QString();
        if(const QVariant was=property("pgn_explorer_quiet");!was.isValid()||was.toBool()!=said){setProperty("pgn_explorer_quiet",said);tipAge_->setStyleSheet(QString("font:12px 'Segoe UI';color:%1;").arg(said?"#ffad4a":"#9fc4c4"));liveAge_->setStyleSheet(QString("font:13px 'Segoe UI';color:%1;").arg(said?"#ffad4a":"#69efc5"));}
        if(tipTime_>0){const auto age=explorerAge(tipFrom(now),now);const auto none=still?explorerDuration(waited()):explorerShortAge(tipFrom(now),now);explorerLine(tipAge_,off?(nodeStarting_?"your node is starting · shown as of ":"your node has not answered since ")+since:still?"no new block for "+none+" · node late, or nobody mines":old?"dated "+age+" · node late, or nobody mines":age+(tipLine_.isEmpty()?QString():" · "+tipLine_+" · "+shortMiner(tipOwner_)),off?(nodeStarting_?"starting · as of ":"no answer since ")+since:still?"none for "+none:old?"dated "+age:age);
            tipAge_->setToolTip(off?QString(nodeStarting_?"Your node is starting. What this page shows is from %1, and it goes on by itself once the node is ready.":"Your node has not answered since %1. What this page shows is from then, and it goes on by itself as soon as the node answers.\nConsole, beside this tab, asks the node directly.").arg(since):said?(QString(still?"No new block for %1, when one usually comes every %2 min.\nYour node may be late, or nobody mines: this page cannot tell which.":"The newest block is dated %1 ago, when one usually comes every %2 min.\nYour node may be late, nobody mines, or the clock of this computer is wrong.")+"\nPeers, beside this tab, shows the nodes yours is connected to.").arg(none).arg((pace_>0?pace_:double(UsualPace))/60.,0,'f',1):QString());}
        for(int row=0;row<blocks_->rowCount();++row)if(auto* item=blocks_->item(row,0))if(const auto time=item->data(ExplorerTimeRole).toLongLong();time>0)blocks_->cell(row,1,explorerShortAge(time,now));
        blocks_->fitValues();
        if(selectedTransaction_.isEmpty()&&!selected_.isEmpty()){const auto time=selected_.value("time").toInteger();detailSubtitle_->setText(QString("%1%2 · %3").arg(selected_.value("proof_type")=="prime_gap"?QString():QString("Coordination block · "),explorerAge(time,now),localDateText(time,true)));}
        if(!liveHold_.isValid()&&tipTime_>0){auto since=explorerShortAge(tipFrom(now),now);liveAge_->setText(off?QString(nodeStarting_?"your node is starting · what is shown is from %1":"your node has not answered since %1 · what is shown is from then").arg(hourText(nodeSeenAt_)):still?QString("no new block for %1 · your node may be late, or nobody mines").arg(explorerDuration(waited())):old?QString("newest block dated %1 ago · your node may be late, nobody mines, or this computer's clock is wrong").arg(since):QString("being built · %1 since block %2%3").arg(since=="just now"?QString("under a minute"):since).arg(tip_).arg(pace_>0?QString(" · usually one every %1 min").arg(pace_/60.,0,'f',1):QString()));}
    }
    void openInscribed(){openPage(BlocksPage);leave();wantedPart_=Inscribed;const auto hash=snapshot_.value("bestblockhash").toString();if(!hash.isEmpty())openHash(hash);}
    void openLatest(){leave();pageTop_=-1;openPage(BlocksPage);openNewest_=true;page(-1);}
    void openChart(int metric){openMode(ChartsPage);if(auto* chip=metricChips_.value(metric))chip->click();}
    // Paid here: the miners take the height they need, the life of the block takes the rest. No room, or every coin asked: the table alone.
    void arrangePaid(){if(!life_)return;
        if(!paidPage_||!life_)return;
        // The names keep the room: the audit pay has a column only in the blocks that pay some.
        {bool audits=false;for(int row=0;row<payees_->rowCount();++row)if(auto* cell=payees_->item(row,3))audits|=!cell->text().isEmpty()&&cell->text()!=QStringLiteral("—");payees_->setColumnHidden(3,!audits);const bool tight=details_->width()<640;payees_->setColumnWidth(2,tight?138:170);payees_->setColumnWidth(4,tight?140:170);}
        // The animation keeps its room and the table gives way first: down to its richest miner and the edge of the next one, the
        // others by scrolling (Alex, 24 Dec 2026: in his window it had vanished without a word, whatever the number of miners paid).
        const int head=payees_->horizontalHeader()->sizeHint().height()+2*payees_->frameWidth(),line=payees_->verticalHeader()->defaultSectionSize(),chips=byMiner_->sizeHint().height()+6,room=details_->height()-chips,scene=BlockLifeView::LeastHeight+chips+8;
        const int need=head+std::max(line,payees_->verticalHeader()->length()),least=std::min(need,head+line+line/3);int table=std::clamp(room*2/5,least,std::max(least,std::min(need,room-scene)));
        // A few pixels short is no reason to scroll: the table is whole, or it hides at least most of a row (Alex, 26 Dec 2026).
        if(need-table<line*2/3)table=room-need>=scene?need:std::max(least,std::min(table,need-line*2/3));
        const bool lives=life_->life().height>0,alone=lives&&blockLife_->isChecked(),below=lives&&byMiner_->isChecked()&&room-table>=scene;
        blockLife_->setVisible(lives);paidStack_->setVisible(!alone);paidStack_->setMinimumHeight(below?table:0);paidStack_->setMaximumHeight(below?table:QWIDGETSIZE_MAX);lifeBox_->setVisible(alone||below);
        foldAbove(alone&&details_->currentIndex()==2,scene+chips+8);
    }
    // In a window too low for it, the animation opened by its own chip takes the place of the sentence, then of the Gold, then
    // of the tiles. Any other chip or part gives them back. Counted from the whole page: folding never changes the answer.
    void foldAbove(bool on,int wanted){
        const auto high=[this](const QWidget* w){return w->isHidden()?0:w->hasHeightForWidth()?w->heightForWidth(details_->width()):w->sizeHint().height();};
        QWidget* const rows[]={detailStory_,goldPanel_,tilesRow_};
        int room=details_->parentWidget()->height()-copy_->sizeHint().height()-4*8;for(const auto* row:rows)room-=high(row);
        for(auto* row:rows){const bool fold=on&&room<wanted;if(fold)room+=high(row);if(const int most=fold?0:QWIDGETSIZE_MAX;row->maximumHeight()!=most)row->setMaximumHeight(most);}
    }
    // Every other block plays its life once, when it is on the screen: at the click, or when the reader comes to it.
    bool lifeUnseen_{};ChartChip* blockLife_{};QWidget* tilesRow_{};
    void playLife(){if(!lifeUnseen_||!life_->isVisible())return;lifeUnseen_=false;if(!photo_->isChecked())life_->replay();}
    // The work in progress, last seen on top of one block. That block is known by its hash: at one height, two branches of
    // the chain each have their own.
    QHash<QString,BlockLife> photos_;QString shownAfter_;BlockLife shownLife_;ChartChip* photo_{};
    void keepPhoto(const BlockLife& now){
        const auto newest=snapshot_.value("blocks").toArray().first().toObject();const auto after=newest.value("hash").toString();if(after.isEmpty()||newest.value("height").toInt(-1)!=now.height-1)return;
        photos_.insert(after,now);while(photos_.size()>PhotosKept)photos_.erase(std::min_element(photos_.begin(),photos_.end(),[](const auto& a,const auto& b){return a.height<b.height;}));
    }
    static constexpr int PhotosKept=200,WorkPageRows=100,WorkMost=5000,WorkManyMs=15000,WorkKeptMs=30000,WorkWholeMs=60000,WorkPollMs=5000,WorkSilentMs=12000,WorkLostMs=60000,LiveHoldMs=6500,HeardRows=200,ExplorerTimeRole=Qt::UserRole+43;
    QStackedWidget* side_{};BlockLifeView *life_{},*live_{};ExplorerNextBlock* nextBlock_{};ExplorerTable* heard_{};QLabel *liveTitle_{},*liveAge_{},*liveStory_{},*tipCaption_{};QWidget *paidPage_{},*lifeBox_{};ExplorerFact *tipCard_{};
    QJsonObject work_;QString workProblem_,lifeShown_,tipLine_;QTimer workTimer_,ageTimer_;QElapsedTimer liveHold_;QJsonObject workFirst_,workNext_;QString workMissing_;qint64 workAsked_{},workHeard_{},workWholeAt_{},tipMs_{-1},tipSeenAt_{};QString workNodes_;bool workSilent_{};int workCalls_{},workPartials_{};quint64 workToken_{};bool workBusy_{},workFresh_{},workWhole_{},workKept_{},tipNews_{};int tip_{-1},seenTip_{-1},toldTip_{-1};qint64 workAt_{},tipTime_{};double pace_{};QHash<int,ChartChip*> metricChips_;
    // One line per miner: everything this block paid to it.
    void fillPayees(const QVector<rewards::Award>& awards){
        struct Sum{QString owner;int golds{},rosettes[3]{};qint64 audit{},coins{};};QVector<Sum> sums;QHash<QString,int> at;
        for(const auto& a:awards){if(!at.contains(a.owner)){at.insert(a.owner,int(sums.size()));Sum s;s.owner=a.owner;sums.append(s);}auto& s=sums[at[a.owner]];s.coins+=a.coin;
            if(a.kind==rewards::Kind::Audit)s.audit+=a.coin;else if(rewards::RewardStore::groupOf(a.kind)==rewards::RewardStore::Group::Golds)++s.golds;else ++s.rosettes[int(a.kind)-int(rewards::Kind::Silver)];}
        std::stable_sort(sums.begin(),sums.end(),[](const Sum& a,const Sum& b){return a.coins>b.coins;});payees_->setRowCount(int(sums.size()));
        for(int row=0;row<sums.size();++row){const auto& s=sums[row];minerCell(payees_,row,0,s.owner);auto* gold=payees_->cell(row,1,s.golds?QString("Gold"):QString("—"));gold->setIcon(s.golds?rewardIcon(rewards::Kind::Gold):QIcon{});gold->setForeground(QColor(s.golds?"#ffd700":"#6f9296"));
            payees_->cell(row,2,{})->setData(ExplorerRosettesRole,QVariantList{s.rosettes[0],s.rosettes[1],s.rosettes[2]});if(s.audit)coinCell(payees_,row,3,s.audit);else payees_->cell(row,3,"—",true)->setToolTip({});coinCell(payees_,row,4,s.coins);}
        payees_->fitValues();
    }
    void presentBlock(QJsonObject block,QString error){
        if(!error.isEmpty()){notOpened(error);return;}notOpened_.clear();const bool wasTransaction=!selectedTransaction_.isEmpty();selectedTransaction_={};setProperty("pgn_explorer_selected_transaction",QJsonObject{});selected_=block;
        if(block.value("hash")==snapshot_.value("blocks").toArray().first().toObject().value("hash")){newestBlock_=block;keepSoon();}
        openDetail();const bool gold=block.value("proof_type")=="prime_gap";const auto height=block.value("height").toInteger();
        detailTitle_->setText(QString("Block %1").arg(height));detailIcon_->setPixmap(gold?gapRosetteIcon(MeritTier::Gold,false).pixmap(24,28):QPixmap());detailIcon_->setVisible(gold);
        const auto time=block.value("time").toInteger();
        detailSubtitle_->setText(QString("%1%2 · %3").arg(gold?QString():QString("Coordination block · "),explorerAge(time),localDateText(time,true)));
        previous_->show();next_->show();openBlock_->hide();previous_->setEnabled(!block.value("previousblockhash").toString().isEmpty());next_->setEnabled(!block.value("nextblockhash").toString().isEmpty());setProperty("pgn_explorer_selected_block",block);copy_->setEnabled(true);
        overview_->clear();overview_->setHeaderLabels({"Block field","Value"});const auto field=[this](const QString& name,const QString& value){return new QTreeWidgetItem(overview_,{name,value});};
        field("Block hash",block.value("hash").toString());field("Ledger height",QString::number(height));field("Status",block.value("confirmations").toInteger(-1)>=0?"In the current chain":"Outside the current chain");field("Confirmations",QString::number(block.value("confirmations").toInteger()));field("Local time",localDateText(time,true));field("Proof",gold?"Gold / prime-gap proof":"Ticket and audit coordination");
        if(auto* prev=field("Previous block",block.value("previousblockhash").toString());!block.value("previousblockhash").toString().isEmpty()){prev->setData(0,Qt::UserRole,block.value("previousblockhash"));prev->setForeground(1,QColor("#69efc5"));prev->setToolTip(1,"Open this block");}
        field("Merkle root",block.value("merkleroot").toString());field("Serialized size",QString::number(block.value("size").toInteger())+" bytes");field("Weight",QString::number(block.value("weight").toInteger()));
        const auto txs=block.value("tx").toArray();transactions_->setRowCount(std::min(4096,int(txs.size())));std::optional<qint64> issued;
        for(int i=0;i<transactions_->rowCount();++i){const auto tx=txs[i].toObject();const auto output=wallet::explorerOutputTotal(tx);if(i==0)issued=output;const QStringList cells{QString::number(i+block.value("tx_offset").toInt()),tx.value("txid").toString(),QString::number(tx.value("size").toInteger()),output?wallet::formatAtomicPgn(*output):QString("—")};transactionCells(i,cells);}
        if(block.contains("coinbase_output_atomic"))issued=wallet::explorerAtomicString(block.value("coinbase_output_atomic"));field("Coinbase outputs",issued?explorerAmountUnit(wallet::formatAtomicPgn(*issued),unit_):QString("—"));
        {const QSignalBlocker selection(blocks_);bool shown=false;for(int row=0;row<blocks_->rowCount();++row)if(blocks_->item(row,5)&&blocks_->item(row,5)->text()==block.value("hash").toString()){blocks_->selectRow(row);shown=true;break;}if(!shown)blocks_->clearSelection();}
        updateDetailPager();if(!txs.isEmpty()&&txs.first().toObject().contains("vout"))transaction(0);else outputs_->clear();
        absent_->hide();details_->show();
        // A block opens on who was paid, then keeps the part the reader chose; Back returns to the part that was open.
        if(wantedPart_>=0)details_->setCurrentIndex(std::exchange(wantedPart_,-1));else if(wasTransaction||!blockOpened_)details_->setCurrentIndex(gold?Paid:Transactions);blockOpened_=true;
        presentBlockFacts(block);const auto about=arrivedAt_.isEmpty()?"Verified native block · "+block.value("hash").toString():std::exchange(arrivedAt_,{});say(about);
        // The list goes where the reader goes: to the row looked for, or to the page of a block that is not on this one.
        const bool wanted=std::exchange(toFirstRow_,false),away=blocks_->selectionModel()->selectedRows().isEmpty()&&scope_==Scope::Everyone&&!pageBusy_&&pageOpened_!=block.value("hash").toString();
        if((wanted||away)&&block.value("confirmations").toInteger(-1)>=0){if(scope_!=Scope::Everyone){everyone_->setChecked(true);scope_=Scope::Everyone;}page(height>=tip_?-1:int(height),about);}
    }
    bool blockOpened_{};
    // Core's own words, without the code the reader has no use for.
    static QString readable(const QString& error){
        if(error.startsWith("Core RPC error (-5)"))return "No block or transaction of this chain has this identifier";
        if(error.startsWith("Core RPC error (-8)"))return "This chain has no block at this height yet";
        return NodePresence::plain(error);
    }
    // What was asked and did not open: one sentence says why, under the row that was clicked and at the foot of the page. It stays
    // until the node answers, and the list goes back to the block that is really open.
    QString wanted_,notOpened_;
    void notOpened(const QString& error){
        // Only what is said when no node answers. Any other reason, a missing index or an unknown height, keeps its own words.
        static const QRegularExpression silent("^(Verified Core |Core is unavailable|Core RPC (unavailable|read failed|cookie|audit read timed out|inspection exceeded))");const bool starts=error.startsWith("Core RPC error (-28)");
        if(!starts&&!silent.match(error).hasMatch()){say(readable(error),!NodePresence::expected(error));return;}
        notOpened_=wanted_+(starts||nodeStarting_?" cannot open now: your node is starting. Try again once it is ready.":" cannot open now: your node does not answer. Try again once it is back.");say(notOpened_,true);
        const QSignalBlocker selection(blocks_);const int row=blocks_->currentRow();const auto open=liveOpen()?QString():selected_.value("hash").toString();blocks_->clearSelection();
        for(int i=0;i<blocks_->rowCount();++i)if(const auto* item=blocks_->item(i,5);item&&!open.isEmpty()&&item->text()==open)blocks_->selectRow(i);
        if(row>=0&&blocks_->isVisible()&&blocks_->item(row,0)&&wanted_=="Block "+blocks_->item(row,0)->text())QToolTip::showText(blocks_->viewport()->mapToGlobal(blocks_->visualItemRect(blocks_->item(row,0)).bottomLeft()),notOpened_,blocks_);
    }
    void presentTransaction(QJsonObject tx,QString error){
        if(!error.isEmpty()){wanted_="This transaction";notOpened(error);return;}notOpened_.clear();
        openDetail();const bool same=selectedTransaction_.value("txid")==tx.value("txid");selected_={};selectedTransaction_=tx;setProperty("pgn_explorer_selected_block",QJsonObject{});setProperty("pgn_explorer_selected_transaction",tx);
        {const QSignalBlocker selection(blocks_);blocks_->clearSelection();}
        absent_->hide();details_->show();detailTitle_->setText("Transaction");detailIcon_->hide();const auto hash=tx.value("blockhash").toString();const auto confirmations=tx.value("confirmations").toInteger();
        detailSubtitle_->setText(explorerShortHash(tx.value("txid").toString(),12)+(hash.isEmpty()?QString(" · unconfirmed"):" · "+explorerConfirmations(confirmations)));
        goldPanel_->hide();detailStory_->hide();previous_->hide();next_->hide();openBlock_->setVisible(!hash.isEmpty());openBlock_->setProperty("hash",hash);copy_->setEnabled(true);overview_->clear();overview_->setHeaderLabels({"Transaction field","Value"});
        const auto field=[this](const QString& name,const QString& value){return new QTreeWidgetItem(overview_,{name,value});};
        field("Transaction ID",tx.value("txid").toString());
        field("Status",hash.isEmpty()?"Unconfirmed / in mempool":tx.value("in_active_chain")==false||confirmations<0?"Outside the current chain":"Confirmed in a block");
        field("Confirmations",QString::number(confirmations));
        if(!hash.isEmpty()){auto* item=field("Block hash",hash);item->setData(0,Qt::UserRole,hash);item->setForeground(1,QColor("#69efc5"));item->setToolTip(1,"Open this block");}
        field("Serialized size",QString::number(tx.value("size").toInteger())+" bytes");
        field("Virtual size",QString::number(tx.value("vsize").toInteger())+" vbytes");field("Weight",QString::number(tx.value("weight").toInteger()));
        field("Version",QString::number(tx.value("version").toInteger()));field("Lock time",QString::number(tx.value("locktime").toInteger()));
        const auto amount=wallet::explorerOutputTotal(tx);field("Total outputs",amount?explorerAmountUnit(wallet::formatAtomicPgn(*amount),unit_):QString("—"));
        transactions_->setRowCount(1);const QStringList cells{"0",tx.value("txid").toString(),QString::number(tx.value("size").toInteger()),amount?wallet::formatAtomicPgn(*amount):QString("—")};
        transactionCells(0,cells);transactionDetails(tx);updateDetailPager();const bool row=std::exchange(rowOpened_,false);if(!same&&!row)details_->setCurrentIndex(wantedPart_==Details?Details:Transactions);wantedPart_=-1;++factsAsked_;factsShown_.clear();
        const int inputs=tx.value("vin_total").toInt(tx.value("vin").toArray().size()),outputs=tx.value("vout_total").toInt(tx.value("vout").toArray().size());const auto bytes=tx.value("size").toInteger();
        tiles_[0]->present(Transactions,"INPUTS → OUTPUTS",QString("%1 → %2").arg(inputs).arg(outputs),"who pays, who receives");tiles_[1]->present(-1,"TOTAL OUTPUTS",amount?explorerAmountUnit(wallet::formatAtomicPgn(*amount,true),unit_):QString("—"),"sum of every output");
        tiles_[2]->present(-1,"SIZE",QLocale(QLocale::English).formattedDataSize(bytes,1,QLocale::DataSizeSIFormat),explorerNumber(tx.value("vsize").toInteger())+" vbytes",QLocale(QLocale::English).toString(bytes)+" bytes");
        tiles_[3]->present(Details,"DETAILS",explorerShortHash(tx.value("txid").toString(),4),hash.isEmpty()?QString("unconfirmed"):explorerConfirmations(confirmations),tx.value("txid").toString());tiles_[4]->hide();markTiles();
        for(auto* table:{payees_,blockRewards_,inscribed_,settled_})table->setRowCount(0);
        say("Native transaction · "+tx.value("txid").toString());
    }
    void updateDetailPager(){
        const bool isTx=!selectedTransaction_.isEmpty();const auto value=isTx?selectedTransaction_:selected_;
        const int offset=value.value(isTx?"io_offset":"tx_offset").toInt();const int total=isTx?std::max(value.value("vin_total").toInt(value.value("vin").toArray().size()),value.value("vout_total").toInt(value.value("vout").toArray().size())):value.value("tx_total").toInt(value.value("tx").toArray().size());
        detailPageLabel_->setText(isTx?QString("Inputs %1 · outputs %2 · rows %3–%4").arg(value.value("vin_total").toInt(value.value("vin").toArray().size())).arg(value.value("vout_total").toInt(value.value("vout").toArray().size())).arg(total?offset+1:0).arg(std::min(total,offset+25)):QString("Transactions %1–%2 of %3").arg(total?offset+1:0).arg(std::min(total,offset+25)).arg(total));
        const bool paged=value.contains(isTx?"io_offset":"tx_offset");detailPrevious_->setEnabled(paged&&offset>0);detailNext_->setEnabled(paged&&offset+25<total);
    }
    void turnDetailPage(int direction){
        if(!selectedTransaction_.isEmpty()){const auto tx=selectedTransaction_;openTransaction(tx.value("txid").toString(),tx.value("blockhash").toString(),std::max(0,tx.value("io_offset").toInt()+direction*25));return;}
        if(!services_.blockTransactions||selected_.isEmpty())return;const auto hash=selected_.value("hash").toString();const int offset=std::max(0,selected_.value("tx_offset").toInt()+direction*25);const auto token=++detailGeneration_;detailBusy_=true;const QPointer<BlockExplorerView> guard(this);
        services_.blockTransactions(hash,offset,[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});
    }
    void transactionRequest(const QString& txid,const QString& blockHash,quint64 token,int offset=0){
        if(!services_.transaction&&!services_.transactionPage){detailBusy_=false;say("Transaction lookup is unavailable",true);return;}
        say("Loading transaction…");const QPointer<BlockExplorerView> guard(this);
        auto consume=[guard,token](QJsonObject tx,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentTransaction(tx,error);}};
        if(services_.transactionPage)services_.transactionPage(txid,blockHash,offset,std::move(consume));else if(offset==0)services_.transaction(txid,blockHash,std::move(consume));else{detailBusy_=false;say("This Core cannot page transaction details",true);}
    }
    // about: what the line below keeps saying once the page is there, when the page only accompanies something else.
    void page(int height,const QString& about={}){
        followLatest_=height<0;const auto token=++pageGeneration_;const QPointer<BlockExplorerView> guard(this);if(about.isEmpty())say("Loading block page…");pageBusy_=true;
        services_.page(height,[guard,token,about](QJsonObject value,QString error){if(!guard||guard->pageGeneration_!=token)return;guard->pageBusy_=false;
            if(error.isEmpty())guard->blocks_->verticalScrollBar()->setValue(0);guard->presentSnapshot(value,error);if(error.isEmpty()&&!about.isEmpty()&&!guard->detailBusy_)guard->say(about);});
    }
    // The page of the list a block stands on. The first one always starts with the newest block.
    int pageOf(int height,int tip)const{return height>=tip?0:std::max(1,(tip-height)/BlockPageRows);}
    // Alex 26 Dec 2026: a block that is looked for opens the list on its own row, the first one, highlighted.
    bool toFirstRow_{};

    // ---- Rewards ----
    bool rewardsAvailable()const{return services_.coinbase&&services_.tickets&&services_.call;}
    // The public name this miner signs its messages with, if it has one.
    // The name the user gave in the address book comes first: it is their own word for this miner.
    QString nameOf(const QString& script)const{if(script.isEmpty())return {};const auto mine=contactName?contactName(script):QString();return !mine.isEmpty()?mine:publicName(script);}
    // Cleaned once per miner and name: the scene asks at every image.
    mutable QHash<QString,QPair<QString,QString>> cleanNames_;
    QString publicName(const QString& script)const{
        if(!minerName||script.isEmpty())return {};const auto typed=minerName(script);if(typed.isEmpty())return {};
        auto& kept=cleanNames_[script];if(kept.first!=typed)kept={typed,explorerName(typed)};return kept.second;
    }
    static QString onButton(QString text){return text.replace(QLatin1Char('&'),QStringLiteral("&&"));}   // a button and a menu read "&" as a shortcut
    // ---- My miner and the miners followed ----
    // Kept on this computer only. Following a miner tells nobody.
    enum class Scope{Everyone,Mine,Followed};Scope scope_{Scope::Everyone};QStringList followed_;int ownedPage_{},ownedTotal_{},followedSeen_{-1},followedNew_{};ChartChip *everyone_{},*mineOnly_{},*followedOnly_{};QPushButton *follow_{},*contact_{};quint64 ownedAsked_{};
    static QString followedKey(){return "explorer/followed";}QString seenKey()const{return "explorer/followedSeen/"+rw_.genesis.left(16);}   // each chain counts its own blocks
    bool isFollowed(const QString& script)const{return followed_.contains(script);}
    void setFollowed(const QString& script,bool on){
        if(script.isEmpty()||on==isFollowed(script))return;if(on)followed_<<script;else followed_.removeAll(script);QSettings().setValue(followedKey(),followed_);
        if(followedSeen_<0)seenFollowed();const auto who=shortMiner(script);say(on?QString("Following %1. Their Golds are marked ★ and counted on the Followed button.").arg(who):QString("No longer following %1.").arg(who));
        refreshMinerCells();presentFollowed();if(scope_==Scope::Followed)listOwned();
    }
    void seenFollowed(){followedSeen_=rw_.ledger?rw_.ledger->height():-1;if(followedSeen_>0&&!rw_.genesis.isEmpty())QSettings().setValue(seenKey(),followedSeen_);followedNew_=0;presentFollowed();}
    void presentFollowed(){
        if(followedOnly_)followedOnly_->setText(followedNew_?QString("★ Followed · %1 new").arg(followedNew_):QString("★ Followed"));setProperty("pgn_explorer_followed_new",followedNew_);
        const auto script=subjectScript();if(follow_){follow_->setVisible(!script.isEmpty());follow_->setText(isFollowed(script)?"★ Following":"☆ Follow");follow_->setToolTip(isFollowed(script)?"Stop following this miner":"Mark this miner with a star everywhere, list its blocks, and be told when it finds a Gold");}
        if(contact_)contact_->setVisible(onContact&&!script.isEmpty());if(contact_)contact_->setText(contactName&&!contactName(script).isEmpty()?"Edit contact":"Add to contacts");
    }
    QString subjectScript()const{return queryTicket_.isEmpty()?(myMiner_&&myMiner_->isChecked()?myMainScript():queryScript_):QString();}
    // Everything this person mines with, whichever computer does: this one first, then those of the wallet and of the linked computers.
    QStringList ownScripts()const{auto all=linkedScripts_;if(!mineScript_.isEmpty()){all.removeOne(mineScript_);all.prepend(mineScript_);}return all;}
    bool mine(const QString& script)const{return !script.isEmpty()&&(script==mineScript_||linkedScripts_.contains(script));}
    // The best placed of them, once the page is read.
    QString myMainScript()const{return rewardFacts_.miner?rewardFacts_.miner->owner:ownScripts().value(0);}
    // How many Golds the followed miners found since the reader last looked at them.
    void countFollowed(){
        if(followed_.isEmpty()||!rw_.ledger)return;if(followedSeen_<0){seenFollowed();return;}const int since=followedSeen_;
        beside<int>([who=followed_,since](const auto& store){int n=0;for(const auto& b:store.foundBy(who,0,100).blocks)n+=b.height>since;return n;},[this](int n){if(scope_==Scope::Followed&&blocksOnScreen()){seenFollowed();return;}followedNew_=n;presentFollowed();});
    }
    QStringList scopeOwners()const{return scope_==Scope::Mine?ownScripts():followed_;}
    void setScope(Scope scope){scope_=scope;ownedPage_=0;if(scope==Scope::Everyone){listedTop_=-1;page(-1);}else listOwned();if(scope==Scope::Followed)seenFollowed();}
    // The blocks of my miner, or of the miners followed, in the same list as every block.
    // Every block up to the newest one is read: only then does an empty list mean that there is nothing.
    bool chainRead()const{return rw_.ledger&&!rw_.restored&&rw_.ledger->height()>=rw_.tip;}
    // Why the blocks are not all here, for a list that would otherwise say that there is nothing; empty once they are.
    QString unread()const{return chainRead()?QString():!rewardsAvailable()?QString("This needs a full node of this chain."):!rw_.problem.isEmpty()?rw_.problem:rw_.genesis.isEmpty()?QString("Your node has not answered yet."):QString("Reading the blocks of the chain…");}
    void listOwned(){
        const auto owners=scopeOwners();const auto asked=++ownedAsked_;const auto missing=owners.isEmpty()?QString():unread();const bool whole=missing.isEmpty();if(!whole&&!rw_.problem.isEmpty())say("The blocks of the chain are not all read: "+rw_.problem,true);const auto empty=!whole?missing:scope_==Scope::Mine?(ownScripts().isEmpty()?QString("Your mining address is not known yet.\nStart mining once: your Golds then appear here."):QString("Your miner has not found a Gold on this chain yet.\nIts rosettes are in Rewards, under My miner."))
            :followed_.isEmpty()?QString("You follow no miner yet.\nRight-click a miner anywhere and choose Follow, or open its page and press ☆ Follow."):QString("The miners you follow have not found a Gold yet.");
        const auto show=[this,asked,empty,whole](const rewards::RewardStore::Found& f){if(asked!=ownedAsked_||scope_==Scope::Everyone)return;ownedTotal_=f.total;const auto now=QDateTime::currentSecsSinceEpoch();const auto chosen=selected_.value("hash").toString();int row=0,at=-1;
            {const QSignalBlocker quiet(blocks_);blocks_->setRowCount(int(f.blocks.size()));for(const auto& s:f.blocks){auto* h=blocks_->cell(row,0,QString::number(s.height));h->setToolTip(s.hash);h->setData(ExplorerTimeRole,s.time);blocks_->cell(row,1,explorerShortAge(s.time,now))->setToolTip(dateText(s.time,localZone()));blocks_->cell(row,4,"—",true);blocks_->cell(row,5,s.hash);lineCells(row,s);if(s.hash==chosen)at=row;++row;}blocks_->fitValues();
                if(at>=0&&!liveOpen())blocks_->selectRow(at);else blocks_->clearSelection();}
            blocks_->setEmptyText(empty);const int pages=std::max(1,(f.total+BlockPageRows-1)/BlockPageRows);blockPager_->setPages(ownedPage_,pages,f.total>0);blockPageTotal_->setText(!whole&&!f.total?QString():!whole?explorerNumber(f.total)+" so far":f.total==1?QString("1 block"):explorerNumber(f.total)+" blocks");};
        if(owners.isEmpty()||!rewardStore_||rw_.astray){show({});return;}
        beside<rewards::RewardStore::Found>([owners,from=ownedPage_*BlockPageRows](const auto& store){return store.foundBy(owners,from,BlockPageRows);},show);
    }
    // What a miner's cell offers besides its page.
    void minerMenu(QMenu& menu,QTableWidgetItem* item){
        const auto script=item->data(ExplorerMinerRole).toString();if(script.isEmpty())return;const auto address=addresses_.value(script);menu.addSeparator();
        if(!address.isEmpty())connect(menu.addAction("Copy the whole address"),&QAction::triggered,this,[this,address]{QApplication::clipboard()->setText(address);say("Address copied: "+address);});
        connect(menu.addAction(isFollowed(script)?"Stop following":"☆ Follow this miner"),&QAction::triggered,this,[this,script]{setFollowed(script,!isFollowed(script));});
        connect(menu.addAction("Compare with another miner"),&QAction::triggered,this,[this,script]{compare(script);});
        if(onContact&&!address.isEmpty())connect(menu.addAction(contactName&&!contactName(script).isEmpty()?"Edit contact…":"Add to contacts…"),&QAction::triggered,this,[this,address,script]{onContact(address,publicName(script));});
    }
    QString shortMiner(const QString& script)const{const auto name=nameOf(script);if(!name.isEmpty())return name;const auto address=addresses_.value(script);return explorerShortHash(address.isEmpty()?script:address,7);}
    // Alex 20 Dec 2026: the whole address where there is room for it; a narrow column cuts it in the middle.
    QString ownName(const QString& script)const{const auto name=nameOf(script);return contactName&&!contactName(script).isEmpty()?name:explorerOwnName(name);}
    QString minerText(const QString& script,bool whole=false)const{
        if(script.isEmpty())return QStringLiteral("—");
        const auto address=addresses_.value(script),name=whole?ownName(script):nameOf(script);auto shown=address.isEmpty()?explorerShortHash(script,6):address;
        if(!name.isEmpty())shown=whole?name+" · "+shown:name;if(isFollowed(script))shown.prepend(QStringLiteral("★ "));
        return mine(script)?shown+QStringLiteral("  · You"):shown;
    }
    void minerCell(ExplorerTable* table,int row,int column,const QString& script){
        auto* item=table->cell(row,column,{});if(!table->itemDelegateForColumn(column))table->setItemDelegateForColumn(column,new ExplorerMinerDelegate(table));item->setData(ExplorerMinerRole,script);explorerLink(item,script.isEmpty()?QString():"m"+script);dressMiner(table,item);resolveAddress(script);
    }
    void dressMiner(ExplorerTable* table,QTableWidgetItem* item){
        const bool whole=table==rewards_||table==miners_||table==records_;const auto script=item->data(ExplorerMinerRole).toString(),text=minerText(script,whole),address=addresses_.value(script),name=nameOf(script),shown=whole?ownName(script):name;
        if(item->text()!=text)item->setText(text);if(item->data(ExplorerNameRole).toString()!=shown)item->setData(ExplorerNameRole,shown);const auto tip=script.isEmpty()?QString():(name.isEmpty()?QString():name+"\n")+(address.isEmpty()?QString():address+"\n")+"Script "+script;if(item->toolTip()!=tip)item->setToolTip(tip);
    }
    static void ticketCell(ExplorerTable* table,int row,int column,const QString& number){explorerLink(table->cell(row,column,number.isEmpty()?QString("—"):"Ticket "+number),number.isEmpty()?QString():"t"+number);}
    static void rewardCell(ExplorerTable* table,int row,int column,const rewards::Award& a){
        auto* item=table->cell(row,column,rewards::kindName(a.kind)+(a.shares>1?QString(" · 1/%1 of the %2 pot").arg(a.shares).arg(rewards::kindName(a.kind).section(QLatin1Char(' '),0,0)):QString()));item->setIcon(rewardIcon(a.kind));item->setForeground(a.kind==rewards::Kind::Audit?QColor("#9fc4c4"):meritColor(rewards::kindTier(a.kind)));
        item->setToolTip(a.kind==rewards::Kind::Gold||a.kind==rewards::Kind::Quadrigantium?QString("Won block %1").arg(a.height):a.kind==rewards::Kind::Audit?QString("A payment of this block that is neither its Gold nor a rosette: audit pay")
            :a.height?QString("Inscribed by block %1, paid by block %2").arg(a.claimedAt).arg(a.height):QString("Inscribed by block %1, paid by the next Gold block").arg(a.claimedAt));
    }
    double recordMerit(quint64 gap)const{return worldMerits_.value(gap,std::nan(""));}
    QHash<quint64,double> worldMerits_;QHash<quint64,QString> worldStarts_;QDateTime worldReadAt_;QString worldSource_;QElapsedTimer recordsRead_;bool recordsReading_{};
    // The best merit known in the world for each gap length, from the public list the app already keeps.
    void readWorldRecords(){
        if(!worldRecords||recordsReading_||(recordsRead_.isValid()&&recordsRead_.elapsed()<3600000&&!worldMerits_.isEmpty()))return;recordsReading_=true;
        QThreadPool::globalInstance()->start([read=worldRecords,guard=QPointer<BlockExplorerView>(this)]{auto found=read();auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,found=std::move(found)]{if(!guard)return;guard->recordsReading_=false;guard->recordsRead_.start();if(found.merits.isEmpty())return;guard->worldMerits_=found.merits;guard->worldStarts_=found.starts;guard->worldReadAt_=found.readAt;guard->worldSource_=found.source;if(!guard->selected_.isEmpty())guard->presentBlockFacts(guard->selected_);if(guard->stack_->currentIndex()==RecordsPage)guard->fillPage();},Qt::QueuedConnection);});
    }
    void resolveAddress(const QString& script){
        if(script.isEmpty()||addresses_.contains(script)||addressPending_.contains(script)||!services_.call)return;
        addressPending_.insert(script);const QPointer<BlockExplorerView> guard(this);
        services_.call("decodescript",{script},[guard,script](QJsonValue value,QString error){if(!guard)return;guard->addressPending_.remove(script);
            const auto address=value.toObject().value("address").toString();if(!error.isEmpty()||address.isEmpty())return;guard->addresses_.insert(script,address);guard->refreshNames();});
    }
    // A hundred addresses answer one after the other: the page writes them together, ten times a second at most.
    QTimer namesTimer_;void refreshNames(){if(!namesTimer_.isActive())namesTimer_.start();}
    void refreshMinerCells(){
        for(auto* table:{blocks_,payees_,blockRewards_,inscribed_,settled_,rewards_,miners_,records_,heard_})for(int row=0;row<table->rowCount();++row)for(int column=0;column<table->columnCount();++column)
            if(auto* item=table->item(row,column);item&&item->data(ExplorerMinerRole).isValid())dressMiner(table,item);
        if(!selected_.isEmpty()&&story_.read)tellStory(selected_.value("height").toInt());if(const auto again=goldAgain_;again&&goldPanel_->isVisibleTo(this))again();if(!queryScript_.isEmpty())presentSubject();else presentFollowed();life_->update();live_->update();
    }
    rewards::RewardStore::Filter rewardFilter()const{
        rewards::RewardStore::Filter f;if(myMiner_->isChecked())f.owners=ownScripts();else if(!queryScript_.isEmpty())f.owners=QStringList{queryScript_};f.ticket=queryTicket_;
        if(kindFiltered_)f.group=rewards::RewardStore::groupOf(kindFilter_);return f;
    }
    void setRewardRow(ExplorerTable* table,int row,const rewards::Award& a){
        const auto when=dateText(a.time,rewardZone_);explorerLink(table->cell(row,0,QString::number(a.height),true),"b"+a.block);table->cell(row,1,when.mid(5))->setToolTip(when);rewardCell(table,row,2,a);
        ticketCell(table,row,3,a.ticketNumber);minerCell(table,row,4,a.owner);
        table->cell(row,5,a.gap?QString::number(a.gap):QString("—"),true)->setToolTip(a.lower.isEmpty()?QString():"Lower prime "+a.lower);table->cell(row,6,std::isfinite(a.merit)?QString::number(a.merit,'f',3):QString("—"),true);
        auto* amount=table->cell(row,7,explorerCoins(a.coin,true),true);static const QFont mono("Consolas");amount->setFont(mono);
        // Robert, 7 Dec 2026: an amount such as 85.33 or 256 must say where it comes from.
        amount->setToolTip(exactly(a.coin)+"\n"+(!a.shares?QString():a.shares==1?QString("The whole %1 pot of block %2").arg(rewards::kindName(a.kind)).arg(a.height)
            :QString("The %1 pot of block %2, %3, shared equally by %4 rosettes").arg(rewards::kindName(a.kind)).arg(a.height).arg(exactly(a.pot)).arg(a.shares)));
        const bool unsettled=a.ticketNumber.isEmpty()&&rewards::RewardStore::groupOf(a.kind)==rewards::RewardStore::Group::Golds;if(unsettled)table->item(row,3)->setText("Not known yet");
        table->item(row,3)->setToolTip(unsettled?"The ticket number of this Gold was not read yet":"");
    }
    void showAwards(ExplorerTable* table,const QVector<rewards::Award>& awards){
        rewardZone_=localZone();table->setUpdatesEnabled(false);table->setRowCount(int(awards.size()));for(int row=0;row<awards.size();++row)setRewardRow(table,row,awards[row]);
        // Alex 20 Dec 2026: the Reward text in full, never cut (« Rust rosette · 1/8 of the pot »).
        table->resizeColumnToContents(2);table->setColumnWidth(2,std::max(table->columnWidth(2)+12,160));table->fitValues();table->setUpdatesEnabled(true);
    }
    // The Rewards list: one page of rows, and what its miner or its ticket received, read together beside the interface.
    // A list that is not on screen is neither read nor drawn: it is filled when it is shown (Alex, 22 Dec 2026).
    static constexpr int RewardRows=100;
    struct ChainPace { QVector<rewards::RewardStore::Summary> last;qint64 began{}; };
    struct RewardFacts { rewards::RewardStore::Totals totals;QVector<rewards::Award> rows;QVector<rewards::RewardStore::Settled> ticket;std::optional<rewards::RewardStore::Miner> miner;int addresses{}; }; // of one person: the sum of its addresses, under the best placed
    RewardFacts rewardFacts_;int rewardPage_{};quint64 rewardFill_{};bool rewardsStale_{},rewardsFilling_{},rewardsAsked_{},rewardNews_{},pageNews_{};screens::RowMoves *minerMoves_{},*recordMoves_{};QVector<rewards::RewardStore::Best> bestShown_;QTimeZone rewardZone_;
    bool rewardsOnScreen()const{return stack_&&stack_->currentIndex()==RewardsPage&&isVisible();}
    void fillRewards(bool asked=true){
        const auto fill=++rewardFill_;rewardsFilling_=false;if(!rewardsOnScreen()){rewardsStale_=true;return;}
        rewardsStale_=false;rewardsAsked_=asked;const bool unknownMiner=myMiner_->isChecked()&&ownScripts().isEmpty();
        if(!rewardStore_||rw_.astray||unknownMiner){rewardFacts_={};presentRewards();return;}
        rewardsFilling_=true;const auto filter=rewardFilter();const int from=rewardPage_*RewardRows,tip=rw_.ledger?rw_.ledger->height():0;
        beside<RewardFacts>([filter,from,tip](const rewards::RewardStore& store){RewardFacts f;f.totals=store.totals(filter);f.rows=store.page(filter,from,RewardRows);if(!filter.ticket.isEmpty())f.ticket=store.ticketSettled(filter.ticket);
                if(!filter.owners.isEmpty())for(const auto& m:store.miners(tip,filter.owners))if(filter.owners.contains(m.owner)){f.miner=m;f.addresses=m.addresses;}return f;},
            [this,fill,asked](RewardFacts f){if(fill!=rewardFill_)return;rewardsFilling_=rewardsAsked_=false;
                // A new block paid rows of this same list: they come in at the top.
                const auto key=[](const rewards::Award& a){return QString("%1|%2|%3|%4|%5").arg(a.height).arg(int(a.kind)).arg(a.ticketNumber,a.owner).arg(a.gap);};const auto& had=rewardFacts_.rows;qsizetype more=0;
                if(!asked&&!rewardPage_&&!had.isEmpty()){const auto first=key(had.first());while(more<f.rows.size()&&key(f.rows[more])!=first)++more;if(more==f.rows.size())more=0;}
                rewardNews_=!asked;if(more)rewards_->beforeArrival();rewardFacts_=std::move(f);presentRewards();if(more)rewards_->arrive(int(more));rewardNews_=false;});
    }
    void presentRewards(){
        const auto rows=rewardFacts_.totals.rows();const int pages=int(std::max<qint64>(1,(rows+RewardRows-1)/RewardRows));showAwards(rewards_,rewardFacts_.rows);rewards_->scrollToTop();
        rewardsPager_->setPages(rewardPage_,pages,rows>0);rewardsPager_->setVisible(pages>1);presentRewardsSummary(rewardFacts_.totals);presentSubject();
        rewards_->setEmptyText(!rewardsAvailable()?QString("Rewards need a full node of this chain."):myMiner_->isChecked()&&ownScripts().isEmpty()?QString("Your mining address is not known yet.\nStart mining once, or search an address above.")
            :!rw_.problem.isEmpty()?rw_.problem:!rewardStore_||rw_.restored||(rw_.ledger&&rw_.ledger->height()<rw_.tip&&rw_.reading)?QString("Reading the rewards of the chain…")
            :!queryTicket_.isEmpty()?QString("Nothing was paid to ticket %1 yet.\nIts Gold is paid at once, its rosettes by later blocks.").arg(queryTicket_):QString("No reward of this kind yet."));
    }
    // The page of one miner or of one ticket: what it is, above everything it received.
    void presentSubject(){
        presentFollowed();const bool one=!queryScript_.isEmpty()||!queryTicket_.isEmpty()||myMiner_->isChecked();subject_->setVisible(one);rewardsSummary_->setVisible(!one);if(!one)return;
        const auto& f=rewardFacts_;const auto& sum=f.totals;const auto script=myMiner_->isChecked()?myMainScript():queryScript_;int n=0;
        const auto tile=[&](const QString& caption,const QString& value,const QString& sub,const QString& tip={}){auto* one=subjectTiles_[n++];const auto before=one->value();const bool same=rewardNews_&&one->caption()==caption;one->present(-1,caption,value,sub,tip);if(same)one->changed(before);};
        if(!queryTicket_.isEmpty()){const auto* s=f.ticket.isEmpty()?nullptr:&f.ticket.first();const auto owner=s?s->report.owner:f.rows.isEmpty()?QString():f.rows.first().owner;subjectAddress_.clear();
            subjectTitle_->setText(QString("<span style='font:600 20px \"Segoe UI\";color:#e8fffb'>Ticket %1</span>").arg(queryTicket_)+(owner.isEmpty()?QString():"&nbsp;&nbsp;"+link("m"+owner,minerText(owner,true))));
            tile("RANGE",s?explorerScientific(s->report.start):QString("—"),s?"starts at "+s->report.start:QString("known once settled"),s?s->report.start+" to "+s->report.end:QString());
            tile("SETTLED",s?QString("Block %1").arg(s->report.height):QString("not yet"),s?QString("report and audits passed"):QString("two audits must pass"));
            tile("AUDITED BY",s&&!s->report.auditors.isEmpty()?shortMiner(s->report.auditors.first()):QString("—"),s&&s->report.auditors.size()>1?"and "+shortMiner(s->report.auditors[1]):QString());
            if(s)for(const auto& a:s->report.auditors)resolveAddress(a);
        }else{const auto address=addresses_.value(script,script==mineScript_?mineAddress_:QString());subjectAddress_=address;const auto name=nameOf(script);
            subjectTitle_->setText(QString("<span style='font:600 20px \"Segoe UI\";color:#e8fffb'>%1</span>%2&nbsp;&nbsp;<span style='color:#9fc4c4'>%3</span>").arg((name.isEmpty()?QString("Miner"):name).toHtmlEscaped(),mine(script)?QString(" · You"):QString(),address.toHtmlEscaped()+(f.addresses>1?QString(" and %1 more of your addresses").arg(f.addresses-1):QString())));
            const auto& m=f.miner;tile("SHARE OF THE GOLDS",m?QString("%1 %").arg(double(m->last100)*100./std::clamp(rw_.ledger?rw_.ledger->height():100,1,100),0,'f',1):QString("—"),"of the last 100 blocks");
            tile("LAST GOLD",m&&m->last?QString("Block %1").arg(m->last):QString("none yet"),m&&m->first?QString("the first was block %1").arg(m->first):QString());}
        subjectCopy_->setVisible(!subjectAddress_.isEmpty());
        tile("GOLDS",explorerNumber(sum.golds),money(sum.gold),exactly(sum.gold));tile("ROSETTES PAID",explorerNumber(sum.rosettes),money(sum.rosette),exactly(sum.rosette));
        // Those the last Gold block has just written, or nothing certain while that block is being read.
        if((!script.isEmpty()||!queryTicket_.isEmpty())&&rw_.ledger&&rw_.tip>0&&!rw_.restored&&!rw_.astray&&rw_.problem.isEmpty()&&rw_.ledger->height()==rw_.tip){const auto w=rw_.ledger->waiting(rewardFilter().owners,queryTicket_);const int all=w[0]+w[1]+w[2]+w[3];
            tile("ROSETTES WAITING",explorerNumber(all),all?QString("paid with the next Gold"):QString("every one is paid"),QString("%1 Silver \u00b7 %2 Bronze \u00b7 %3 Rust").arg(w[0]).arg(w[1]).arg(w[2]));}
        else tile("ROSETTES WAITING",QString("\u2014"),script.isEmpty()&&queryTicket_.isEmpty()?"your address is not known yet":"reading the last block");
        tile("RECEIVED",money(sum.gold+sum.rosette+sum.audit),QString("audit pay %1").arg(money(sum.audit)),QString("%1\naudit pay %2").arg(exactly(sum.gold+sum.rosette+sum.audit),exactly(sum.audit)));
        while(n<subjectTiles_.size())subjectTiles_[n++]->hide();
    }
    // ---- Miners, Records and Charts ----
    quint64 pageFill_{};bool pageStale_{},pageFilling_{};int recordPage_{};
    enum class Metric{Merit,Pace,Power,Rosettes,Coins};Metric metric_{Metric::Merit};qint64 span_{};QVector<rewards::RewardStore::Summary> history_;
    // news: a block just arrived, nobody asked for another page.
    void fillPage(bool news=false){
        const auto fill=++pageFill_;pageFilling_=false;pageNews_=news;const int page=stack_->currentIndex();if(page<=RewardsPage)return;if(!isVisible()){pageStale_=true;return;}pageStale_=false;
        const auto nothing=!rewardsAvailable()?QString("This needs a full node of this chain."):!rw_.problem.isEmpty()?rw_.problem:rw_.reading||rw_.restored||!rewardStore_||rw_.tip>0?QString("Reading the blocks of the chain…"):QString("No Gold block yet.");
        miners_->setEmptyText(nothing);records_->setEmptyText(nothing);chart_->setEmptyText(nothing);if(!rewardStore_||rw_.astray){miners_->setRowCount(0);records_->setRowCount(0);history_.clear();showChart();return;}
        const int tip=rw_.ledger?rw_.ledger->height():0;pageFilling_=true;
        if(page==MinersPage)beside<QVector<rewards::RewardStore::Miner>>([tip,me=ownScripts()](const auto& store){return store.miners(tip,me);},[this,fill,tip](const auto& found){if(fill==pageFill_){pageFilling_=false;showMiners(found,tip);}});
        else if(page==RecordsPage)beside<RecordsFound>([merits=worldMerits_,starts=worldStarts_,from=recordPage_*RewardRows,since=recordSpan_?QDateTime::currentSecsSinceEpoch()-recordSpan_:0,zone=localZone()](const auto& store){return RecordsFound{store.bestGolds(from,RewardRows,since),store.feats(since,zone),merits.isEmpty()?0:store.goldsThat([&](quint64 gap,const QString& lower,double merit){return explorerPublicPlace(lower,merit,starts.value(gap),merits.value(gap,std::nan("")))==PublicPlace::Above;},since)};},[this,fill](const auto& found){if(fill==pageFill_){pageFilling_=false;showFeats(found.feats);showRecords(found.best,found.feats.golds,found.above);if(!found.feats.golds&&recordSpan_)records_->setEmptyText("No Gold in this period.\nChoose a longer one above.");}});
        else beside<QVector<rewards::RewardStore::Summary>>([tip,since=span_?QDateTime::currentSecsSinceEpoch()-span_:0,power=metric_==Metric::Power](const auto& store){const int from=since?store.heightAt(since):1;return from<1?QVector<rewards::RewardStore::Summary>{}:store.summaries(std::max(1,from-1),tip,power);},
            [this,fill](const auto& found){if(fill==pageFill_){pageFilling_=false;history_=found;showChart();}});
    }
    void showMiners(const QVector<rewards::RewardStore::Miner>& found,int tip){
        QSet<QString> earned;if(pageNews_){minerMoves_->before();for(const auto& m:found)for(const auto& was:ranked_)if(m.owner==was.owner&&m.golds>was.golds)earned.insert(m.owner);}
        ranked_=found;fillDuel();
        const auto share=[this](int row,int column,qint64 golds,int of){auto* item=miners_->cell(row,column,QString("%1 %").arg(double(golds)*100./std::max(1,of),0,'f',1));item->setData(ExplorerShareRole,double(golds)/std::max(1,of));item->setToolTip(QString("%1 of the last %2 Golds").arg(golds).arg(of));};
        miners_->setRowCount(int(found.size()));for(int row=0;row<found.size();++row){const auto& m=found[row];miners_->cell(row,0,QString::number(row+1),true);minerCell(miners_,row,1,m.owner);share(row,2,m.last100,std::min(100,tip));share(row,3,m.last1000,std::min(1000,tip));
            miners_->cell(row,4,explorerNumber(m.golds),true);miners_->cell(row,5,explorerNumber(m.rosettes),true);coinCell(miners_,row,6,m.coins);explorerLink(miners_->cell(row,7,m.last?QString("Block %1").arg(m.last):QString("—"),true),m.last?QString("h%1").arg(m.last):QString());}
        miners_->fitValues();if(pageNews_)minerMoves_->after(earned,QColor("#ffd700"));
    }
    QString publicListRead()const{return worldReadAt_.isValid()?"as Horizon read it on "+QLocale(QLocale::English).toString(worldReadAt_.toLocalTime(),"d MMMM yyyy 'at' HH:mm"):QString("as Horizon keeps it");}
    // above: the Golds of the whole period that beat the public list, not only those of the page shown.
    struct RecordsFound{QVector<rewards::RewardStore::Best> best;rewards::RewardStore::Feats feats;qint64 above{};};
    void showRecords(const QVector<rewards::RewardStore::Best>& best,qint64 golds,qint64 above){
        recordsSource_->setText(worldMerits_.isEmpty()?QString("The public Prime Gap List is not on this computer yet."):QString("Best for this length: the highest merit the public Prime Gap List gives for a gap of the same length, %1.%2").arg(publicListRead(),above?QString(" <b style='color:#ffd700'>%1 of this %2 %3 it.</b>").arg(above==1?QStringLiteral("1 Gold"):explorerNumber(above)+" Golds",recordSpan_?QStringLiteral("period"):QStringLiteral("chain"),above==1?QStringLiteral("beats"):QStringLiteral("beat")):QString()));recordsSource_->setToolTip(worldSource_);
        // A Gold that enters the list: the rows under it go down one place.
        QSet<QString> entered;const bool news=pageNews_&&!recordPage_&&!bestShown_.isEmpty();if(news){recordMoves_->before();for(const auto& b:best)if(std::none_of(bestShown_.cbegin(),bestShown_.cend(),[&](const auto& was){return was.gold.block==b.gold.block;}))entered.insert(b.gold.block);}bestShown_=best;
        records_->setRowCount(int(best.size()));for(int row=0;row<best.size();++row){const auto& a=best[row].gold;const int rank=recordPage_*RewardRows+row+1;const double world=recordMerit(a.gap);records_->cell(row,0,QString::number(rank),true);
            auto* merit=records_->cell(row,1,QString::number(a.merit,'f',3));merit->setIcon(rewardIcon(a.kind));merit->setForeground(meritColor(rewards::kindTier(a.kind)));records_->cell(row,2,QString::number(a.gap),true)->setToolTip("Lower prime "+a.lower);
            auto* record=records_->cell(row,3,std::isfinite(world)?QString::number(world,'f',3):QString("—"),true);record->setToolTip(QString("The best merit of the public list for a gap of %1, %2").arg(a.gap).arg(publicListRead()));
            const auto place=explorerPublicPlace(a.lower,a.merit,worldStarts_.value(a.gap),world);const bool beats=place==PublicPlace::Above;auto* share=records_->cell(row,4,std::isfinite(world)?QString(beats?"beats it · %1 %":place==PublicPlace::Itself?"in the list · %1 %":"%1 %").arg(100.*a.merit/world,0,'f',1):QString("—"),true);share->setForeground(QColor(beats?"#ffd700":"#e8fffb"));
            share->setToolTip(beats?QString("This Gold beats the public list, %1: merit %2, against %3 for the best gap of %4 listed").arg(publicListRead(),QString::number(a.merit,'f',3),QString::number(world,'f',3)).arg(a.gap):place==PublicPlace::Itself?QString("This Gold is the one the public list gives for a gap of %1, %2").arg(a.gap).arg(publicListRead()):QString("The merit of this Gold beside the best one listed for the same gap"));
            minerCell(records_,row,5,a.owner);ticketCell(records_,row,6,a.ticketNumber);explorerLink(records_->cell(row,7,QString::number(a.height),true),"b"+a.block);records_->cell(row,8,dateText(a.time,localZone()));
            const bool first=std::isfinite(best[row].before)&&a.merit>best[row].before;records_->cell(row,9,first?QString("when found"):QString())->setToolTip(first?QString("The best merit of the chain when it was found: %1 before it").arg(best[row].before,0,'f',3):QString());}
        records_->fitValues();
        if(news)recordMoves_->after(entered,QColor("#ffd700"));
        const int pages=int(std::max<qint64>(1,(golds+RewardRows-1)/RewardRows));recordsPager_->setPages(recordPage_,pages,golds>0);recordsPager_->setVisible(pages>1);
    }
    void showChart(){
        ExplorerChart::Series s;const auto plain=[](int digits,const QString& unit=QString()){return [digits,unit](double v){auto text=QString::number(v,'f',digits);if(digits&&text.contains('.')){while(text.endsWith('0'))text.chop(1);if(text.endsWith('.'))text.chop(1);}return text+unit;};};
        switch(metric_){case Metric::Merit:s.name="Merit";s.floorName="Difficulty";s.shape=ExplorerChart::Shape::Dots;s.fromZero=false;s.text=plain(3);break;case Metric::Pace:s.name="Time since the block before";s.shape=ExplorerChart::Shape::Bars;s.text=plain(1," min");break;
        case Metric::Power:s.name="Network power";s.note="the graphics cards at work, averaged over an hour";s.text=[](double v){return networkPowerText(v);};break;case Metric::Rosettes:s.name="Rosettes paid";s.shape=ExplorerChart::Shape::Bars;s.text=plain(0);break;case Metric::Coins:s.name="Coins paid";s.shape=ExplorerChart::Shape::Bars;s.text=plain(2,unit_.isEmpty()?QString():" "+unit_);break;}
        std::vector<std::optional<double>> cards;
        if(metric_==Metric::Power){std::vector<qint64> times;for(const auto& b:history_)times.push_back(b.time);cards=cardsPower(times);
            // Blocks older than the tickets read by this computer keep what the chain tells.
            if(std::any_of(cards.cbegin(),cards.cend(),[](const auto& v){return !v;}))s.note+=" · older blocks: the ranges settled in three hours";}
        qint64 before=0,at=0;QHash<QString,QString> names;for(const auto& b:history_){ExplorerChart::Point p;p.height=b.height;at=std::max(at,b.time);p.time=at;if(!names.contains(b.owner)){names.insert(b.owner,b.owner.isEmpty()?QString():shortMiner(b.owner));resolveAddress(b.owner);}p.who=names[b.owner];
            switch(metric_){case Metric::Merit:p.value=b.merit;p.floor=b.target/65536.;break;case Metric::Pace:if(before)p.value=double(std::max<qint64>(0,b.time-before))/60.;break;case Metric::Power:{const auto& v=cards[std::size_t(s.points.size())];p.value=v?*v:b.power();break;}
            case Metric::Rosettes:p.value=b.rosettes[0]+b.rosettes[1]+b.rosettes[2];break;case Metric::Coins:p.value=double(b.coins)/1e10;break;}before=b.time;s.points.append(p);}
        if(history_.size()<2)chart_->setEmptyText(rw_.reading?QString("Reading the blocks of the chain…"):span_?QString("Fewer than two blocks in this period. Choose a longer one."):QString("A chart needs two Gold blocks."));chart_->present(std::move(s));
    }
    void presentRewardsSummary(const rewards::RewardStore::Totals& sum){
        rewardsSummary_->setText(QString("<span style='color:#e8fffb;font-weight:600'>%1</span> · <b style='color:#ffd700'>%2</b> Gold (%3) · <b style='color:#c0c0c0'>%4</b> rosettes (%5) · <b>%6</b> audit pay (%7) · total <b style='color:#e8fffb'>%8</b>")
            .arg(QString("All miners"),explorerNumber(sum.golds),money(sum.gold).toHtmlEscaped(),explorerNumber(sum.rosettes),money(sum.rosette).toHtmlEscaped(),explorerNumber(sum.audits),money(sum.audit).toHtmlEscaped(),money(sum.gold+sum.rosette+sum.audit).toHtmlEscaped()));
        rewardsSummary_->setToolTip(QString("Gold %1\nRosettes %2\nAudit pay %3\nTotal %4").arg(exactly(sum.gold),exactly(sum.rosette),exactly(sum.audit),exactly(sum.gold+sum.rosette+sum.audit)));
    }
    void presentRewardsProgress(){
        if(!rw_.problem.isEmpty()&&!rw_.problemAt.isValid())rw_.problemAt.start();
        // The lists say once why they are not complete, a reading that stopped included.
        if(const auto missing=unread();missing!=std::exchange(unreadTold_,missing)){if(scope_!=Scope::Everyone)listOwned();if(!missing.isEmpty()&&!rw_.problem.isEmpty()){fillPage();if(!selected_.isEmpty())presentBlockFacts(selected_);}}
        QString text;
        if(!rewardsAvailable())text="Rewards need a full node of this chain.";
        else if(!rw_.problem.isEmpty())text="⚠ "+rw_.problem;
        else if(rw_.restored&&rw_.ledger&&rw_.tip<rw_.ledger->height())text=QString("Every Gold block from 1 to %1 read \u00b7 the newer ones follow as soon as your node has them").arg(rw_.ledger->height());
        else if(!rw_.policy)text="Reading the chain's reward policy…";
        else if(rw_.tip<1)text="No Gold block yet: no coin has been paid.";
        else if(rw_.ledger&&rw_.ledger->height()<rw_.tip)text=QString("Reading rewards · block %1 of %2").arg(rw_.ledger->height()).arg(rw_.tip);
        else if(rw_.ledger){const int unexplained=rewardStore_->unexplained();
            text=QString("Every Gold block from 1 to %1 read · %2 · the rosettes written in the last Gold block are paid with the next one (%3 waiting)").arg(rw_.tip).arg(unexplained?QString("%1 blocks not fully explained").arg(unexplained):QString("every coin explained")).arg(rw_.ledger->pendingClaims());}
        rewardsProgress_->setText(text);
        // The number waiting is the one of the last block, or it is not given.
        if(rw_.ledger&&rw_.tip>0&&!rw_.problem.isEmpty())explorerLine(rosetteNote_,"next Gold fills it","next Gold fills it");
        else if(rw_.ledger&&(rw_.restored||(rw_.tip>0&&rw_.ledger->height()!=rw_.tip)))explorerLine(rosetteNote_,"reading the rewards","reading");
        else if(rw_.ledger&&rw_.ledger->height()>0){const int waiting=rw_.ledger->pendingClaims();explorerLine(rosetteNote_,waiting==1?QString("next Gold fills it · 1 waiting"):QString("next Gold fills it · %1 waiting").arg(waiting),waiting==1?QString("1 rosette waits"):QString("%1 rosettes wait").arg(waiting));}
        // The page of one miner gives a number of the last block too: it leaves with the others.
        if(rewardsOnScreen()&&!subject_->isHidden())presentSubject();
        // The first reading of the chain is named in the buttons of the explorer and of tab 02; a new block is read in silence.
        const bool reading=rewardsAvailable()&&rw_.problem.isEmpty()&&rw_.reading;
        if(rw_.ledger&&rw_.tip>0&&rw_.ledger->height()>=rw_.tip)rewardsOnce_=true;
        const auto step=!reading||rewardsOnce_?QString{}:rw_.ledger&&rw_.ledger->height()>0?QString("Reading rosettes \u00b7 %1 of %2").arg(rw_.ledger->height()).arg(rw_.tip):QString("Reading rosettes\u2026");
        if(step!=rewardsStep_){rewardsStep_=step;if(onRewardsStep)onRewardsStep(step);}
    }
    bool rewardsOnce_{},pageBusy_{};QString rewardsStep_,unreadTold_;
    QString loadingStep()const{
        if(pageBusy_)return "Reading blocks\u2026";
        if(detailBusy_)return "Reading details\u2026";
        if((rewardsFilling_&&rewardsAsked_)||pageFilling_)return "Reading rewards\u2026";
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
        if(rw_.restored&&rw_.tip<rw_.ledger->height()){checkKept();return;}  // this node is still catching up with the blocks kept
        if(!rw_.restored&&rw_.ledger&&rw_.ledger->height()>=rw_.tip){  // nothing new since the last read
            if(!rewardStore_||rewardStore_->reportsComplete()||rw_.ledger->height()<1)return;
            rw_.fresh=true;}  // but the auditors of an earlier version's reports, or the end of a pass cut short
        rw_.reading=true;const auto token=rewardsGeneration_;const QPointer<BlockExplorerView> guard(this);presentRewardsProgress();
        if(!rw_.policy){
            services_.call("getblock",{rw_.genesis,2},[guard,token](QJsonValue value,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;rw.reading=false;
                const auto hex=value.toObject().value("tx").toArray().first().toObject().value("hex").toString();
                if(!error.isEmpty()||hex.isEmpty()){rw.problem=error.isEmpty()?QString("The genesis block carries no reward policy"):NodePresence::plain(error);guard->presentRewardsProgress();return;}
                rw.policy=rewards::policyFromGenesis(QByteArray::fromHex(hex.toLatin1()));
                if(!rw.policy){rw.problem="This chain's reward policy is unreadable";guard->presentRewardsProgress();return;}
                if(!rw.restored)rw.ledger=std::make_unique<rewards::Ledger>(*rw.policy);guard->openRewardStore(QByteArray::fromHex(hex.toLatin1()));});return;}
        if(rw_.restored){verifyRestored(token);return;}
        if(!rw_.ticketsRead){readTickets(token);return;}
        nextRewardBlock(token);
    }
    // The blocks read by an earlier opening, then only the new ones.
    // Opened beside the interface: a new version may have every number of the file to write again, and the disk its own pace.
    void openRewardStore(const QByteArray& genesisCoinbase,int tries=0){
        genesisCoinbase_=genesisCoinbase;const auto policy=QCryptographicHash::hash(genesisCoinbase,QCryptographicHash::Sha256);
        rw_.reading=true;presentRewardsProgress();if(rewardStore_)rewardStore_->close();  // what is shown meanwhile is read by its file name
        const auto store=std::make_shared<std::unique_ptr<rewards::RewardStore>>(std::make_unique<rewards::RewardStore>());
        const auto token=rewardsGeneration_;const QPointer<BlockExplorerView> guard(this);
        QThreadPool::globalInstance()->start([=,memory=rewardsInMemory_,folder=services_.rewardsDirectory,genesis=rw_.genesis]{
            bool ready=!memory&&(*store)->open(folder,genesis,policy);
            // Held by another program: tried again for half a minute. Any other refusal of the disk is replaced by the
            // memory of this run: the views read one place only.
            const bool again=!ready&&!memory&&(*store)->held()&&tries<10;
            if(!ready&&!again)ready=(*store)->open({},genesis,policy);
            if(auto* app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[=]{if(!guard||guard->rewardsGeneration_!=token)return;
                if(again){QTimer::singleShot(1000,guard,[=]{if(guard->rewardsGeneration_==token)guard->openRewardStore(genesisCoinbase,tries+1);});return;}
                guard->rw_.reading=false;guard->rewardStore_=std::move(*store);
                if(!ready){guard->rw_.problem="The rewards cannot be kept: "+guard->rewardStore_->lastError();guard->presentRewardsProgress();return;}
                const bool shown=guard->rw_.restored;guard->resumeRewards();if(shown&&!guard->rw_.restored)guard->dropShown();guard->startRewards();
                if(guard->rw_.tip<1&&!guard->rw_.reading){guard->presentRewardsProgress();guard->rewardsRead();}},Qt::QueuedConnection);});  // an empty chain is read at once
    }
    void resumeRewards(){
        const auto kept=rewardStore_->last();rw_.ledger=std::make_unique<rewards::Ledger>(*rw_.policy);rw_.restored=false;if(!kept)return;
        if(!rw_.ledger->restore(kept->ledger)||rw_.ledger->height()!=kept->height||rw_.ledger->hash()!=kept->hash){rw_.ledger=std::make_unique<rewards::Ledger>(*rw_.policy);return rewardStore_->clear();}
        rw_.restored=true;
    }
    // ---- Before the node answers (Alex, 24 Dec 2026: at opening, what was there before closing) ----
    QString keptGenesis_,keptBlock_;QJsonObject newestBlock_;bool keptShown_{};QTimer keepTimer_;
    struct Kept { std::unique_ptr<rewards::RewardStore> store;std::unique_ptr<rewards::Ledger> ledger;KeptExplorer page; };
    void showKept(Kept& kept){
        // A node that already gave its genesis opens the file itself: that opening is the one that counts.
        if(kept.store&&!rewardStore_&&!rw_.ledger&&!rw_.policy){rewardStore_=std::move(kept.store);rw_.ledger=std::move(kept.ledger);rw_.restored=true;}
        presentKept(kept.page);if(rw_.restored){presentRewardsProgress();rewardsRead();startRewards();}
    }
    // The last answers of the node, with their hour. Nothing is asked for them, and the next answer replaces them all.
    void presentKept(const KeptExplorer& kept){
        if(kept.snapshot.isEmpty()||!snapshot_.isEmpty()||!selected_.isEmpty()||!selectedTransaction_.isEmpty()||detailBusy_)return;
        for(auto it=kept.addresses.cbegin();it!=kept.addresses.cend();++it)if(!addresses_.contains(it.key()))addresses_.insert(it.key(),it.value());
        nodeSeenAt_=kept.seenAt;nodeSeenMs_=ms()-NodeSilentMs;nodeQuiet_=nodeStarting_=keptShown_=true;newestBlock_=kept.block;
        presentSnapshot(kept.snapshot,{},true);if(!kept.block.isEmpty()){keptBlock_=kept.block.value("hash").toString();presentBlock(kept.block,{});}refreshAges();
    }
    // Written a few seconds after the node said something new, beside the interface.
    KeptExplorer keptNow()const{KeptExplorer k;k.snapshot=snapshot_;k.block=newestBlock_;k.seenAt=nodeSeenAt_;if(addresses_.size()<=5000)k.addresses=addresses_;return k;}
    bool keepsPage()const{return !keptShown_&&followLatest_&&!services_.rewardsDirectory.isEmpty()&&snapshot_.value("genesis").toString().size()==64;}
    void keepSoon(){if(keepsPage()&&!keepTimer_.isActive())keepTimer_.start();}
    void keepPage(){if(keepsPage())QThreadPool::globalInstance()->start([page=keptNow(),folder=services_.rewardsDirectory,genesis=snapshot_.value("genesis").toString()]{page.write(folder,genesis);});}
    // A node still behind the blocks kept is asked, once for each of its heights, whether it has the same block there.
    void checkKept(){
        if(!rewardStore_||rw_.tip<1||rw_.askedTip==rw_.tip)return;const int at=rw_.askedTip=rw_.tip;const auto token=rewardsGeneration_;const QPointer<BlockExplorerView> guard(this);
        services_.call("getblockhash",{at},[guard,token,at](QJsonValue value,QString error){if(!guard||guard->rewardsGeneration_!=token)return;
            if(!error.isEmpty()){if(guard->rw_.askedTip==at)guard->rw_.askedTip=-1;return;}
            guard->readStore<bool>([at,hash=value.toString()](const auto& store){return store.block(at,hash).has_value();},[guard,token](bool same){
                if(!guard||guard->rewardsGeneration_!=token||!guard->rw_.restored||guard->rw_.astray!=same)return;guard->rw_.astray=!same;guard->dropShown();});});
    }
    // What the pages show of the rewards is no longer that of the file: all of them read it again at once.
    void dropShown(){factsShown_.clear();lifeShown_.clear();rewardsRead();}
    // What the disk keeps is shown at once; the chain then confirms its last block, or has everything read again.
    void verifyRestored(quint64 token){
        const QPointer<BlockExplorerView> guard(this);
        services_.call("getblockhash",{rw_.ledger->height()},[guard,token](QJsonValue value,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;rw.reading=false;
            if(error.isEmpty()&&value.toString()==rw.ledger->hash()){rw.restored=rw.astray=false;guard->presentRewardsProgress();guard->rewardsRead();guard->startRewards();return;}
            // Another branch: nothing of the one kept stays on the screen, and the chain is read again.
            if(error.isEmpty()){guard->resetRewards();guard->dropShown();guard->startRewards();return;}
            rw.problem="Rewards: "+NodePresence::plain(error);guard->presentRewardsProgress();});
    }
    void readTickets(quint64 token){
        const QPointer<BlockExplorerView> guard(this);
        // The node lists the newest reports first: a page that reaches the reports of an earlier pass ends this one.
        // A report the last pass did not bring (retried) has the whole list read once.
        services_.tickets(rw_.ticketOffset,[guard,token](QJsonObject page,QString error){if(!guard||guard->rewardsGeneration_!=token)return;auto& rw=guard->rw_;
            if(!error.isEmpty()){rw.reading=false;rw.problem="Tickets unavailable: "+NodePresence::plain(error);guard->presentRewardsProgress();return;}
            // Read and kept beside the interface: an update has this list read whole once, 46 pages on 551f12d3.
            using Step=rewards::RewardStore::ReportsStep;const auto next=[guard,token](Step step){if(!guard||guard->rewardsGeneration_!=token)return;
                if(!step.kept)return guard->storeFailed();if(!step.done){guard->rw_.ticketOffset=step.next;guard->readTickets(token);return;}guard->rw_.ticketsRead=true;guard->nextRewardBlock(token);};
            const auto kept=guard->rewardStore_->file();const auto era=guard->rewardStore_->era();const int offset=rw.ticketOffset;const bool whole=rw.retried;
            if(kept.isEmpty()){next(guard->rewardStore_->keepReports(rewards::ReportBook{}.addPage(page),offset,whole,era));return;}
            QThreadPool::globalInstance()->start([=]{Step step;{rewards::RewardStore store;if(store.openToKeepReports(kept))step=store.keepReports(rewards::ReportBook{}.addPage(page),offset,whole,era);}
                if(auto* app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[next,step]{next(step);},Qt::QueuedConnection);});});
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
        rewardsInMemory_=true;++rewardsGeneration_;rewardStore_.reset();resetRewards();openRewardStore(genesisCoinbase_);
    }
    void rewardsRead(){
        fillRewards(false);if(scope_==Scope::Everyone)refreshBlockLines();else listOwned();fillPage(true);readPace();countFollowed();
        if(!selected_.isEmpty())presentBlockFacts(selected_);
        emitGoldMerits();
        if(rw_.ledger&&rw_.ledger->height()>=tip_&&tip_>0){if(toldTip_>0&&tip_>toldTip_&&awaited_==tip_)arrived(tip_);toldTip_=tip_;}presentWork();
    }
    // The mean time between the last hundred Golds, and what the newest one paid.
    void readPace(){
        const int tip=rw_.ledger?rw_.ledger->height():0;if(tip<2)return;
        beside<ChainPace>([tip](const auto& store){ChainPace p;p.last=store.summaries(std::max(1,tip-100),tip);if(const auto first=store.summaries(1,1);!first.isEmpty())p.began=first.first().time;return p;},[this](const ChainPace& p){const auto& last=p.last;if(last.size()<2)return;
            // A period the chain is too young to fill is not offered.
            const auto age=last.last().time-p.began;began_=p.began;for(auto* chip:recordPeriods_){const auto days=chip->property("days").toLongLong();chip->setVisible(days==0||age>days*86400);}qint64 shorter=0;for(auto* chip:periods_){const auto days=chip->property("days").toLongLong();chip->setVisible(days==0||age>shorter);shorter=days*86400;}
            const int blocks=int(last.size())-1;pace_=double(last.last().time-last.first().time)/blocks;if(last.last().height==tip_&&last.last().gold){tipLine_=std::isfinite(last.last().merit)?QString("gap %1 · merit %2").arg(last.last().gap).arg(last.last().merit,0,'f',2):QString();tipOwner_=last.last().owner;resolveAddress(last.last().owner);refreshAges();}
            {const auto every=QString::number(pace_/60.,'f',1);explorerLine(goldPace_,QString("one every %1 min over the last %2").arg(every).arg(blocks),QString("one every %1 min").arg(every));}{const auto paid=money(last.last().coins);explorerLine(mintedNote_,"the newest block paid "+paid,"newest: "+paid);}});
    }
    void resetRewards(){++rewardsGeneration_;if(rewardStore_)rewardStore_->clear();auto genesis=rw_.genesis;auto policy=rw_.policy;const int tip=rw_.tip;rw_=RewardState{};rw_.genesis=genesis;rw_.policy=policy;rw_.tip=tip;if(policy)rw_.ledger=std::make_unique<rewards::Ledger>(*policy);}
    // Who found each block listed, its merit and the rosettes it paid.
    quint64 linesAsked_{};
    void refreshBlockLines(){
        const auto asked=++linesAsked_;if(!blocks_->rowCount())return;const int top=blocks_->item(0,0)->text().toInt(),bottom=blocks_->item(blocks_->rowCount()-1,0)->text().toInt();
        beside<QVector<rewards::RewardStore::Summary>>([bottom,top](const auto& store){return store.summaries(bottom,top);},[this,asked](const auto& found){if(asked!=linesAsked_)return;QHash<QString,rewards::RewardStore::Summary> lines;for(const auto& s:found)lines.insert(s.hash,s);
            for(int row=0;row<blocks_->rowCount();++row){auto* hash=blocks_->item(row,5);const auto s=hash?lines.constFind(hash->text()):lines.cend();if(s==lines.cend()||!s->gold)continue;lineCells(row,*s);}
            blocks_->viewport()->update();});
    }
    // Who found a listed block, its merit and the rosettes it paid.
    void lineCells(int row,const rewards::RewardStore::Summary& s){
        minerCell(blocks_,row,2,s.owner);blocks_->item(row,2)->setData(ExplorerLinkRole,QVariant{});blocks_->item(row,2)->setData(Qt::ForegroundRole,QVariant{});
        blocks_->cell(row,6,std::isfinite(s.merit)?QString("%1 · %2").arg(s.gap).arg(s.merit,0,'f',2):QString("—"),true)->setToolTip(QString("Gap of %1, merit %2").arg(s.gap).arg(s.merit,0,'f',3));
        const auto paid=s.rosetteCoins>0?money(s.rosetteCoins):QString{};auto* item=blocks_->cell(row,3,{});item->setData(ExplorerRosettesRole,QVariantList{s.rosettes[0],s.rosettes[1],s.rosettes[2],paid});
        item->setToolTip(QString("Rosettes paid by this block: %1 Silver, %2 Bronze, %3 Rust").arg(s.rosettes[0]).arg(s.rosettes[1]).arg(s.rosettes[2])+(paid.isEmpty()?QString{}:QString(" · %1 to the rosettes").arg(exactly(s.rosetteCoins))));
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
        if(!onChainGolds||!rewardStore_)return;
        if(rw_.astray){onChainGolds({});return;}
        const auto kept=rewardStore_->file();
        if(kept.isEmpty()){
            bool read=false;
            const auto golds=rewardStore_->cardGolds(200,&read);
            if(read)onChainGolds(golds);
            return;
        }
        if(cardsReading_){cardsAgain_=true;return;}cardsReading_=true;
        QThreadPool::globalInstance()->start([kept,guard=QPointer<BlockExplorerView>(this)]{
            QVector<social::ChainGold> golds;bool read=false;{rewards::RewardStore store;if(store.openToRead(kept))golds=store.cardGolds(200,&read);}
            auto* app=QCoreApplication::instance();if(!app)return;
            QMetaObject::invokeMethod(app,[guard,kept,golds,read]{if(!guard)return;guard->cardsReading_=false;
                if(std::exchange(guard->cardsAgain_,false)){guard->readCardGolds();return;}
                if(read&&guard->onChainGolds&&guard->rewardStore_&&!guard->rw_.astray&&guard->rewardStore_->file()==kept)
                    guard->onChainGolds(golds);},Qt::QueuedConnection);});
    }
    void setQuery(const QString& label,const QString& script,const QString& ticket){
        queryLabel_=label;queryScript_=script;queryTicket_=ticket;rewardPage_=0;rewardFacts_={};queryChip_->setText(label.isEmpty()?QString():onButton(label)+QStringLiteral("  ✕"));queryChip_->setVisible(!label.isEmpty());
        if(!label.isEmpty()){const QSignalBlocker b1(allMiners_),b2(myMiner_);allMiners_->setChecked(false);myMiner_->setChecked(false);}
        else if(!myMiner_->isChecked())allMiners_->setChecked(true);
        // The status line spoke of the ticket or address searched: it no longer does once the filter goes.
        if(label.isEmpty()&&(status_->text().startsWith("Ticket ")||status_->text().startsWith("Address ")))say("Rewards, newest first");
        fillRewards();
    }
    // ---- The words ----
    ExplorerWordsPanel* words_{};ChartChip* wordsChip_{};
    QRect wordsPlace()const{const int wide=std::min(420,width()-36),top=stack_->y();return {width()-wide-18,top,wide,std::max(200,height()-top-12)};}
    void openWords(){wordsChip_->setChecked(true);words_->open(wordsPlace());}
    // Each heading explains itself: the word it carries, or the one it stands for.
    void explainHeadings(){
        static const QHash<QString,QString> same{{"Golds","Gold"},{"All Golds","Gold"},{"Rosettes","Rosette"},{"Rosettes paid","Rosette"},{"First audit","Audit"},{"Second audit","Audit"},{"Range start","Range"},{"Audit pay","Audit pot"},{"Of the best","Best for this length"}};
        for(auto* table:{blocks_,payees_,blockRewards_,inscribed_,settled_,rewards_,miners_,records_})for(int c=0;c<table->columnCount();++c)if(auto* head=table->horizontalHeaderItem(c)){const auto text=explorerWord(same.value(head->text(),head->text()));if(!text.isEmpty())head->setToolTip(text);}
    }
    // ---- Sharing a block, keeping a list ----
    // What leaves this computer carries the public name of a miner or its address: never a name of the address book, never "You".
    QString publicMiner(const QString& script)const{const auto name=publicName(script);const auto address=addresses_.value(script);return !name.isEmpty()?name:explorerShortHash(address.isEmpty()?script:address,7);}
    QString shareText()const{
        const auto& b=selectedTransaction_.isEmpty()?selected_:selectedTransaction_;if(!selectedTransaction_.isEmpty())return QString("PGN transaction\n%1\nin block %2").arg(b.value("txid").toString(),b.value("blockhash").toString());
        const int height=b.value("height").toInt();const auto at=utcDateText(b.value("time").toInteger());QStringList lines{QString("PGN block %1 · %2").arg(height).arg(at)};
        if(story_.read&&!story_.owner.isEmpty())lines<<explorerStory(story_,height,publicMiner(story_.owner),false)<<QString("Gold of merit %1, a gap of %2").arg(story_.merit,0,'f',3).arg(goldGapLength_);lines<<b.value("hash").toString();return lines.join('\n');
    }
    // A picture of the block, drawn for sharing: what it is, its story, its merit and its life. Not a photograph of the window.
    QImage shareImage()const{
        const int w=1200,h=630;QImage image(w*2,h*2,QImage::Format_RGB32);image.setDevicePixelRatio(2);image.fill(QColor("#010b10"));QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);const int height=selected_.value("height").toInt();const auto at=utcDateText(selected_.value("time").toInteger());
        gapRosetteIcon(MeritTier::Gold,false).paint(&p,QRect(40,28,42,50));p.setFont(ChartTextFont(34,true));p.setPen(QColor("#e8fffb"));p.drawText(QRect(98,26,600,52),Qt::AlignLeft|Qt::AlignVCenter,QString("Block %1").arg(height));p.setFont(ChartTextFont(16));p.setPen(QColor("#9fc4c4"));p.drawText(QRect(500,26,660,52),Qt::AlignRight|Qt::AlignVCenter,at);
        p.setFont(ChartTextFont(18));p.setPen(QColor("#e8fffb"));if(story_.read)p.drawText(QRect(40,88,1120,54),Qt::AlignLeft|Qt::AlignTop|Qt::TextWordWrap,explorerStory(story_,height,publicMiner(story_.owner),false));
        if(story_.read){p.setFont(ChartNumberFont(40));p.setPen(QColor("#ffd700"));p.drawText(QRect(40,146,360,56),Qt::AlignLeft|Qt::AlignVCenter,QString::number(story_.merit,'f',3));p.setFont(ChartTextFont(14));p.setPen(QColor("#9fc4c4"));p.drawText(QRect(40,200,360,22),Qt::AlignLeft|Qt::AlignVCenter,QString("merit, a gap of %1").arg(goldGapLength_));}
        const auto draw=[&p](QWidget& one,const QPoint& to,const QSize& size){one.setAttribute(Qt::WA_DontShowOnScreen);one.setFixedSize(size);one.ensurePolished();QPixmap shot(size*2);shot.setDevicePixelRatio(2);shot.fill(Qt::transparent);one.render(&shot,{},{},QWidget::DrawChildren);p.drawPixmap(to,shot);};
        {MeritScale scale;scale.present(scale_->target(),scale_->merit(),scale_->record());draw(scale,{420,144},{740,74});}
        {BlockLifeView life;life.name=[this](const QString& script){return publicMiner(script);};life.money=life_->money;life.setFixedSize(1120,330);life.present(shownLife_,false);draw(life,{40,236},{1120,330});}
        p.setFont(ChartNumberFont(13));p.setPen(QColor("#9fc4c4"));p.drawText(QRect(40,582,900,24),Qt::AlignLeft|Qt::AlignVCenter,selected_.value("hash").toString());p.setFont(ChartTextFont(14,true));p.setPen(QColor("#69efc5"));p.drawText(QRect(860,582,300,24),Qt::AlignRight|Qt::AlignVCenter,"PGN Horizon");return image;
    }
    quint64 goldGapLength_{};
    // Where to write: the last folder used, a name that says what the file holds. Empty: the user changed their mind.
    // The page goes on behind the window that asks.
    void askWhere(const QString& title,const QString& name,const QString& kinds,std::function<void(QString)> then){
        const auto folder=QSettings().value("explorer/folder",QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
        const auto chosen=[then=std::move(then)](const QString& file){if(file.isEmpty())return;QSettings().setValue("explorer/folder",QFileInfo(file).absolutePath());then(file);};
        if(askFile)return chosen(askFile(folder+"/"+name));
        auto* ask=new QFileDialog(this,title,folder,kinds);ask->setAttribute(Qt::WA_DeleteOnClose);ask->setAcceptMode(QFileDialog::AcceptSave);ask->setFileMode(QFileDialog::AnyFile);ask->setDefaultSuffix(QFileInfo(name).suffix());ask->selectFile(name);connect(ask,&QFileDialog::fileSelected,this,chosen);ask->open();
    }
    void written(const QString& file,bool done,const QString& why){say(done?"Saved · "+QDir::toNativeSeparators(file):QString("Not saved: %1. Choose another folder.").arg(why.isEmpty()||why=="Unknown error"?QString("this folder has no room left or refuses the file"):why),!done);}
    // A menu that lives by itself: the node, the clock and the scene go on while it is open.
    QMenu& openMenu(const char* name){auto* menu=new QMenu(this);menu->setAttribute(Qt::WA_DeleteOnClose);menu->setObjectName(name);menu->setStyleSheet(HorizonTrayMenuStyle());return *menu;}
    void openShare(){
        auto& menu=openMenu("pgn-explorer-share-menu");const bool gold=selectedTransaction_.isEmpty()&&story_.read&&shownLife_.height==selected_.value("height").toInt();
        connect(menu.addAction("Copy as text"),&QAction::triggered,this,[this]{copyText(copy_,shareText());say("Copied. Pasted in the search of another Horizon, it opens the same block.");});
        if(gold){connect(menu.addAction("Copy as a picture"),&QAction::triggered,this,[this]{QApplication::clipboard()->setImage(shareImage());say("Picture copied: paste it in a chat or a document.");});
            connect(menu.addAction("Save the picture…"),&QAction::triggered,this,[this]{const auto image=shareImage();askWhere("Save the picture",QString("pgn-block-%1.png").arg(selected_.value("height").toInt()),"Pictures (*.png)",[this,image](const QString& file){QSaveFile out(file);const bool done=out.open(QIODevice::WriteOnly)&&image.save(&out,"PNG")&&out.commit();written(file,done,out.errorString());});});}
        menu.addSeparator();connect(menu.addAction(selectedTransaction_.isEmpty()?"Copy the block hash":"Copy the transaction ID"),&QAction::triggered,this,[this]{copyText(copy_,selectedTransaction_.isEmpty()?selected_.value("hash").toString():selectedTransaction_.value("txid").toString());});
        connect(menu.addAction("Copy every field (JSON)"),&QAction::triggered,this,[this]{const auto value=selectedTransaction_.isEmpty()?selected_:selectedTransaction_;copyText(copy_,QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Indented)));});
        menu.popup(copy_->mapToGlobal(QPoint(0,copy_->height()+4)));
    }
    // The whole list of this page, with its filter, not only the rows on screen. Opens in any spreadsheet.
    ChartChip* export_{};
    static QString cell(QString text){if(!text.isEmpty()&&QStringLiteral("=+-@\t\r\n").contains(text[0]))text.prepend('\'');return text;}   // a name is never run as a formula
    // A file travels: its hours are UTC, and its heading says so.
    void exportList(){
        if(!rewardStore_||rw_.restored){say("The blocks of the chain are still being read: try again in a moment",true);return;}
        const int page=stack_->currentIndex();QString name,head;std::function<QStringList(const rewards::RewardStore&)> rows;using published=QStringList;const auto line=[](const published& cells){return science::published_gaps_detail::csvLine(cells);};
        const auto time=[](qint64 t){return QDateTime::fromSecsSinceEpoch(t).toUTC().toString("yyyy-MM-dd HH:mm:ss");};const auto coins=[](qint64 c){return wallet::formatAtomicPgn(c).remove(',').remove(' ');};
        // Names are looked up here, on the interface's thread; the rows are read beside it.
        QHash<QString,QString> names,addresses=addresses_;if(minerName)for(const auto& script:rewardStore_->owners())names.insert(script,cell(publicName(script)));const auto who=[names,addresses](const QString& script){return QStringList{names.value(script),addresses.value(script,script)};};const auto credit=[names](const QString& script,bool gap){return gap?explorerCredit(names.value(script)):QString();};
        const auto merit=[](double m){return std::isfinite(m)?QString::number(m,'f',6):QString();};const int tip=rw_.ledger?rw_.ledger->height():0;const auto me=ownScripts();
        if(page==RewardsPage){name=!queryTicket_.isEmpty()?"ticket-"+QString(queryTicket_).remove(QRegularExpression("[^0-9]")):subjectScript().isEmpty()?QString("rewards"):"miner-"+subjectScript().right(8);head=line({"Block","Time (UTC)","Reward","Ticket","Miner name","Miner address","Gap","Merit","Lower prime","Coins","Credit"});const auto filter=rewardFilter();
            rows=[=](const rewards::RewardStore& store){QStringList out;for(const auto& a:store.page(filter,0,ExportRows))out<<line(QStringList{QString::number(a.height),time(a.time),rewards::kindName(a.kind),a.ticketNumber}+who(a.owner)+QStringList{a.gap?QString::number(a.gap):QString(),merit(a.merit),a.lower,coins(a.coin),credit(a.owner,a.gap>0)});return out;};}
        else if(page==MinersPage){name="miners";head=line({"Rank","Miner name","Miner address","Last 100 Golds","Last 1000 Golds","All Golds","Rosettes","Coins","Last Gold block"});rows=[=](const rewards::RewardStore& store){QStringList out;int rank=0;for(const auto& m:store.miners(tip,me))out<<line(QStringList{QString::number(++rank)}+who(m.owner)+QStringList{QString::number(m.last100),QString::number(m.last1000),QString::number(m.golds),QString::number(m.rosettes),coins(m.coins),m.last?QString::number(m.last):QString()});return out;};}
        else if(page==RecordsPage){name=recordSpan_?QString("records-%1-days").arg(recordSpan_/86400):QString("records");head=line({"Rank","Merit","Gap","Best merit for this gap length","Lower prime","Miner name","Miner address","Ticket","Block","Time (UTC)","Credit"});const auto world=worldMerits_;const auto since=recordSpan_?QDateTime::currentSecsSinceEpoch()-recordSpan_:0;
            rows=[=](const rewards::RewardStore& store){QStringList out;int rank=0;for(const auto& b:store.bestGolds(0,ExportRows,since)){const auto& a=b.gold;out<<line(QStringList{QString::number(++rank),merit(a.merit),QString::number(a.gap),merit(world.value(a.gap,std::nan(""))),a.lower}+who(a.owner)+QStringList{a.ticketNumber,QString::number(a.height),time(a.time),credit(a.owner,true)});}return out;};}
        else{const int from=page==ChartsPage&&!history_.isEmpty()?history_.first().height:1;name=page==ChartsPage?"blocks-of-the-chart":scope_==Scope::Mine?"my-blocks":scope_==Scope::Followed?"followed-blocks":"blocks";head=line({"Block","Time (UTC)","Found by","Miner address","Merit","Gap","Difficulty","Silver paid","Bronze paid","Rust paid","Coins paid","Block hash","Credit"});const auto owners=page==BlocksPage&&scope_!=Scope::Everyone?scopeOwners():QStringList{};const bool some=page==BlocksPage&&scope_!=Scope::Everyone;
            rows=[=](const rewards::RewardStore& store){QStringList out;auto all=some?store.foundBy(owners,0,ExportRows).blocks:store.summaries(from,tip);if(!some)std::reverse(all.begin(),all.end());for(const auto& s:all)out<<line(QStringList{QString::number(s.height),time(s.time)}+who(s.owner)+QStringList{merit(s.merit),s.gap?QString::number(s.gap):QString(),QString::number(s.target/65536.,'f',3),QString::number(s.rosettes[0]),QString::number(s.rosettes[1]),QString::number(s.rosettes[2]),coins(s.coins),s.hash,credit(s.owner,s.gap>0)});return out;};}
        askWhere("Export this list","pgn-"+name+".csv","Spreadsheets (*.csv)",[this,rows,head](const QString& file){writeList(rows,head,file);});
    }
    void writeList(const std::function<QStringList(const rewards::RewardStore&)>& rows,const QString& head,const QString& file){
        if(!rewardStore_||rw_.restored){say("The blocks of the chain are still being read: try again in a moment",true);return;}
        say("Writing the list…");export_->setEnabled(false);struct Done{bool ok{};qsizetype rows{};QString why;};
        beside<Done>([rows,head,file](const auto& store){Done d;const auto all=rows(store);d.rows=all.size();QSaveFile out(file);d.ok=out.open(QIODevice::WriteOnly)&&out.write("\xEF\xBB\xBF"+head.toUtf8()+"\r\n")>0;if(d.ok)for(const auto& one:all)if(out.write(one.toUtf8()+"\r\n")<0){d.ok=false;break;}d.ok=d.ok&&out.commit();d.why=out.errorString();return d;},
            [this,file](const Done& d){export_->setEnabled(true);if(d.ok)say(QString("Saved %1 rows · %2").arg(explorerNumber(d.rows),QDir::toNativeSeparators(file)));else written(file,false,d.why);},true,[this]{export_->setEnabled(true);});
    }
    static constexpr int ExportRows=1000000;
    // ---- Travelling in time ----
    static QString dayText(const QDateTime& day){return QLocale(QLocale::English).toString(day.date(),"d MMMM yyyy")+(day.time()==QTime(0,0)?QString():day.time().toString(" HH:mm"));}
    QString arrivedAt_;
    // The first block found from this moment on, in the list and open beside it.
    void goTo(const QDateTime& when){
        if(!when.isValid()||!rewardStore_||rw_.restored){say("The blocks of the chain are still being read: try this date again in a moment",true);return;}
        beside<QPair<int,qint64>>([at=when.toSecsSinceEpoch()](const auto& store){const int h=store.heightAt(at);qint64 time=0;if(const auto line=store.summaries(h,h);h>0&&!line.isEmpty())time=line.first().time;return qMakePair(h,time);},[this,when](const QPair<int,qint64>& f){
            if(f.first<=0){arrivedAt_="No block from "+dayText(when)+" on yet: this is the newest one";openLatest();return;}leave();openPage(BlocksPage);if(scope_!=Scope::Everyone){everyone_->setChecked(true);scope_=Scope::Everyone;}
            // The block asked for stands in the middle of the list, with what came just before and just after it.
            const int top=f.first+BlockPageRows/2;page(top>=tip_?-1:top);const auto found=QDateTime::fromSecsSinceEpoch(f.second,localZone());
            arrivedAt_=found.date()==when.date()?QString("Block %1 is the first one from %2 on").arg(f.first).arg(dayText(when)):QString("No block on %1. Block %2, of %3, is the next one").arg(dayText(when)).arg(f.first).arg(dayText(found.date().startOfDay(localZone())));
            const auto token=++detailGeneration_;detailBusy_=true;services_.height(f.first,[guard=QPointer<BlockExplorerView>(this),token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});});
    }
    void chooseDay(QWidget* under){
        auto& menu=openMenu("pgn-explorer-days");auto* action=new QWidgetAction(&menu);auto* days=new QCalendarWidget;days->setObjectName("pgn-explorer-calendar");days->setLocale(QLocale(QLocale::English));days->setGridVisible(false);days->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);days->setFirstDayOfWeek(Qt::Monday);days->setMaximumDate(QDate::currentDate());if(began_>0)days->setMinimumDate(QDateTime::fromSecsSinceEpoch(began_,localZone()).date());
        QTextCharFormat plain;plain.setForeground(QColor("#e8fffb"));{QTextCharFormat head;head.setForeground(QColor("#9fc4c4"));head.setBackground(QColor("#0a2830"));days->setHeaderTextFormat(head);}days->setWeekdayTextFormat(Qt::Saturday,plain);days->setWeekdayTextFormat(Qt::Sunday,plain);if(!selected_.isEmpty())days->setSelectedDate(QDateTime::fromSecsSinceEpoch(selected_.value("time").toInteger(),localZone()).date());
        MenuContent::hold(days);action->setDefaultWidget(days);menu.addAction(action);connect(days,&QCalendarWidget::clicked,this,[this,open=QPointer<QMenu>(&menu)](const QDate& day){if(!open||!open->isVisible())return;open->close();goTo(day.startOfDay(localZone()));});connect(days,&QCalendarWidget::activated,this,[this,open=QPointer<QMenu>(&menu)](const QDate& day){if(!open||!open->isVisible())return;open->close();goTo(day.startOfDay(localZone()));});
        QTimer::singleShot(0,days,[days]{days->setFocus();});menu.popup(under->mapToGlobal(QPoint(0,under->height()+4)));
    }
    qint64 began_{};ChartChip* toDate_{};
    // ---- Two miners side by side ----
    MinerDuel* duel_{};ChartChip* duelists_[2]{};QString duelist_[2];quint64 duelAsked_{};QVector<rewards::RewardStore::Miner> ranked_;QLabel* duelNote_{};
    void compare(const QString& script){if(script.isEmpty())return;if(duelist_[0]!=script)duelist_[mine(duelist_[0])?1:0]=script;if(duelist_[0]==duelist_[1])duelist_[1].clear();if(stack_->currentIndex()!=MinersPage)openMode(MinersPage);else fillDuel();}
    void fillDuel(){
        const auto pick=[this](const QString& other){for(const auto& m:ranked_)if(m.owner!=other)return m.owner;return QString();};
        if(duelist_[0].isEmpty()){const auto me=std::find_if(ranked_.cbegin(),ranked_.cend(),[this](const auto& m){return mine(m.owner);});duelist_[0]=me==ranked_.cend()?pick(duelist_[1]):me->owner;}if(duelist_[1].isEmpty()||duelist_[1]==duelist_[0])duelist_[1]=pick(duelist_[0]);
        const bool two=!duelist_[0].isEmpty()&&!duelist_[1].isEmpty();for(int s=0;s<2;++s){duelists_[s]->setEnabled(ranked_.size()>1);duelists_[s]->setText((duelist_[s].isEmpty()?QString("—"):onButton(shortMiner(duelist_[s]))+(mine(duelist_[s])?" · You":""))+QStringLiteral("  ▾"));resolveAddress(duelist_[s]);}
        if(!two){duel_->setEmptyText(ranked_.isEmpty()?miners_->emptyText():QString("Only one miner received coins on this chain so far.\nTwo miners can be compared as soon as a second one does."));return;}
        const auto asked=++duelAsked_;const int tip=rw_.ledger?rw_.ledger->height():0;using Pair=QPair<rewards::RewardStore::Figures,rewards::RewardStore::Figures>;
        const auto all=[this](const QString& script){return mine(script)?ownScripts():script.isEmpty()?QStringList{}:QStringList{script};};
        beside<Pair>([a=all(duelist_[0]),b=all(duelist_[1]),tip](const auto& store){return Pair{store.figures(a,tip),store.figures(b,tip)};},[this,asked,tip](const Pair& f){if(asked!=duelAsked_)return;const rewards::RewardStore::Figures* side[]{&f.first,&f.second};QVector<MinerDuel::Line> lines;
            const auto line=[&](const QString& label,auto size,auto text,bool low=false){MinerDuel::Line l;l.label=label;l.lowWins=low;for(int s=0;s<2;++s){l.size[s]=double(size(*side[s]));l.text[s]=text(*side[s]);}lines.append(l);};const auto count=[](qint64 n){return explorerNumber(n);};
            line("Last 100 Golds",[](auto& x){return x.miner.last100;},[&](auto& x){return QString("%1 %").arg(double(x.miner.last100)*100./std::clamp(tip,1,100),0,'f',1);});line("All Golds",[](auto& x){return x.miner.golds;},[&](auto& x){return count(x.miner.golds);});line("Rosettes",[](auto& x){return x.miner.rosettes;},[&](auto& x){return count(x.miner.rosettes);});
            line("Received · "+unit_,[](auto& x){return x.miner.coins;},[&](auto& x){return explorerCoins(x.miner.coins);});line("Best merit",[](auto& x){return std::isfinite(x.best)?x.best:0.;},[&](auto& x){return std::isfinite(x.best)?QString("%1 · gap %2").arg(x.best,0,'f',3).arg(x.bestGap):QString("—");});line("Golds in a row",[](auto& x){return x.streak;},[&](auto& x){return count(x.streak);});
            duel_->present({shortMiner(duelist_[0]),side[0]->golds},{shortMiner(duelist_[1]),side[1]->golds},lines);});
    }
    void chooseDuelist(int s){
        auto& menu=openMenu("pgn-explorer-menu");menu.setStyleSheet(HorizonTrayMenuStyle()+"QMenu::item{padding-left:30px;}QMenu::indicator{left:10px;}");for(const auto& m:ranked_.mid(0,30)){auto* one=menu.addAction(onButton(minerText(m.owner))+"   "+explorerNumber(m.golds)+(m.golds==1?" Gold":" Golds"));one->setCheckable(true);one->setChecked(m.owner==duelist_[s]);connect(one,&QAction::triggered,this,[this,s,who=m.owner]{if(who==duelist_[1-s])duelist_[1-s]=duelist_[s];duelist_[s]=who;fillDuel();});}
        menu.popup(duelists_[s]->mapToGlobal(QPoint(0,duelists_[s]->height()+4)));
    }
    // ---- Records of a period ----
    qint64 recordSpan_{};QVector<ExplorerTile*> feats_;QVector<ChartChip*> recordPeriods_;QLabel* recordsSource_{};
    void showFeats(const rewards::RewardStore::Feats& f){
        int n=0;const auto tile=[&](const QString& caption,const QString& value,const QString& sub,int height,const QString& tip,const QString& brief={}){auto* t=feats_[n++];t->setProperty("pgn_link",height>0?QString("h%1").arg(height):QString());t->present(height>0?0:-1,caption,value,sub,tip,{},brief);t->setChecked(false);};const auto none=QString("—");
        tile("BEST MERIT",std::isfinite(f.best)?QString::number(f.best,'f',3):none,f.bestHeight?QString("gap %1 · block %2").arg(f.bestGap).arg(f.bestHeight):QString("no Gold in this period"),f.bestHeight,"The highest merit of this period. Click to open its block.");
        tile("LONGEST STREAK",f.streak?QString("%1 in a row").arg(f.streak):none,f.streak?QString("%1, up to block %2").arg(shortMiner(f.streakOwner)).arg(f.streakEnd):QString(),f.streakEnd,"The most blocks found one after the other by the same miner",f.streak?QString("up to block %1").arg(f.streakEnd):QString());if(f.streak)resolveAddress(f.streakOwner);
        tile("FASTEST GOLD",f.fastest>=0?explorerDuration(f.fastest):none,f.fastestHeight?QString("block %1 after the one before").arg(f.fastestHeight):QString(),f.fastestHeight,"The shortest time between two Golds",f.fastestHeight?QString("block %1").arg(f.fastestHeight):QString());tile("LONGEST WAIT",f.slowest>=0?explorerDuration(f.slowest):none,f.slowestHeight?QString("before block %1").arg(f.slowestHeight):QString(),f.slowestHeight,"The longest time between two Golds");
        tile("BUSIEST DAY",f.dayGolds?QString("%1 Golds").arg(f.dayGolds):none,f.dayGolds?"on "+f.day:QString(),f.dayHeight,"The day with the most Golds. Click to open its first block.");
        const int next=tip_>0?(tip_/100+1)*100:0;tile("NEXT MILESTONE",next?"Block "+explorerNumber(next):none,next?pace_>0?"in about "+explorerDuration(qint64(pace_*(next-tip_))):QString("time not known yet"):QString(),0,next?QString("Every hundredth block of the chain: %1 to go. The time is an estimate from the last hundred Golds.").arg(next-tip_==1?QString("1 Gold"):QString("%1 Golds").arg(next-tip_)):QString("Every hundredth block of the chain"));
    }
    // ---- Search: what is typed is recognised at once, and says what it will open ----
    void hideSuggestions(){if(suggestions_)suggestions_->hide();}
    void suggest(){
        const auto text=explorerTyped(search_->text());suggestions_->clear();if(text.isEmpty()){hideSuggestions();return;}
        const auto day=explorerDay(text,localZone());
        const auto add=[this](const QString& kind,const QString& what,const QString& more,const QString& to){auto* item=new QListWidgetItem(kind+"   "+what+(more.isEmpty()?QString():"   "+more));item->setData(Qt::UserRole,to);suggestions_->addItem(item);};
        if(day.isValid())add("Date",dayText(day),"the first block from then on","d"+QString::number(day.toSecsSinceEpoch()));
        static const QRegularExpression number("^(#|ticket\\s*)?(\\d{1,9})$",QRegularExpression::CaseInsensitiveOption),hex("^[0-9a-f]{4,64}$");const auto low=text.toLower();
        if(const auto m=number.match(text);m.hasMatch()){const int n=m.captured(2).toInt();const int tip=snapshot_.value("height").toInt(-1);if(m.captured(1).isEmpty()){if(n<=tip)add("Block",QString::number(n),{},QString("h%1").arg(n));}
            if(services_.call)add("Ticket",QString::number(n),"what it found and received","t"+QString::number(n));}
        else{if(low.size()==64&&hex.match(low).hasMatch())add("Block or transaction",explorerShortHash(low,10),{},"a"+low);
            else if(hex.match(low).hasMatch()&&rewardStore_&&!rw_.astray)if(const int height=rewardStore_->blockLike(low);height>0)add("Block",QString::number(height),"hash "+low+"…",QString("h%1").arg(height));
            for(auto it=addresses_.cbegin();it!=addresses_.cend()&&suggestions_->count()<8;++it){const auto name=nameOf(it.key());if(it.value().startsWith(low)||(!name.isEmpty()&&name.contains(text,Qt::CaseInsensitive)))add("Miner",name.isEmpty()?explorerShortHash(it.value(),10):name,name.isEmpty()?QString():explorerShortHash(it.value(),7),"m"+it.key());}
            if(!suggestions_->count()&&!pgn::social::segwitV0Script(text).isEmpty())add("Address",explorerShortHash(text,10),{},"a"+text);}
        if(!suggestions_->count()){auto* item=new QListWidgetItem(text.size()>=20&&!text.contains(' ')?"Press Enter to look this up on the chain":"Nothing matches yet: type a block, a ticket, a miner or a full hash");item->setFlags(Qt::NoItemFlags);suggestions_->addItem(item);}
        else suggestions_->setCurrentRow(0);
        const auto at=search_->mapTo(this,QPoint(0,search_->height()+4));suggestions_->setGeometry(at.x(),at.y(),std::min(search_->width(),620),suggestions_->count()*34+4);suggestions_->show();suggestions_->raise();
    }
    void openSuggestion(){
        const auto* item=suggestions_->isVisible()?suggestions_->currentItem():nullptr;const auto to=item?item->data(Qt::UserRole).toString():QString();hideSuggestions();
        sought_=search_->text();if(to.isEmpty()){inspect(sought_);return;}follow(to);search_->selectAll();
    }
    void applyChrome(){
        setStyleSheet(WalletAccountStyle()+QStringLiteral(
            "QFrame#pgn-explorer-fact{background:#061b22;border:1px solid #17434d;border-radius:8px;}"
            "QFrame#pgn-explorer-gold{background:qlineargradient(x1:0,y1:0,x2:.5,y2:0,stop:0 #1b1c0c,stop:1 #061b22);border:1px solid #5d5215;border-radius:8px;}"
            "QPushButton#pgn-explorer-back,QPushButton#pgn-explorer-previous-block,QPushButton#pgn-explorer-next-block{padding:0;min-width:32px;max-width:32px;font:600 18px 'Segoe UI';}"
            "QTabWidget#pgn-explorer-detail-tabs::pane{border:0;top:0;}QSplitter::handle{background:transparent;}"
            "QListWidget#pgn-explorer-suggestions{font:13px 'Segoe UI';background:#061b22;color:#e8fffb;border:1px solid #256573;border-radius:8px;outline:0;}"
            "QListWidget#pgn-explorer-suggestions::item{height:34px;padding:0 12px;border:0;}QListWidget#pgn-explorer-suggestions::item:selected,QListWidget#pgn-explorer-suggestions::item:hover{background:#0d4948;color:#ffffff;}QListWidget#pgn-explorer-suggestions::item:disabled{color:#9fc4c4;background:transparent;}"
            "QFrame#pgn-explorer-detail{background:transparent;}"
            "QLineEdit#pgn-explorer-search{font:13px 'Segoe UI';min-height:32px;padding:0 12px;border-radius:8px;border:1px solid #256573;background:#061b22;color:#e8fffb;}"
            "QLineEdit#pgn-explorer-search:focus{border-color:#69efc5;}"
            "QTreeWidget{font:13px 'Segoe UI';background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;border:1px solid #17434d;border-radius:8px;}"
            "QTreeWidget::item{padding:3px 2px;}"
            // The border rule makes Qt keep the padding in every row, not only in the chosen one.
            "QFrame#pgn-explorer-fact[pgn_leads=\"true\"]:hover,QFrame#pgn-explorer-fact:focus{border-color:#69efc5;background:#0a2830;}"
            "QTableWidget::item{padding:3px 8px;border:0;}QTableWidget#pgn-native-network-blocks::item{padding:3px 6px;border:0;}"));
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);hideSuggestions();if(words_&&words_->isVisible())words_->setGeometry(wordsPlace());arrangeRankings();const auto orientation=width()<960?Qt::Vertical:Qt::Horizontal;if(!splitInitialized_||body_->orientation()!=orientation){body_->setOrientation(orientation);const int list=std::max(width()*40/100,std::min(536,width()*45/100));body_->setSizes(orientation==Qt::Horizontal?QList<int>{list,width()-list}:QList<int>{height()*40/100,height()*60/100});splitInitialized_=true;}arrangeColumns();QTimer::singleShot(0,this,[this]{arrangePaid();});}
    // The number of transactions is in the block's own tile: its column comes when the list is wide enough.
    // In a small window the name of the miner keeps its room, and the least useful column goes.
    void arrangeRankings(){const bool tight=width()<1200;miners_->setColumnHidden(3,tight);miners_->setColumnWidth(2,tight?176:210);records_->setColumnHidden(9,tight);records_->setColumnWidth(6,tight?96:110);}
    void arrangeColumns(){const int room=blocks_->viewport()->width();blocks_->setColumnHidden(4,room<700);blocks_->setColumnHidden(3,room<430);blocks_->setColumnWidth(3,room<520?150:room<620?202:236);if(heard_)heard_->setColumnWidth(2,std::clamp(live_->width()-460,170,290));}
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==blocks_->viewport()&&event->type()==QEvent::Resize)arrangeColumns();
        if(watched==details_&&event->type()==QEvent::Resize)arrangePaid();
        if(watched==life_&&event->type()==QEvent::Show)QTimer::singleShot(0,this,[this]{playLife();});
        if(watched==search_&&event->type()==QEvent::FocusOut)QTimer::singleShot(150,this,[this]{if(!search_->hasFocus())hideSuggestions();});
        if(watched==search_&&event->type()==QEvent::KeyPress){const int key=static_cast<QKeyEvent*>(event)->key();
            if(key==Qt::Key_Escape){if(suggestions_->isVisible())hideSuggestions();else search_->clear();return true;}
            if((key==Qt::Key_Down||key==Qt::Key_Up)&&!search_->text().trimmed().isEmpty()){if(!suggestions_->isVisible()){suggest();return true;}
                const int n=suggestions_->count();suggestions_->setCurrentRow((suggestions_->currentRow()+(key==Qt::Key_Down?1:n-1))%n);return true;}}
        return QWidget::eventFilter(watched,event);}
    void hideEvent(QHideEvent* event)override{QWidget::hideEvent(event);workTimer_.stop();ageTimer_.stop();if(live_)live_->forget();}
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);workTimer_.start();ageTimer_.start();refreshAges();noteSeen();QTimer::singleShot(0,this,[this]{presentWork();askWork();});startRewards();readWorldRecords();refreshMinerCells();if(pageStale_)QTimer::singleShot(0,this,[this]{if(pageStale_)fillPage();});
        // The list left alone while it was out of sight is filled now, after this event.
        if(rewardsStale_)QTimer::singleShot(0,this,[this]{if(rewardsStale_)fillRewards();});}

public:
    // "Reading rosettes · 120 of 495" during the first reading of the chain, empty once done.
    std::function<void(QString)> onRewardsStep;
    std::function<void(QVector<social::ChainGold>)> onChainGolds;
    // New rewards are read. Tab 02 then asks for the tickets it shows, and for nothing else.
    std::function<void()> onRewardsRead;
    // The power of the cards at work at each of these times (network_power_feed.h), nothing where the tickets were not read.
    std::function<std::vector<std::optional<double>>(const std::vector<qint64>&)> networkPower;
    std::vector<std::optional<double>> cardsPower(const std::vector<qint64>& times)const{
        auto out=networkPower?networkPower(times):std::vector<std::optional<double>>{};out.resize(times.size());return out;}
    std::function<QString(const QString&)> minerName;        // the public name behind a script, empty without one
    // The address book of the wallet: the name the user gave to a script, and the window that adds or edits a contact.
    std::function<QString(const QString&)> contactName;std::function<void(const QString& address,const QString& suggestedName)> onContact;
    // A name was given, changed or removed in the address book: everything that names a miner says it at once.
    void contactsChanged(){
        refreshMinerCells();refreshAges();if(!queryScript_.isEmpty()&&!queryLabel_.isEmpty()){queryLabel_=shortMiner(queryScript_);queryChip_->setText(onButton(queryLabel_)+QStringLiteral("  ✕"));}
        if(stack_->currentIndex()==MinersPage||stack_->currentIndex()==ChartsPage)fillPage();
    }
    std::function<void(int offset,BlockExplorerServices::Reply)> readWork;   // a page of 100 tickets, the ones in progress first, as tab 02 reads them; without it, the node's own list
    std::function<qint64()> clock;                          // milliseconds that never go back; without it, those of the system
    std::function<qint64()> wall;                           // the hour of the computer, in seconds; without it, that of the system
    // The whole list of the tickets in progress, merged, in one reading. held: the number of the list shown here, 0 for none. false: not possible now, readWork is used instead.
    std::function<bool(int most,qint64 held,std::function<bool()> heard,BlockExplorerServices::Reply done)> readWorkList;
    // The node of this computer gave a sign of life, or stopped giving any. A short pause is not said.
    void nodeAnswered(){nodeStarting_=false;nodeSeenAt_=today();nodeSeenMs_=ms();if(std::exchange(nodeQuiet_,false))refreshAges();}
    // What the link with the node says. A node that says it is starting is not a silent one.
    void nodeLink(wallet::CoreLinkState state){
        if(state==wallet::CoreLinkState::Ready)return;const bool starting=state==wallet::CoreLinkState::Starting||state==wallet::CoreLinkState::WarmingUp;
        if(std::exchange(nodeStarting_,starting)!=starting&&nodeQuiet_)refreshAges();nodeQuiet();
    }
    void nodeQuiet(){if(nodeQuiet_)return;nodeQuiet_=true;if(nodeSeenAt_>0)QTimer::singleShot(NodeSilentMs+200,this,[this]{refreshAges();});}
    std::function<QString(QString suggested)> askFile;       // where a file goes; without it, the window of the system
    struct PublicRecords { QHash<quint64,double> merits;QDateTime readAt;QString source;QHash<quint64,QString> starts; };  // gap to the best merit known and to its lower prime, when Horizon read the list and where
    std::function<PublicRecords()> worldRecords;              // called on a worker thread
    rewards::RewardStore::Ticket ticketRewards(const QString& number)const{return rewardStore_&&!rw_.astray?rewardStore_->ticket(number):rewards::RewardStore::Ticket{};}
    // The rosettes these tickets found and are not paid yet, read from this node's own file beside the interface. done
    // is called once, later, and only when the file could be read. One reading at a time: on a slow disk they would
    // pile up, so a request made during a reading is left unanswered and its view asks again. When what is already paid
    // cannot be read, nothing is answered either and the reason is kept in pgn_waiting_rosettes_problem.
    std::shared_ptr<std::atomic_bool> waitingReading_{std::make_shared<std::atomic_bool>(false)};
    void readWaitingRosettes(const QString& file,const QJsonArray& leases,std::function<void(QHash<QString,QList<int>>)> done){
        if(file.isEmpty()||!rewardStore_||rw_.astray||!done)return;
        if(waitingReading_->exchange(true))return;
        const auto reading=waitingReading_;bool paidRead=true;
        const auto kept=rewardStore_->file();const auto inMemory=kept.isEmpty()?waitingTickets(*rewardStore_,leases,&paidRead):QVector<rewards::WaitingTicket>{};
        if(!paidRead)setProperty("pgn_waiting_rosettes_problem","The rosettes already paid could not be read");
        if(kept.isEmpty()&&(inMemory.isEmpty()||!paidRead)){reading->store(false);return;}
        QThreadPool::globalInstance()->start([file,kept,inMemory,leases,reading,genesis=rw_.genesis.isEmpty()?keptGenesis_:rw_.genesis,done=std::move(done),guard=QPointer<BlockExplorerView>(this)]{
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
    // Tab 02 shows the Gold merits read here: once it is opened, the read runs even while this view is hidden.
    // Social's Record ranges; nothing before the blocks are read.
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
        if(!done)return;if(!rewardStore_){done({},{},false);return;}if(rw_.astray){done({},{},true);return;}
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
    // The career of a miner, read beside the interface; nothing while the rewards of the chain are not all read.
    void readMinerCareer(const QString& id,const QStringList& scripts,std::function<void(std::optional<social::MinerCareer>)> done){
        if(!done)return;if(!rewardStore_||rw_.astray||!unread().isEmpty()){done({});return;}
        beside<std::optional<social::MinerCareer>>([id,scripts](const rewards::RewardStore& store){return store.career(id,scripts);},std::move(done));
    }
    // The Golds of the chain above a height, the same way.
    void readChainGolds(int above,std::function<void(std::optional<social::MinedGolds>)> done){
        if(!done)return;if(!rewardStore_||rw_.astray||!unread().isEmpty()){done({});return;}
        beside<std::optional<social::MinedGolds>>([above](const rewards::RewardStore& store){return store.golds(above);},std::move(done));
    }
    void wantRewards(){rewardsWanted_=true;startRewards();}
    // At opening, before the node of this computer answers (Alex, 24 Dec 2026): the rewards, the list of blocks and the newest
    // block as they were before closing, read once beside the interface. genesis: the chain this Horizon is installed for.
    void openKept(const QString& genesis){
        if(genesis.size()!=64||!rewardsAvailable()||services_.rewardsDirectory.isEmpty()||!keptGenesis_.isEmpty())return;keptGenesis_=genesis;
        QThreadPool::globalInstance()->start([genesis,folder=services_.rewardsDirectory,guard=QPointer<BlockExplorerView>(this)]{
            const auto kept=std::make_shared<Kept>();auto store=std::make_unique<rewards::RewardStore>();
            if(store->openKept(folder,genesis))if(const auto last=store->last()){auto ledger=std::make_unique<rewards::Ledger>(rewards::Policy{});
                if(ledger->restore(last->ledger)&&ledger->height()==last->height&&ledger->hash()==last->hash){kept->store=std::move(store);kept->ledger=std::move(ledger);}}
            kept->page=KeptExplorer::read(folder,genesis);
            if(auto* app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[guard,kept]{if(guard)guard->showKept(*kept);},Qt::QueuedConnection);});
    }
    ~BlockExplorerView()override{if(keepTimer_.isActive()&&keepsPage())keptNow().write(services_.rewardsDirectory,snapshot_.value("genesis").toString());}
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
        auto* bar=new QHBoxLayout;bar->setSpacing(8);back_=new QPushButton("‹");back_->setObjectName("pgn-explorer-back");back_->setToolTip("Back to where you were (Alt+Left)");back_->setAccessibleName("Back");back_->setEnabled(false);
        search_=new QLineEdit;search_->setObjectName("pgn-explorer-search");search_->setClearButtonEnabled(true);search_->setAccessibleName("Search the chain");search_->setToolTip("Press / or Ctrl+K from anywhere in the explorer");
        search_->setPlaceholderText(services_.call?"Search a block, a ticket, a miner, a block hash or a transaction":"Search a block height, block hash or transaction ID");
        auto* find=new QPushButton("Search");find->setObjectName("pgn-explorer-find");find->setProperty("pgn_primary",true);
        auto* latest=new QPushButton("Latest");latest->setObjectName("pgn-explorer-latest");latest->setToolTip("Open the newest block");new LoadingOutline(latest,[this]{return loadingStep();});
        bar->addWidget(back_);bar->addWidget(search_,1);bar->addWidget(find);bar->addWidget(latest);bar->addSpacing(6);
        auto* modes=new QButtonGroup(this);modes->setExclusive(true);
        const auto mode=[&](const char* text,const char* name,const char* tip,Page page){auto* chip=new ChartChip(text);chip->setObjectName(name);chip->setToolTip(tip);modes->addButton(chip);bar->addWidget(chip);connect(chip,&QPushButton::clicked,this,[this,page]{openMode(page);});return chip;};
        blocksMode_=mode("Blocks","pgn-explorer-mode-blocks","Every block: who found it, what it paid, inscribed and settled",BlocksPage);rewardsMode_=mode("Rewards","pgn-explorer-mode-rewards","Every coin the chain paid, ticket by ticket: Gold, rosettes and audit pay",RewardsPage);
        minersMode_=mode("Miners","pgn-explorer-mode-miners","The share of each miner in the Golds",MinersPage);recordsMode_=mode("Records","pgn-explorer-mode-records","The best merits of the chain, beside the best merits known for the same gap lengths",RecordsPage);chartsMode_=mode("Charts","pgn-explorer-mode-charts","Merit, pace, power, rosettes and coins over time",ChartsPage);blocksMode_->setChecked(true);
        words_=new ExplorerWordsPanel(this);wordsChip_=new ChartChip("?");wordsChip_->setObjectName("pgn-explorer-words-open");wordsChip_->setToolTip("What the words mean: merit, rosette, range, audit… (F1)");wordsChip_->setAccessibleName("What the words mean");bar->addWidget(wordsChip_);connect(wordsChip_,&QPushButton::clicked,this,[this](bool on){if(on)openWords();else words_->shut();});words_->onClose=[this]{wordsChip_->setChecked(false);wordsChip_->setFocus(Qt::OtherFocusReason);};
        box->addLayout(bar);
        // Chain facts, on the wallet's cards.
        auto* facts=new QHBoxLayout;facts->setSpacing(10);
        const auto metric=[facts](const QString& caption,const char* name,const QString& tip,QLabel** secondary,std::function<void()> lead,QLabel** head=nullptr,QFrame** frame=nullptr){
            auto* panel=new ExplorerFact;if(lead)panel->lead(std::move(lead));panel->setToolTip(tip);auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(14,8,14,9);layout->setSpacing(1);
            auto* title=new ExplorerLine(caption);title->setStyleSheet(WalletCaptionStyle());if(head)*head=title;auto* value=new ExplorerLine("—",true);value->setObjectName(name);value->setStyleSheet("font:600 20px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;");
            layout->addWidget(title);layout->addWidget(value);auto* note=new ExplorerLine;note->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");layout->addWidget(note);if(secondary)*secondary=note;
            facts->addWidget(panel,1);if(frame)*frame=panel;return value;};
        tipHeight_=metric("LATEST BLOCK","pgn-explorer-tip-height","The newest block of the verified chain. Click to open it.",&tipAge_,[this]{openLatest();},&tipCaption_);tipAge_->setObjectName("pgn-explorer-tip-age");tipCard_=static_cast<ExplorerFact*>(tipHeight_->parentWidget());
        goldHeight_=metric("GOLD BLOCKS","pgn-explorer-gold-height","Blocks won by a Gold prime gap. Click to see the time between them.",&goldPace_,[this]{openChart(int(Metric::Pace));});
        chainHeight_=metric("COORDINATION BLOCKS","pgn-explorer-coordination-blocks","Blocks that carry tickets and audits without a Gold",nullptr,{},nullptr,&coordinationCard_);coordinationCard_->hide();
        minted_=metric("COINS ISSUED","pgn-explorer-issued","Every coin the chain has created so far. Click to see what each block paid.",&mintedNote_,[this]{openChart(int(Metric::Coins));});
        rosettePot_=metric("ROSETTE POT","pgn-explorer-rosette-pot","Coins set aside by the Gold blocks to pay rosettes, and not paid yet.\nThe next Gold blocks pay the audited rosettes from it. 0: everything set aside so far is paid.\nClick to see the rosettes that wait.",&rosetteNote_,[this]{openInscribed();});
        {QLabel* note{};auditPot_=metric("AUDIT POT","pgn-explorer-audit-pot","Coins set aside for the weekly audit pay. Click to see the audit pay already received.",&note,[this]{openMode(RewardsPage);if(auto* chip=findChild<QPushButton*>("pgn-explorer-rewards-kind-audit-pay"))chip->click();});explorerLine(note,"for the weekly audit pay","paid every week");}
        box->addLayout(facts);
        status_=new QLabel("Waiting for the verified native chain");status_->setObjectName("pgn-explorer-status");status_->setStyleSheet("font:12px 'Segoe UI';color:#6f9296;");status_->setWordWrap(false);status_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        summary_=new QLabel;summary_->setObjectName("pgn-explorer-summary");summary_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");summary_->hide();
        stack_=new QStackedWidget(this);stack_->setObjectName("pgn-explorer-pages");box->addWidget(stack_,1);
        // Blocks: the live list, and the selected block beside it.
        body_=new QSplitter(Qt::Horizontal,stack_);body_->setChildrenCollapsible(false);body_->setHandleWidth(12);stack_->addWidget(body_);
        auto* listPage=new QWidget(body_);side_=new QStackedWidget(body_);listPage->setMinimumWidth(360);auto* listBox=new QVBoxLayout(listPage);listBox->setContentsMargins(0,0,0,0);listBox->setSpacing(6);
        blocks_=new ExplorerTable("pgn-native-network-blocks",{"Block","Age","Found by","Rosettes paid","Txs","Block hash","Gap · merit"},34);blocks_->setColumnHidden(5,true);blocks_->setIconSize(QSize(18,21));blocks_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);blocks_->alignRight({4,6});blocks_->setEmptyText("Waiting for the verified chain…");
        {auto* head=blocks_->horizontalHeader();head->setSectionResizeMode(QHeaderView::Interactive);head->setSectionResizeMode(2,QHeaderView::Stretch);head->moveSection(6,3);int c=0;for(const int w:{84,92,0,150,60,0,112}){if(w)blocks_->setColumnWidth(c,w);++c;}}
        blocks_->horizontalHeaderItem(4)->setToolTip("Transactions in the block");blocks_->setItemDelegateForColumn(3,new RosetteCountDelegate(blocks_));blocks_->viewport()->installEventFilter(this);
        nextBlock_=new ExplorerNextBlock;listBox->addWidget(nextBlock_);connect(nextBlock_,&QPushButton::clicked,this,[this]{if(!liveOpen())leave();openLive();});connect(blocks_->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int at){if(at!=0)return;noteSeen();if(std::exchange(listHeld_,false)){fillTip_=-1;fillLivePage(tip_);}});
        {followed_=QSettings().value(followedKey()).toStringList();auto* line=new QHBoxLayout;line->setSpacing(6);auto* group=new QButtonGroup(this);group->setExclusive(true);
            const auto scope=[&](const QString& text,const char* name,const QString& tip,Scope which){auto* chip=new ChartChip(text);chip->setObjectName(name);chip->setToolTip(tip);group->addButton(chip);line->addWidget(chip);connect(chip,&QPushButton::clicked,this,[this,which]{if(scope_!=which||which==Scope::Followed)setScope(which);});return chip;};
            everyone_=scope("All blocks","pgn-explorer-scope-all","Every block of the chain",Scope::Everyone);mineOnly_=scope("Mine","pgn-explorer-scope-mine","The Golds of the address this Horizon mines with",Scope::Mine);followedOnly_=scope("★ Followed","pgn-explorer-scope-followed","The Golds of the miners you follow",Scope::Followed);everyone_->setChecked(true);line->addStretch(1);toDate_=new ChartChip("Go to a date…",false);toDate_->setObjectName("pgn-explorer-to-date");toDate_->setToolTip("Open the first block of a day. A date typed in the search works too: 2026-12-20, 20 Dec, yesterday.");line->addWidget(toDate_);connect(toDate_,&QPushButton::clicked,this,[this]{chooseDay(toDate_);});listBox->addLayout(line);}
        listBox->addWidget(blocks_,1);
        // Alex 20 Dec 2026: paged like tab 02 (same TablePager, page total on the left), never "Newer / Older".
        // The two buttons stay as hidden steps: the next page starts right below the last block shown.
        newer_=new QPushButton("← Newer",this);older_=new QPushButton("Older →",this);older_->setObjectName("pgn-explorer-older");newer_->setObjectName("pgn-explorer-newer");newer_->hide();older_->hide();
        auto* paging=new QGridLayout;paging->setContentsMargins(0,0,0,0);paging->setHorizontalSpacing(10);paging->setColumnStretch(0,1);paging->setColumnStretch(2,1);
        blockPageTotal_=new QLabel;blockPageTotal_->setObjectName("pgn-explorer-page-total");blockPageTotal_->setStyleSheet("color:#7fa9ad;font:12px 'Segoe UI';");paging->addWidget(blockPageTotal_,0,0);
        blockPager_=new TablePager;blockPager_->setObjectName("pgn-explorer-pager");paging->addWidget(blockPager_,0,1);
        blockPager_->onPage=[this](int wanted){
            if(scope_!=Scope::Everyone){ownedPage_=std::clamp(wanted,0,std::max(0,(ownedTotal_-1)/BlockPageRows));listOwned();return;}
            const int tip=snapshot_.value("height").toInt(-1);if(tip<0)return;if(wanted<=0){page(-1);return;}const int current=pageOf(pageTop_,tip);
            if(wanted==current+1&&older_->isEnabled())older_->click();else if(wanted==current-1&&newer_->isEnabled())newer_->click();
            else page(std::max(0,tip-wanted*BlockPageRows));};
        listBox->addLayout(paging);
        auto* detailPage=new QFrame(side_);detailPage->setObjectName("pgn-explorer-detail");auto* detailBox=new QVBoxLayout(detailPage);detailBox->setContentsMargins(0,0,0,0);detailBox->setSpacing(8);
        auto* detailBar=new QHBoxLayout;detailBar->setSpacing(8);detailIcon_=new QLabel;detailIcon_->hide();
        detailTitle_=new QLabel("Reading the chain…");detailTitle_->setObjectName("pgn-explorer-detail-title");detailTitle_->setStyleSheet("font:600 22px 'Segoe UI';color:#e8fffb;");
        detailSubtitle_=new ExplorerLine;detailSubtitle_->setObjectName("pgn-explorer-detail-subtitle");detailSubtitle_->setStyleSheet("font:13px 'Segoe UI';color:#9fc4c4;");
        previous_=new QPushButton("‹");next_=new QPushButton("›");copy_=new QPushButton("Share  ▾");openBlock_=new QPushButton("Open its block");previous_->setObjectName("pgn-explorer-previous-block");next_->setObjectName("pgn-explorer-next-block");copy_->setObjectName("pgn-explorer-copy");openBlock_->setObjectName("pgn-explorer-open-block");openBlock_->hide();
        previous_->setToolTip("Previous block");previous_->setAccessibleName("Previous block");next_->setToolTip("Next block");next_->setAccessibleName("Next block");previous_->setEnabled(false);next_->setEnabled(false);copy_->setEnabled(false);previous_->hide();next_->hide();copy_->setToolTip("Copy this as text, as a picture or as data");
        detailBar->addWidget(detailIcon_);detailBar->addWidget(detailTitle_);detailBar->addWidget(previous_);detailBar->addWidget(next_);detailBar->addWidget(detailSubtitle_,1);detailBar->addWidget(openBlock_);detailBar->addWidget(copy_);detailBox->addLayout(detailBar);
        detailStory_=new QLabel;detailStory_->setObjectName("pgn-explorer-story");detailStory_->setStyleSheet("font:14px 'Segoe UI';color:#e8fffb;");detailStory_->setWordWrap(true);linkLabel(detailStory_);detailStory_->hide();detailBox->addWidget(detailStory_);
        // Its Gold, then one tile per part of the block.
        goldPanel_=new QFrame;goldPanel_->setObjectName("pgn-explorer-gold");goldPanel_->hide();{auto* gold=new QHBoxLayout(goldPanel_);gold->setContentsMargins(14,8,14,8);gold->setSpacing(20);auto* merit=new QVBoxLayout;merit->setSpacing(0);auto* caption=new QLabel("GOLD MERIT");caption->setStyleSheet(WalletCaptionStyle());
            goldMerit_=new QLabel("—");goldMerit_->setObjectName("pgn-explorer-gold-merit");goldMerit_->setStyleSheet("font:600 28px 'Cascadia Mono','Consolas',monospace;color:#ffd700;");goldGap_=new QLabel;goldGap_->setObjectName("pgn-explorer-gold-gap");goldGap_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");
            for(auto* line:{caption,goldMerit_,goldGap_})merit->addWidget(line);gold->addLayout(merit);goldFacts_=new QLabel;goldFacts_->setObjectName("pgn-explorer-gold-facts");linkLabel(goldFacts_);gold->addWidget(goldFacts_);gold->addWidget(scale_=new MeritScale,1);}detailBox->addWidget(goldPanel_);
        tilesRow_=new QWidget;auto* tiles=new QHBoxLayout(tilesRow_);tiles->setContentsMargins(0,0,0,0);tiles->setSpacing(8);for(int i=0;i<5;++i){auto* tile=new ExplorerTile;tile->hide();tiles->addWidget(tile,i==1?23:20);tiles_.append(tile);connect(tile,&QPushButton::clicked,this,[this,tile]{details_->setCurrentIndex(tile->page());markTiles();});}detailBox->addWidget(tilesRow_);
        absent_=new QLabel("Every block opens here as soon as your node answers:\nwho found its Gold and how rare it is, who was paid, and its life replayed step by step.");absent_->setObjectName("pgn-explorer-absent");absent_->setAlignment(Qt::AlignCenter);absent_->setWordWrap(true);absent_->setStyleSheet("QLabel#pgn-explorer-absent{background:#061b22;border:1px solid #17434d;border-radius:8px;padding:24px;font:14px 'Segoe UI';color:#9fc4c4;}");absent_->hide();detailBox->addWidget(absent_,1);
        auto* details=details_=new QTabWidget(detailPage);details->setObjectName("pgn-explorer-detail-tabs");details->tabBar()->hide();connect(details,&QTabWidget::currentChanged,this,[this]{markTiles();arrangePaid();});overview_=new QTreeWidget;overview_->setObjectName("pgn-explorer-overview");overview_->setHeaderLabels({"Block field","Value"});overview_->setColumnWidth(0,190);overview_->setRootIsDecorated(false);overview_->setAlternatingRowColors(true);details->addTab(overview_,"Overview");
        auto* txPage=new QWidget(tabPages(details));auto* txBox=new QVBoxLayout(txPage);txBox->setContentsMargins(0,0,0,0);auto* pager=new QHBoxLayout;detailPageLabel_=new QLabel;detailPageLabel_->setObjectName("pgn-explorer-detail-page-label");detailPrevious_=new QPushButton("Previous page");detailPrevious_->setObjectName("pgn-explorer-detail-page-previous");detailNext_=new QPushButton("Next page");detailNext_->setObjectName("pgn-explorer-detail-page-next");detailPrevious_->setEnabled(false);detailNext_->setEnabled(false);pager->addWidget(detailPageLabel_,1);pager->addWidget(detailPrevious_);pager->addWidget(detailNext_);txBox->addLayout(pager);
        connect(detailPrevious_,&QPushButton::clicked,this,[this]{turnDetailPage(-1);});connect(detailNext_,&QPushButton::clicked,this,[this]{turnDetailPage(1);});
        transactions_=new QTableWidget(0,4);transactions_->setObjectName("pgn-explorer-transactions");transactions_->setHorizontalHeaderLabels({"Index","Transaction ID","Bytes","Output · "+(unit_.isEmpty()?QString("—"):unit_)});transactions_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);transactions_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::ResizeToContents);transactions_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);transactions_->horizontalHeader()->setSectionResizeMode(3,QHeaderView::ResizeToContents);transactions_->verticalHeader()->hide();transactions_->setEditTriggers(QAbstractItemView::NoEditTriggers);transactions_->setShowGrid(false);transactions_->setSelectionBehavior(QAbstractItemView::SelectRows);
        outputs_=new QTreeWidget;outputs_->setObjectName("pgn-explorer-outputs");outputs_->setHeaderLabels({"Inputs and outputs","Value","To"});outputs_->setColumnWidth(0,170);outputs_->setColumnWidth(1,230);outputs_->setAlternatingRowColors(true);txBox->addWidget(transactions_,1);txBox->addWidget(outputs_,2);details->addTab(txPage,"Transactions");
        const auto rewardTable=[this](const char* name){auto* table=new ExplorerTable(name,{"Block","Local time","Reward","Ticket","Miner","Gap","Merit","Amount · "+(unit_.isEmpty()?QString("—"):unit_)});
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);table->horizontalHeader()->setSectionResizeMode(4,QHeaderView::Stretch);{int c=0;for(const int w:{70,110,215,110,0,70,80,140}){if(w)table->setColumnWidth(c,w);++c;}}for(const int c:{0,5,6,7})table->horizontalHeaderItem(c)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);return table;};
        const auto note=[this](const char* name){auto* line=new QLabel;line->setObjectName(name);line->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");line->setWordWrap(true);linkLabel(line);return line;};
        const auto part=[&](QLabel* above,QWidget* below,const char* name){auto* page=new QWidget(tabPages(details));auto* column=new QVBoxLayout(page);column->setContentsMargins(0,0,0,0);column->setSpacing(6);if(above)column->addWidget(above);column->addWidget(below,1);details->addTab(page,name);return column;};
        const auto coins="Received · "+(unit_.isEmpty()?QString("—"):unit_);const auto widths=[](ExplorerTable* table,std::initializer_list<int> all){int c=0;for(const int w:all){if(w)table->setColumnWidth(c,w);else table->horizontalHeader()->setSectionResizeMode(c,QHeaderView::Stretch);++c;}};
        // Paid here: one line per miner, or every coin.
        payees_=new ExplorerTable("pgn-explorer-payees",{"Miner","Gold","Rosettes","Audit pay",coins});payees_->alignRight({3,4});payees_->setItemDelegateForColumn(2,new RosetteCountDelegate(payees_));widths(payees_,{0,84,170,100,170});
        blockRewards_=rewardTable("pgn-explorer-block-rewards");blockRewards_->setColumnHidden(0,true);blockRewards_->setColumnHidden(1,true);paidStack_=new QStackedWidget;paidStack_->addWidget(payees_);paidStack_->addWidget(blockRewards_);
        byMiner_=new ChartChip("By miner");byMiner_->setObjectName("pgn-explorer-paid-by-miner");everyCoin_=new ChartChip("Every coin");everyCoin_->setObjectName("pgn-explorer-paid-every-coin");blockLife_=new ChartChip("Life of the block");blockLife_->setObjectName("pgn-explorer-paid-life");blockLife_->setToolTip("The tickets, the audits, the Gold and the payments of this block, played one after the other");blockLife_->hide();byMiner_->setChecked(true);auto* paidModes=new QButtonGroup(this);paidModes->setExclusive(true);paidModes->addButton(byMiner_,0);paidModes->addButton(everyCoin_,1);paidModes->addButton(blockLife_,2);connect(paidModes,&QButtonGroup::idClicked,this,[this](int part){if(part<2)paidStack_->setCurrentIndex(part);else lifeUnseen_=true;arrangePaid();playLife();});
        blockRewardsNote_=note("pgn-explorer-block-rewards-note");{auto* column=part(nullptr,paidStack_,"Paid");auto* line=new QHBoxLayout;line->setSpacing(6);line->addWidget(byMiner_);line->addWidget(everyCoin_);line->addWidget(blockLife_);line->addSpacing(6);line->addWidget(blockRewardsNote_,1);column->insertLayout(0,line);paidPage_=column->parentWidget();
            // Under the miners paid: the life of this block, played from its own data.
            lifeBox_=new QWidget;auto* below=new QVBoxLayout(lifeBox_);below->setContentsMargins(0,2,0,0);below->setSpacing(6);auto* head=new QHBoxLayout;head->setSpacing(10);auto* caption=new QLabel("THE LIFE OF THIS BLOCK");caption->setStyleSheet(WalletCaptionStyle());auto* honest=new ExplorerLine("Replay of its real data. The order inside a block is not recorded.");honest->setStyleSheet("font:12px 'Segoe UI';color:#6f9296;");
            auto* again=new ChartChip("Replay",false);again->setObjectName("pgn-explorer-replay");again->setToolTip("Play the life of this block again");
            photo_=new ChartChip("Just before",true);photo_->setObjectName("pgn-explorer-photo");photo_->setToolTip("The tickets in progress the last time this Horizon looked before this block arrived. Kept until Horizon closes.");photo_->hide();
            connect(again,&QPushButton::clicked,this,[this]{if(photo_->isChecked())photo_->click();life_->replay();});connect(photo_,&QPushButton::toggled,this,[this](bool on){const auto kept=photos_.constFind(shownAfter_);if(on&&kept!=photos_.cend())life_->present(*kept,false);else life_->present(shownLife_,false);});
            head->addWidget(caption);head->addWidget(honest,1);head->addWidget(photo_);head->addWidget(again);below->addLayout(head);life_=new BlockLifeView;life_->installEventFilter(this);below->addWidget(life_,1);lifeBox_->hide();column->addWidget(lifeBox_,3);}
        inscribed_=new ExplorerTable("pgn-explorer-inscribed",{"Rosette","Ticket","Miner","Gap","Merit","Paid · "+(unit_.isEmpty()?QString("—"):unit_)});inscribed_->alignRight({3,4,5});widths(inscribed_,{230,110,0,70,80,130});inscribedNote_=note("pgn-explorer-inscribed-note");part(inscribedNote_,inscribed_,"Inscribed");
        settled_=new ExplorerTable("pgn-explorer-settled",{"Ticket","Range start","Miner","First audit","Second audit","Golds","Rosettes paid so far"});settled_->setItemDelegateForColumn(6,new RosetteCountDelegate(settled_));widths(settled_,{100,110,0,0,0,62,150});settledNote_=note("pgn-explorer-settled-note");part(settledNote_,settled_,"Tickets");
        detailBox->addWidget(details,1);details->installEventFilter(this);
        // The block being built, in the place of the block chosen.
        auto* livePage=new QWidget(side_);auto* liveBox=new QVBoxLayout(livePage);liveBox->setContentsMargins(0,0,0,0);liveBox->setSpacing(8);auto* liveBar=new QHBoxLayout;liveBar->setSpacing(12);liveTitle_=new QLabel("Next block");liveTitle_->setObjectName("pgn-explorer-live-title");liveTitle_->setStyleSheet("font:600 22px 'Segoe UI';color:#e8fffb;");liveTitle_->setFixedHeight(34);
        liveAge_=new ExplorerLine;liveAge_->setObjectName("pgn-explorer-live-age");liveAge_->setStyleSheet("font:13px 'Segoe UI';color:#69efc5;");liveBar->addWidget(liveTitle_);liveBar->addWidget(liveAge_,1);liveBox->addLayout(liveBar);
        liveStory_=new QLabel;liveStory_->setObjectName("pgn-explorer-live-story");liveStory_->setWordWrap(true);liveBox->addWidget(liveStory_);
        live_=new BlockLifeView;live_->setObjectName("pgn-explorer-live-scene");liveBox->addWidget(live_,3);
        heard_=new ExplorerTable("pgn-explorer-live-facts",{"Seen at","What your node reported","Miner"});widths(heard_,{84,0,190});heard_->setEmptyText("Nothing new since you opened this page.\nA range handed in, an audit done or a Gold appears here as soon as your node reports it.");liveBox->addWidget(heard_,2);
        for(auto* scene:{life_,live_}){scene->name=[this](const QString& script){return shortMiner(script);};scene->money=[this](qint64 coins){return money(coins);};scene->exact=[this](qint64 coins){return exactly(coins);};scene->onLink=[this](const QString& to){follow(to);};}live_->setEmptyText("Waiting for the verified chain…");
        steady_.start();keepTimer_.setSingleShot(true);keepTimer_.setInterval(3000);connect(&keepTimer_,&QTimer::timeout,this,[this]{keepPage();});namesTimer_.setSingleShot(true);namesTimer_.setInterval(100);connect(&namesTimer_,&QTimer::timeout,this,[this]{refreshMinerCells();});
        workTimer_.setInterval(WorkPollMs);connect(&workTimer_,&QTimer::timeout,this,[this]{askWork();});ageTimer_.setInterval(10000);connect(&ageTimer_,&QTimer::timeout,this,[this]{refreshAges();});
        side_->addWidget(detailPage);side_->addWidget(livePage);body_->setStretchFactor(0,2);body_->setStretchFactor(1,3);
        // Rewards: every coin paid, ticket by ticket.
        auto* rewardsPage=new QWidget(stack_);rewardsPage->setObjectName("pgn-explorer-rewards-page");auto* rewardsBox=new QVBoxLayout(rewardsPage);rewardsBox->setContentsMargins(0,0,0,0);rewardsBox->setSpacing(8);
        auto* filters=new QHBoxLayout;filters->setSpacing(6);allMiners_=new ChartChip("All miners");allMiners_->setObjectName("pgn-explorer-rewards-all");myMiner_=new ChartChip("My miner");myMiner_->setObjectName("pgn-explorer-rewards-mine");
        myMiner_->setToolTip("Only what you received, whichever of your computers mined it");allMiners_->setChecked(true);
        filters->addWidget(allMiners_);filters->addWidget(myMiner_);
        queryChip_=new ChartChip({},false);queryChip_->setObjectName("pgn-explorer-rewards-query");queryChip_->setToolTip("Clear this filter");queryChip_->hide();filters->addWidget(queryChip_);filters->addSpacing(16);
        auto* kinds=new QButtonGroup(this);kinds->setExclusive(true);
        for(const auto& [label,kind,filtered]:{std::tuple{"All rewards",rewards::Kind::Gold,false},std::tuple{"Gold",rewards::Kind::Gold,true},std::tuple{"Rosettes",rewards::Kind::Silver,true},std::tuple{"Audit pay",rewards::Kind::Audit,true}}){
            auto* chip=new ChartChip(label);chip->setObjectName(QString("pgn-explorer-rewards-kind-%1").arg(QString(label).toLower().replace(' ','-')));kinds->addButton(chip);filters->addWidget(chip);if(!filtered)chip->setChecked(true);
            connect(chip,&QPushButton::clicked,this,[this,kind,filtered]{kindFilter_=kind;kindFiltered_=filtered;rewardPage_=0;fillRewards();});}
        filters->addStretch();rewardsBox->addLayout(filters);
        subject_=new QFrame;subject_->setObjectName("pgn-explorer-subject");subject_->hide();{auto* column=new QVBoxLayout(subject_);column->setContentsMargins(0,2,0,2);column->setSpacing(8);auto* line=new QHBoxLayout;line->setSpacing(10);subjectTitle_=new QLabel;subjectTitle_->setObjectName("pgn-explorer-subject-title");linkLabel(subjectTitle_);subjectTitle_->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Preferred);
            subjectCopy_=new ChartChip("Copy address",false);subjectCopy_->setObjectName("pgn-explorer-subject-copy");line->addWidget(subjectTitle_);follow_=new ChartChip("☆ Follow",false);follow_->setObjectName("pgn-explorer-follow");connect(follow_,&QPushButton::clicked,this,[this]{const auto who=subjectScript();setFollowed(who,!isFollowed(who));});line->addWidget(follow_);
            contact_=new ChartChip("Add to contacts",false);contact_->setObjectName("pgn-explorer-contact");contact_->setToolTip("Give this miner a name of your own in the address book of the wallet");connect(contact_,&QPushButton::clicked,this,[this]{if(onContact)onContact(subjectAddress_,publicName(subjectScript()));});line->addWidget(contact_);line->addWidget(subjectCopy_);line->addStretch();column->addLayout(line);auto* row=new QHBoxLayout;row->setSpacing(8);for(int i=0;i<7;++i){auto* tile=new ExplorerTile;tile->hide();row->addWidget(tile,1);subjectTiles_.append(tile);}column->addLayout(row);}
        rewardsBox->addWidget(subject_);connect(subjectCopy_,&QPushButton::clicked,this,[this]{copyText(subjectCopy_,subjectAddress_);});
        rewardsSummary_=new QLabel;rewardsSummary_->setObjectName("pgn-explorer-rewards-summary");rewardsSummary_->setTextFormat(Qt::RichText);rewardsSummary_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);rewardsSummary_->setStyleSheet("font:13px 'Segoe UI';color:#9fc4c4;");rewardsBox->addWidget(rewardsSummary_);
        rewards_=rewardTable("pgn-explorer-rewards");rewardsBox->addWidget(rewards_,1);
        const auto pagerLine=[](QVBoxLayout* into,const char* name){auto* pager=new TablePager;pager->setObjectName(name);pager->hide();into->addWidget(pager);return pager;};rewardsPager_=pagerLine(rewardsBox,"pgn-explorer-rewards-pager");rewardsPager_->onPage=[this](int page){rewardPage_=page;fillRewards();};
        rewardsProgress_=new QLabel;rewardsProgress_->setObjectName("pgn-explorer-rewards-progress");rewardsProgress_->setStyleSheet("font:12px 'Segoe UI';color:#6f9296;");rewardsProgress_->setWordWrap(true);rewardsBox->addWidget(rewardsProgress_);
        stack_->addWidget(rewardsPage);
        miners_=new ExplorerTable("pgn-explorer-miners",{"#","Miner","Last 100 Golds","Last 1,000 Golds","All Golds","Rosettes",coins,"Last Gold"});miners_->alignRight({0,4,5,6,7});for(const int c:{2,3})miners_->setItemDelegateForColumn(c,new ExplorerShareDelegate(miners_));widths(miners_,{44,0,210,210,90,90,170,110});
        auto* minersPage=new QWidget(stack_);auto* minersBox=new QVBoxLayout(minersPage);minersBox->setContentsMargins(0,0,0,0);minersBox->setSpacing(8);minersBox->addWidget(miners_,3);{auto* line=new QHBoxLayout;line->setSpacing(8);auto* caption=new QLabel("COMPARE");caption->setStyleSheet(WalletCaptionStyle());line->addWidget(caption);
            for(int s=0;s<2;++s){auto* chip=duelists_[s]=new ChartChip("—",false);chip->setObjectName(s?"pgn-explorer-duel-second":"pgn-explorer-duel-first");chip->setToolTip("Choose the miner of this side. A right click on any miner offers it too.");chip->setStyleSheet(chip->styleSheet()+QString("QPushButton{color:%1;}").arg(MinerDuel::ink(s).name()));if(s){auto* against=new QLabel("with");against->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");line->addWidget(against);}line->addWidget(chip);connect(chip,&QPushButton::clicked,this,[this,s]{chooseDuelist(s);});}
            line->addStretch();minersBox->addLayout(line);}duel_=new MinerDuel;minersBox->addWidget(duel_,2);stack_->addWidget(minersPage);
        auto* recordsPage=new QWidget(stack_);auto* recordsBox=new QVBoxLayout(recordsPage);recordsBox->setContentsMargins(0,0,0,0);recordsBox->setSpacing(8);records_=new ExplorerTable("pgn-explorer-records",{"#","Merit","Gap","Best for this length","Of the best","Miner","Ticket","Block","Local time","Chain record"});records_->alignRight({0,2,3,4,7});widths(records_,{52,96,70,106,140,0,110,70,136,118});
        {auto* line=new QHBoxLayout;line->setSpacing(6);auto* group=new QButtonGroup(this);for(const auto& [text,days]:{std::pair{"All time",0},std::pair{"30 days",30},std::pair{"7 days",7},std::pair{"24 hours",1}}){auto* chip=new ChartChip(text);chip->setObjectName(QString("pgn-explorer-records-%1").arg(days));chip->setChecked(!days);chip->setProperty("days",days);group->addButton(chip);line->addWidget(chip);recordPeriods_.append(chip);connect(chip,&QPushButton::clicked,this,[this,days]{recordSpan_=qint64(days)*86400;recordPage_=0;fillPage();});}line->addStretch();recordsBox->addLayout(line);
            auto* tiles=new QHBoxLayout;tiles->setSpacing(8);for(int i=0;i<6;++i){auto* tile=new ExplorerTile;tile->setObjectName("pgn-explorer-tile");tiles->addWidget(tile,1);feats_.append(tile);connect(tile,&QPushButton::clicked,this,[this,tile]{tile->setChecked(false);if(const auto to=tile->property("pgn_link").toString();!to.isEmpty())follow(to);});}recordsBox->addLayout(tiles);}
        recordsSource_=new QLabel;recordsSource_->setTextFormat(Qt::RichText);recordsSource_->setObjectName("pgn-explorer-records-source");recordsSource_->setWordWrap(true);recordsSource_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");recordsBox->addWidget(recordsSource_);
        recordsBox->addWidget(records_,1);recordsPager_=pagerLine(recordsBox,"pgn-explorer-records-pager");recordsPager_->onPage=[this](int page){recordPage_=page;fillPage();records_->scrollToTop();};stack_->addWidget(recordsPage);
        minerMoves_=new screens::RowMoves(miners_,[this](int row){return row<ranked_.size()?ranked_[row].owner:QString();});recordMoves_=new screens::RowMoves(records_,[this](int row){return row<bestShown_.size()?bestShown_[row].gold.block:QString();});
        auto* chartsPage=new QWidget(stack_);auto* chartsBox=new QVBoxLayout(chartsPage);chartsBox->setContentsMargins(0,0,0,0);chartsBox->setSpacing(8);auto* choices=new QHBoxLayout;choices->setSpacing(6);chart_=new ExplorerChart;auto* metrics=new QButtonGroup(this);auto* spans=new QButtonGroup(this);
        for(const auto& [text,metric,tip]:{std::tuple{"Gold merit",Metric::Merit,"The merit of each Gold, above the difficulty its block asked"},std::tuple{"Time between Golds",Metric::Pace,"Minutes between each block and the one before it"},std::tuple{"Network power",Metric::Power,"What the graphics cards at work compute: the ranges each miner started in an hour, divided by that time"},std::tuple{"Rosettes paid",Metric::Rosettes,"Rosettes each block paid"},std::tuple{"Coins paid",Metric::Coins,"Every coin each block paid"}}){
            auto* chip=new ChartChip(text);chip->setToolTip(tip);chip->setChecked(metric==metric_);metrics->addButton(chip);metricChips_.insert(int(metric),chip);choices->addWidget(chip);connect(chip,&QPushButton::clicked,this,[this,metric]{metric_=metric;fillPage();});}
        choices->addStretch();for(const auto& [text,days]:{std::pair{"24 h",1},std::pair{"7 d",7},std::pair{"30 d",30},std::pair{"90 d",90},std::pair{"1 y",365},std::pair{"All",0}}){auto* chip=new ChartChip(text);chip->setChecked(days==0);chip->setProperty("days",days);spans->addButton(chip);choices->addWidget(chip);periods_.append(chip);connect(chip,&QPushButton::clicked,this,[this,days]{span_=qint64(days)*86400;fillPage();});}
        chartsBox->addLayout(choices);chartsBox->addWidget(chart_,1);stack_->addWidget(chartsPage);chart_->onBlock=[this](int height){follow(QString("h%1").arg(height));};{auto* foot=new QHBoxLayout;foot->setSpacing(8);foot->addWidget(status_,1);export_=new ChartChip("Export this list…",false);export_->setObjectName("pgn-explorer-export");export_->setStyleSheet(export_->styleSheet()+"QPushButton{min-height:16px;}");export_->setToolTip("Save the whole list of this page, with its filter, for a spreadsheet");connect(export_,&QPushButton::clicked,this,[this]{exportList();});foot->addWidget(export_);box->addLayout(foot);}
        suggestions_=new QListWidget(this);suggestions_->setObjectName("pgn-explorer-suggestions");suggestions_->setFocusPolicy(Qt::NoFocus);suggestions_->setMouseTracking(true);suggestions_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);suggestions_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);suggestions_->hide();search_->installEventFilter(this);
        connect(search_,&QLineEdit::textChanged,this,[this]{if(search_->hasFocus())suggest();else hideSuggestions();});connect(suggestions_,&QListWidget::itemClicked,this,[this](QListWidgetItem* item){suggestions_->setCurrentItem(item);openSuggestion();});
        presentRewardsProgress();
        for(auto* table:{blocks_,payees_,blockRewards_,inscribed_,settled_,rewards_,miners_,records_,heard_})table->onMenu=[this](QMenu& menu,QTableWidgetItem* item){minerMenu(menu,item);};
        for(auto* table:{payees_,blockRewards_,inscribed_,settled_,rewards_,miners_,records_,heard_})table->onLink=[this](const QString& to){follow(to);};
        explainHeadings();
        const auto shortcut=[this](const QKeySequence& keys,auto run){auto* key=new QShortcut(keys,this);key->setContext(Qt::WidgetWithChildrenShortcut);connect(key,&QShortcut::activated,this,run);};
        for(const auto& keys:{QKeySequence(Qt::Key_Slash),QKeySequence(Qt::CTRL|Qt::Key_K)})shortcut(keys,[this]{search_->setFocus(Qt::ShortcutFocusReason);search_->selectAll();});
        shortcut(QKeySequence(Qt::Key_F1),[this]{if(words_->isVisible())words_->shut();else openWords();});
        shortcut(QKeySequence(Qt::ALT|Qt::Key_Left),[this]{travel(visited_,ahead_);});shortcut(QKeySequence(Qt::ALT|Qt::Key_Right),[this]{travel(ahead_,visited_);});connect(back_,&QPushButton::clicked,this,[this]{travel(visited_,ahead_);});
        connect(allMiners_,&QPushButton::clicked,this,[this]{leave();allMiners_->setChecked(true);myMiner_->setChecked(false);setQuery({},{},{});});
        connect(myMiner_,&QPushButton::clicked,this,[this](bool on){myMiner_->setChecked(!on);leave();setRewardsMineOnly(on);});
        connect(queryChip_,&QPushButton::clicked,this,[this]{leave();setQuery({},{},{});});
        connect(previous_,&QPushButton::clicked,this,[this]{inspectHash(selected_.value("previousblockhash").toString());});connect(next_,&QPushButton::clicked,this,[this]{inspectHash(selected_.value("nextblockhash").toString());});
        connect(openBlock_,&QPushButton::clicked,this,[this]{inspectHash(openBlock_->property("hash").toString());});
        connect(overview_,&QTreeWidget::itemClicked,this,[this](QTreeWidgetItem* item,int column){const auto hash=item->data(0,Qt::UserRole).toString();if(column==1&&!hash.isEmpty())inspectHash(hash);});
        connect(overview_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* item,int){if(item->data(0,Qt::UserRole).toString().isEmpty()){QApplication::clipboard()->setText(item->text(1));say("Copied · "+item->text(0));}});
        connect(blocks_,&QTableWidget::cellClicked,this,[this](int row,int){if(auto* item=blocks_->item(row,5))inspectHash(item->text());});connect(transactions_,&QTableWidget::cellClicked,this,[this](int row,int){transaction(row);});
        connect(outputs_,&QTreeWidget::itemClicked,this,[this](QTreeWidgetItem* item,int column){const auto id=item->data(0,Qt::UserRole).toString(),address=item->data(0,Qt::UserRole+2).toString();if(column==1&&!id.isEmpty())inspectTransaction(id);else if(column==2&&!address.isEmpty())inspect(address);});
        connect(find,&QPushButton::clicked,this,[this]{openSuggestion();});connect(search_,&QLineEdit::returnPressed,this,[this]{openSuggestion();});connect(latest,&QPushButton::clicked,this,[this]{sought_.clear();openLatest();});
        connect(older_,&QPushButton::clicked,this,[this]{if(auto* last=blocks_->item(blocks_->rowCount()-1,0))page(std::max(0,last->text().toInt()-1));});connect(newer_,&QPushButton::clicked,this,[this]{const int tip=snapshot_.value("height").toInt(-1);page(tip>=0&&pageTop_+BlockPageRows>=tip?-1:pageTop_+BlockPageRows);});
        connect(copy_,&QPushButton::clicked,this,[this]{openShare();});
        // Only a label that this page writes as rich text is read as such: a name, an error or a note is shown as typed.
        for(auto* line:findChildren<QLabel*>())if(line->textFormat()==Qt::AutoText)line->setTextFormat(Qt::PlainText);
    }
    bool rewardsReading()const{return rw_.reading;}
private:
    bool openNewest_{};QVector<ChartChip*> periods_;
    // A page chosen by its button. Rewards then shows every miner again; the page already open stays as it is.
    void openMode(Page page){
        if(stack_->currentIndex()==page&&!(page==RewardsPage&&(!queryLabel_.isEmpty()||myMiner_->isChecked())))return;sought_.clear();leave();
        if(page==RewardsPage){const QSignalBlocker b1(allMiners_),b2(myMiner_);allMiners_->setChecked(true);myMiner_->setChecked(false);setQuery({},{},{});}openPage(page);
    }
    void linkLabel(QLabel* label){label->setTextFormat(Qt::RichText);label->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);connect(label,&QLabel::linkActivated,this,[this](const QString& to){QTimer::singleShot(0,this,[this,to]{follow(to);});});}
    // The button says it is done, then takes its own text back.
    void copyText(QPushButton* button,const QString& text){if(text.isEmpty())return;QApplication::clipboard()->setText(text);if(button->property("pgn_copied").toBool())return;button->setProperty("pgn_copied",true);const auto before=button->text();const int width=button->minimumWidth();button->setMinimumWidth(button->width());button->setText("Copied ✓");
        QTimer::singleShot(1300,button,[button,before,width]{button->setText(before);button->setMinimumWidth(width);button->setProperty("pgn_copied",false);});}
public:
    void setRewardsMineOnly(bool on){
        myMiner_->setChecked(on);allMiners_->setChecked(!on);if(on){queryLabel_.clear();queryScript_.clear();queryTicket_.clear();queryChip_->hide();}
        rewardPage_=0;rewardFacts_={};fillRewards();
    }
    // The address this Horizon mines with: "My miner" and the "You" marks follow it.
    void setMiningIdentity(const QString& address){
        if(address==mineAddress_)return;mineAddress_=address;mineScript_.clear();
        // A segwit v0 address gives its script at once; any other form asks the Core, again later if the Core is not up yet.
        if(const auto script=pgn::social::segwitV0Script(address);!script.isEmpty()){mineScript_=script;refreshMinerCells();}
        fillRewards(false);lookupMine();
    }
    // The addresses of the wallet and of the linked computers.
    void setLinkedScripts(const QStringList& scripts){if(linkedScripts_==scripts)return;linkedScripts_=scripts;refreshMinerCells();fillRewards(false);fillPage();if(scope_==Scope::Mine)listOwned();}
    // The addresses the ranking knows by these identities, each the hash of its script.
    QStringList scriptsOf(const QStringList& identities)const{
        QStringList out;if(rewardStore_&&!identities.isEmpty())for(const auto& owner:rewardStore_->owners())if(identities.contains(QString::fromLatin1(QCryptographicHash::hash(QByteArray::fromHex(owner.toLatin1()),QCryptographicHash::Sha256).toHex())))out<<owner;
        return out;
    }
    void lookupMine(){
        if(mineAddress_.isEmpty()||!mineScript_.isEmpty()||mineLookup_||!services_.call)return;
        const QPointer<BlockExplorerView> guard(this);const auto address=mineAddress_;mineLookup_=true;
        services_.call("validateaddress",{address},[guard,address](QJsonValue value,QString error){if(!guard)return;guard->mineLookup_=false;if(guard->mineAddress_!=address)return;const auto info=value.toObject();
            if(!error.isEmpty()||!info.value("isvalid").toBool())return;guard->mineScript_=info.value("scriptPubKey").toString();guard->addresses_.insert(guard->mineScript_,info.value("address").toString(address));
            guard->fillRewards(false);guard->refreshMinerCells();});
    }
    void showAddress(const QString& script,const QString& label){openPage(RewardsPage);setQuery(label,script,{});say("Address "+addresses_.value(script,label)+" · every reward it received from a Gold block");}
    void showTicket(const QString& number){pageOpened_.clear();++detailGeneration_;detailBusy_=false;openPage(RewardsPage);setQuery("Ticket "+number,{},number);say("Ticket "+number+" · every coin it was paid");}
    void inspectHash(const QString& hash){leave();openPage(BlocksPage);openHash(hash);}
    void inspectTransaction(const QString& txid,const QString& blockHash={},int offset=0){leave();openPage(BlocksPage);openTransaction(txid,blockHash,offset);}
private:
    // The block this page opened by itself: while the node reads the chain the page goes on to the newest one, until the
    // reader opens something.
    QString pageOpened_;ChainCatchUp catchUp_;bool behind_{};
    void openNewest(const QString& hash){openHash(hash);pageOpened_=hash;}
    void openHash(const QString& hash){pageOpened_.clear();toFirstRow_=false;wanted_="This block";for(int row=0;row<blocks_->rowCount();++row)if(const auto* item=blocks_->item(row,5);item&&item->text()==hash&&blocks_->item(row,0))wanted_="Block "+blocks_->item(row,0)->text();const auto token=++detailGeneration_;detailBusy_=true;say("Loading block details…");const QPointer<BlockExplorerView> guard(this);services_.block(hash.trimmed().toLower(),[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});}
    void openTransaction(const QString& txid,const QString& blockHash={},int offset=0){pageOpened_.clear();const auto token=++detailGeneration_;detailBusy_=true;transactionRequest(txid.trimmed().toLower(),blockHash.toLower(),token,offset);}
public:
    void inspect(const QString& query){rowOpened_=false;toFirstRow_=true;
        // A shared text pasted whole: the hash it carries is what to open.
        static const QRegularExpression carried("\\b[0-9a-f]{64}\\b",QRegularExpression::CaseInsensitiveOption);const auto text=query.trimmed().size()>64&&carried.match(query).hasMatch()?carried.match(query).captured():explorerTyped(query);bool ok=false;const auto number=text.toInt(&ok);++searchGeneration_;
        pageOpened_.clear();
        static const QRegularExpression ticket("^(?:#|ticket\\s*)(\\d{1,9})$",QRegularExpression::CaseInsensitiveOption);
        if(ok&&number>=0){wanted_=QString("Block %1").arg(number);leave();openPage(BlocksPage);const auto token=++detailGeneration_;detailBusy_=true;say("Loading block details…");const QPointer<BlockExplorerView> guard(this);services_.height(number,[guard,token](QJsonObject block,QString error){if(guard&&guard->detailGeneration_==token){guard->detailBusy_=false;guard->presentBlock(block,error);}});return;}
        if(const auto m=ticket.match(text);m.hasMatch()){leave();showTicket(m.captured(1));return;}
        const auto hash=text.toLower();const auto token=++detailGeneration_;
        static const QRegularExpression id("^[0-9a-f]{64}$");
        if(!id.match(hash).hasMatch()){detailBusy_=false;
            if(!services_.call||text.isEmpty()){say("Enter a block height or a 64-character block / transaction ID",true);return;}
            // Not a number nor a hash: an address, if Core says it is one.
            say("Looking up address…");const QPointer<BlockExplorerView> guard(this);const auto generation=searchGeneration_;
            services_.call("validateaddress",{text},[guard,generation,text](QJsonValue value,QString error){if(!guard||guard->searchGeneration_!=generation)return;const auto info=value.toObject();
                if(!error.isEmpty()||!info.value("isvalid").toBool()){guard->say("Not a block height, date (21 Dec), ticket (#290), address, block hash or transaction ID of this chain",true);return;}
                const auto script=info.value("scriptPubKey").toString();guard->addresses_.insert(script,info.value("address").toString(text));guard->leave();guard->showAddress(script,guard->shortMiner(script));});
            return;}
        wanted_="This block";leave();openPage(BlocksPage);detailBusy_=true;say("Looking up block or transaction…");const QPointer<BlockExplorerView> guard(this);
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
    // kept: the last snapshot of the session before, shown until the node answers. Nothing is asked of the node for it.
    void presentSnapshot(QJsonObject value,QString error={},bool kept=false){
        if(!error.isEmpty()){say(notOpened_.isEmpty()?NodePresence::plain(error):notOpened_,!notOpened_.isEmpty()||!NodePresence::expected(error));presentAbsence(NodePresence::plain(error));nodeQuiet();return;}
        // The node speaks: what was kept gives way, and no block is said to have just arrived because this page had not seen it.
        const bool replaces=!kept&&std::exchange(keptShown_,false);
        if(replaces){tip_=seenTip_=toldTip_=listedTop_=-1;if(scope_==Scope::Everyone&&!keptBlock_.isEmpty()&&selected_.value("hash")==keptBlock_&&!detailBusy_&&!liveOpen())openNewest_=true;}
        if(!kept){notOpened_.clear();nodeAnswered();lookupMine();}presentChain(value);
        // An older page is being read: a new block changes the cards above, never the page under the reader's eyes.
        if(!followLatest_&&!value.contains("tip_height")){if(!kept)followChain(value);return;}
        // The list shows my blocks, or those of the miners followed: it is read again once the rewards of the block are.
        if(scope_!=Scope::Everyone){snapshot_=value;if(std::exchange(openNewest_,false))everyone_->click();else{if(!kept)followChain(value);
            // The node just came back: the card on the right opens the newest block, it does not wait for a click.
            const auto newest=value.value("blocks").toArray().first().toObject().value("hash").toString();
            if(!kept&&!absent_->isHidden()&&!newest.isEmpty()&&selected_.isEmpty()&&selectedTransaction_.isEmpty()&&!detailBusy_)openNewest(newest);}return;}
        // Read further down, the list waits: the card above says how many blocks are new, and the top of the list brings them.
        if(!replaces&&followLatest_&&!value.contains("tip_height")&&blocks_->isVisible()&&blocks_->verticalScrollBar()->value()>0&&value.value("height").toInt()>pageTop_&&!snapshot_.isEmpty()){listHeld_=true;followChain(value);return;}
        auto rows=value.value("blocks").toArray();if(rows.size()>25){say("Block page exceeds its verified bound",true);return;}
        bool shortPage=false;if(!value.contains("tip_height")&&!rows.isEmpty()){rows=completedLiveRows(rows);value.insert("blocks",rows);
            shortPage=rows.size()<BlockPageRows&&rows.last().toObject().value("height").toInteger()>0;}
        snapshot_=value;const auto selectedHash=selected_.value("hash").toString();const QSignalBlocker blockSignals(blocks_);const int scroll=blocks_->verticalScrollBar()->value();
        const int newest=rows.isEmpty()?-1:rows.first().toObject().value("height").toInt(),more=!followLatest_||listedTop_<0||newest<0||scroll||liveOpen()||!tipNews_||newest!=tip_?0:std::max(0,newest-listedTop_);if(more)blocks_->beforeArrival();blocks_->setUpdatesEnabled(false);blocks_->setRowCount(rows.size());if(!rows.isEmpty())pageTop_=rows.first().toObject().value("height").toInt();int selectedRow=-1;
        const auto now=QDateTime::currentSecsSinceEpoch();
        for(int i=0;i<rows.size();++i){const auto row=rows[i].toObject();const QString hash=row.value("hash").toString();const bool gold=row.value("proof_type")=="prime_gap";const auto time=row.value("time").toInteger();
            const QStringList cells{QString::number(row.value("height").toInteger()),explorerShortAge(time,now),QString("Coordination"),QString{},QString::number(row.value("nTx").toInteger()),hash};
            const bool moved=!blocks_->item(i,5)||blocks_->item(i,5)->text()!=hash;for(int c=0;c<cells.size();++c)if(c!=2&&c!=3)blocks_->cell(i,c,cells[c],c==4);
            // Another block took this row: what the row said of the block before goes; its own line is read just below.
            if(moved)for(const int c:{2,3,6}){auto* item=blocks_->cell(i,c,c==2?(gold?QString("…"):cells[2]):QString(),c==6);for(const int role:{int(Qt::UserRole)+1,ExplorerMinerRole})item->setData(role,QVariant{});item->setToolTip({});}
            auto* first=blocks_->item(i,0);if(first->data(Qt::UserRole).toBool()!=gold||first->icon().isNull()==gold){first->setData(Qt::UserRole,gold);first->setIcon(gold?gapRosetteIcon(MeritTier::Gold,false):QIcon{});}
            blocks_->item(i,0)->setFont(QFont("Consolas",10,QFont::DemiBold));blocks_->item(i,1)->setToolTip(localDateText(time,true));
            blocks_->item(i,0)->setToolTip(hash);blocks_->item(i,0)->setData(ExplorerTimeRole,time);if(hash==selectedHash)selectedRow=i;}
        if(selectedRow>=0&&!liveOpen())blocks_->selectRow(selectedRow);else blocks_->clearSelection();blocks_->verticalScrollBar()->setValue(scroll);blocks_->fitValues();blocks_->setUpdatesEnabled(true);
        refreshBlockLines();if(shortPage&&!kept)fillLivePage(value.value("height").toInt(-1));
        // A block that just arrived takes its place at the top of the list, and lights up.
        if(followLatest_&&!rows.isEmpty()){if(more)blocks_->arrive(more);listedTop_=newest;}
        const int bottom=rows.isEmpty()?0:rows.last().toObject().value("height").toInt();older_->setEnabled(!rows.isEmpty()&&bottom>0);newer_->setEnabled(pageTop_<value.value("height").toInt());
        if(blockPager_){const int tip=value.value("height").toInt(-1);const int pages=tip<0?1:std::max(1,(tip+BlockPageRows)/BlockPageRows);
            const int current=tip<0||rows.isEmpty()?0:std::min(pageOf(pageTop_,tip),pages-1);
            blockPager_->setPages(current,pages,tip>=0);blockPageTotal_->setText(tip<0?QString{}:pages==1?QStringLiteral("1 page"):explorerNumber(pages)+" pages");}
        summary_->setText("Gold closes a mining epoch. Coordination records carry tickets and audits.");if(selectedTransaction_.isEmpty()&&!detailBusy_)say("Verified chain snapshot · "+localDateText(QDateTime::fromString(value.value("observed_utc").toString(),Qt::ISODateWithMs).toSecsSinceEpoch(),true));
        if(kept){noteSeen();presentWork();return;}keepSoon();
        const auto top=rows.isEmpty()?QJsonObject{}:rows.first().toObject();const auto topHash=top.value("hash").toString();
        const bool reading=catchUp_.observe(top.value("height").toInteger(-1),top.value("time").toInteger(),ms(),today());behind_=behind_||reading;
        const bool goesOn=behind_&&!pageOpened_.isEmpty()&&!detailBusy_&&selected_.value("hash")!=topHash;if(!reading&&!detailBusy_)behind_=false;
        if(((selected_.isEmpty()&&selectedTransaction_.isEmpty()&&!detailBusy_)||std::exchange(openNewest_,false)||goesOn)&&!rows.isEmpty())openNewest(topHash);
        noteSeen();followChain(value);
    }
    // The node does not answer and nothing was read yet: say it where the blocks will be, and what happens next.
    void presentAbsence(const QString& error){
        if(!snapshot_.isEmpty()||!selected_.isEmpty()||!selectedTransaction_.isEmpty())return;const auto text=QString("Your node does not answer yet.\n%1.\n\nThe blocks appear here by themselves as soon as it does. If it lasts, look at Peers and Console, beside this tab.").arg(error.endsWith('.')?error.chopped(1):error);
        blocks_->setEmptyText(text);live_->setEmptyText(text);life_->setEmptyText(text);payees_->setEmptyText(text);nextBlock_->hide();details_->hide();absent_->show();detailTitle_->setText("Waiting for your node");detailSubtitle_->setText({});blockRewardsNote_->setText({});
    }
    // Rewards follow the tip: the new blocks are read after the ones already read.
    void followChain(const QJsonObject& value){
        if(!wallet::explorerCount(value,"height",2147483647))return;const auto ledger=value.value("height").toInteger(-1);
        if(const auto genesis=value.value("genesis").toString();!genesis.isEmpty()&&genesis!=rw_.genesis){if(rw_.restored&&!keptGenesis_.isEmpty()&&genesis!=keptGenesis_){++rewardsGeneration_;rewardStore_.reset();const int tip=rw_.tip;rw_=RewardState{};rw_.tip=tip;dropShown();}rw_.genesis=genesis;followedSeen_=QSettings().value(seenKey(),-1).toInt();followedNew_=0;}rw_.tip=std::max<int>(rw_.tip,int(value.value("tip_height").toInteger(ledger)));if(isVisible()||rewardsWanted_)startRewards();presentWork();
    }
    // The cards of the chain: they follow it whatever page is open.
    void presentChain(const QJsonObject& value){
        struct Shown{QLabel* line;QString text;double coins;};QVector<Shown> shown;const int tipBefore=tip_;for(auto* line:{tipHeight_,goldHeight_,minted_,rosettePot_,auditPot_})shown.append({line,line->text(),line->property("pgn_coins").toDouble()});
        readChain(value);if(tipBefore<0||tip_<=tipBefore||!tipNews_||!isVisible())return;
        // A block just came in: each figure it changed rolls, and a pot takes in or pays out.
        for(const auto& was:shown){static_cast<ExplorerLine*>(was.line)->changed(was.text,QColor("#ffd700"));
            if(was.line!=rosettePot_&&was.line!=auditPot_)continue;const double now=was.line->property("pgn_coins").toDouble();if(now!=was.coins&&was.text!=QStringLiteral("—")&&was.line->text()!=QStringLiteral("—"))static_cast<ExplorerFact*>(was.line->parentWidget())->pour(now>was.coins,was.line==rosettePot_?QColor("#ffd700"):QColor("#70badb"),now>0?was.coins/now:0);}
    }
    // A pot has no size: its level is told against the most this computer has seen in it on this chain.
    void potLevel(QLabel* line,const char* pot,const QJsonObject& value,const QColor& color){
        const double now=line->property("pgn_coins").toDouble();const auto genesis=value.value("genesis").toString().left(16);if(line->text()==QStringLiteral("—")){static_cast<ExplorerFact*>(line->parentWidget())->fill(0,color);return;}
        const auto key=QString("explorer/pot-most/%1/%2").arg(genesis,pot);auto most=line->property("pgn_pot_most").toDouble();
        if(line->property("pgn_pot_chain").toString()!=genesis){most=QSettings().value(key,0.).toDouble();line->setProperty("pgn_pot_chain",genesis);line->setProperty("pgn_pot_most",most);}
        if(now>most){most=now;line->setProperty("pgn_pot_most",most);if(!genesis.isEmpty())QSettings().setValue(key,most);}
        static_cast<ExplorerFact*>(line->parentWidget())->fill(now>0&&most>0?.1+.62*now/most:0.,color);
    }
    void readChain(const QJsonObject& value){
        const auto ledger=value.value("height").toInteger(-1);const bool exactLedger=wallet::explorerCount(value,"height",2147483647);const bool exactGold=exactLedger&&wallet::explorerCount(value,"gold_blocks",ledger);const auto gold=value.value("gold_blocks").toInteger();goldHeight_->setText(exactGold?QString::number(gold):"—");chainHeight_->setText(exactGold?QString::number(ledger-gold):"—");coordinationCard_->setVisible(exactGold&&ledger-gold>0);const auto heightTip=exactLedger?QString("Total chain height: %1. Gold and coordination counts exclude genesis.").arg(ledger):QString("Total chain height unavailable");goldHeight_->setToolTip(heightTip);chainHeight_->setToolTip(heightTip);coinLabel(minted_,value.value("minted_atomic"));
        coinLabel(rosettePot_,value.value("near_miss_pool_atomic"));coinLabel(auditPot_,value.value("audit_pool_atomic"));
        potLevel(rosettePot_,"rosettes",value,QColor("#ffd700"));potLevel(auditPot_,"audits",value,QColor("#70badb"));
        tipHeight_->setText(exactLedger?QString::number(ledger):"—");
        if(!exactLedger)return;const int tip=int(value.value("tip_height").toInteger(ledger));const auto top=value.value("blocks").toArray().first().toObject();const auto time=top.value("height").toInteger(-1)==tip?top.value("time").toInteger():0;
        if(tip!=tip_){tipNews_=time>0&&explorerNews(today()-time,waited(),tipTime_>0?time-tipTime_:0,tip_<0?0:tip-tip_);tipMs_=ms();tipSeenAt_=today();tipTime_=0;}if(time>0)tipTime_=time;const bool news=tipNews_;
        if(tip!=tip_){const bool fresh=tip_>=0&&tip>tip_;tip_=tip;if(life_->tip!=tip){life_->tip=tip;life_->update();}tipLine_.clear();if(fresh){workBehind_=true;if(!workProblem_.isEmpty()&&workAt_>0)workProblem_=nodeSilent();if(news&&liveOpen()&&blocksOnScreen()){awaited_=tip;QTimer::singleShot(20000,this,[this,tip]{if(awaited_==tip){awaited_=0;presentWork();}});}QTimer::singleShot(0,this,[this]{askWork();});}if(seenTip_<0||seenTip_>tip)seenTip_=tip;// One movement says it: the scene when it is open, the new row when the top of the list is in view, else this card.
            if(fresh&&news&&isVisible()&&!(blocksOnScreen()&&(liveOpen()||(followLatest_&&blocks_->verticalScrollBar()->value()==0))))tipCard_->glow();}refreshAges();presentNews();
    }
};
}
