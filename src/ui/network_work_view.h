#pragma once
#include <QRegularExpression>
#include "ui/open_part.h"
#include "ui/range_start_text.h"
#include "ui/work_table_search.h"
#include "social/social_mining_operator.h"
#include "ui/audit_assignment_display.h"
#include "ui/audit_status_presentation.h"
#include "ui/audit_slot_presentation.h"
#include "ui/compute_lease_presentation.h"
#include "ui/gap_rosette.h"
#include "ui/loading_outline.h"
#include "ui/empty_hint.h"
#include "ui/nearest_tickets.h"
#include "ui/evidence_value_delegate.h"
#include "ui/fact_line.h"
#include "ui/node_presence.h"
#include "ui/public_report_name.h"
#include "ui/coverage_banner.h"
#include "ui/ticket_table_motion.h"
#include "ui/table_pager.h"
#include "ui/ticket_atlas_view.h"
#include "ui/ticket_table_bar.h"
#include <QWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QLineEdit>
#include <QHeaderView>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QPointer>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include "booking/decimal_range.h"
#include "ui/position_formats.h"
#include "ui/position_range_item.h"
#include <QApplication>
#include <QClipboard>
#include <QSignalBlocker>
#include <QScrollBar>
#include <QSplitter>
#include <QSettings>
#include <memory>
#include <QStackedWidget>
#include <QResizeEvent>
#include <QFontMetrics>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <functional>
#include <utility>
namespace pgn::ui {
// The blocks each Gold report found, read from the coinbases by the explorer's Rewards (read only), by report request:
// the page's "block"/"height" is the block that SETTLED a report, never the Gold's (ticket 290: found 112, then 173 and 176;
// settled 120). Each Gold report gets "gold_blocks", heights in chain order, unless the page already gives them.
inline QJsonObject workPageWithGoldBlocks(const QJsonObject& page,const QHash<QString,QList<qint64>>& goldBlocks){
    if(goldBlocks.isEmpty()||!page.contains("reports"))return page;
    auto reports=page.value("reports").toArray();bool changed=false;
    for(qsizetype i=0;i<reports.size();++i){auto report=reports.at(i).toObject();const auto found=goldBlocks.find(report.value("request_id").toString());
        if(found==goldBlocks.end()||report.contains("gold_blocks"))continue;
        QJsonArray heights;for(const auto height:*found)heights.append(height);report.insert("gold_blocks",heights);reports.replace(i,report);changed=true;}
    if(!changed)return page;auto out=page;out.insert("reports",reports);return out;
}
// A report or audit row belongs to a ticket by its request; a ticket without a Gold is audited under its own audit
// key (request_id) and names the ticket in ticket_request (chains that audit every ticket, 093328ec on).
inline bool workRowForRequest(const QJsonObject& row,const QJsonValue& request){
    return row.value("request_id")==request||(row.contains("ticket_request")&&row.value("ticket_request")==request);}
inline bool workRowForLease(const QJsonObject& row,const QJsonObject& lease){
    if(!workRowForRequest(row,lease.value("request")))return false;
    const auto owner=lease.value("miner_script").toString();
    if(!owner.isEmpty()){
        for(const auto* key:{"miner_script","certified_owner"})
            if(row.contains(key)&&row.value(key)!=owner)return false;
    }
    return !lease.contains("report_root")||!row.contains("report_root")||
           lease.value("report_root")==row.value("report_root");
}
// A ticket that gave one Gold or more, whoever mined it, carries the Gold rosette of tab 01's tables (Alex, 18 Dec 2026).
// Its reports say whether they are a Gold ("gold"); their "block"/"height" is the block that SETTLED the report, never
// the block the Gold found (ticket 290: found 112, settled 120). The blocks found are read only from "gold_blocks",
// heights in chain order, when the page gives them; without them the rosette names no block rather than a wrong one.
struct TicketGold { bool gold{};QList<qint64> blocks; };
inline TicketGold ticketGold(const QJsonArray& reports,const QJsonObject& lease){
    TicketGold result;
    for(const auto& value:reports){const auto report=value.toObject();
        if(report.value("gold").toBool()!=true||!workRowForLease(report,lease))continue;result.gold=true;
        for(const auto& block:report.value("gold_blocks").toArray()){const auto height=block.toInteger(-1);if(height>0&&!result.blocks.contains(height))result.blocks.append(height);}}
    std::sort(result.blocks.begin(),result.blocks.end());return result;
}
inline QString ticketGoldText(const TicketGold& gold){
    if(!gold.gold)return {};
    if(gold.blocks.isEmpty())return QStringLiteral("Gold");
    QStringList heights;for(const auto height:gold.blocks)heights<<QString::number(height);
    return QString::fromUtf8("Gold → block%1 %2").arg(gold.blocks.size()>1?"s":"").arg(heights.join(", "));
}
class NetworkWorkView final:public QWidget {
public:
    using Result=std::function<void(QJsonObject,QString)>;
    using PageReader=std::function<void(int,Result)>;
    using DetailReader=std::function<void(const QString&,Result)>;
    std::function<void(const QString&)> onOpenBlock;
    std::function<void(qint64,qint64)> onNetworkTicketCounts;
    std::function<void(const QJsonObject&)> onNetworkGoldState;
    // Who is at work: the miners who hold a ticket they have not handed back, and their workers, one per graphics card.
    // A card and the next ticket it reserved count once (heldBy).
    struct AtWork{int miners{},workers{};};
    static AtWork atWork(const QJsonArray& leases){
        QSet<QString> miners,workers;for(const auto& value:leases){const auto lease=value.toObject();const auto miner=lease.value("miner_script").toString();
            if(lease.contains("report_root")||lease.value("audited").toBool()||miner.isEmpty())continue;
            miners.insert(miner);workers.insert(heldBy(lease));}
        return {int(miners.size()),int(workers.size())};
    }
    std::function<void()> onOpenAudits;
    // Check both sides of the asynchronous first read. A Core catching up
    // returns valid pages at intermediate tips, each with a different last row.
    std::function<bool(const QJsonObject&)> initialPageReady;
    PageReader latestPageReader;
    // For the Block Explorer: the whole list of the tickets in progress in one reading (false: not possible now), and a page
    // of the Core of this computer.
    std::function<bool(int most,qint64 held,std::function<bool()> heard,std::function<void(QJsonObject,QString)> done)> wholeListReader;
    std::function<void(int offset,std::function<void(QJsonObject,QString)> done)> localPageReader;
    void setRefreshInterval(int interval){ordinaryRefreshMilliseconds_=interval;}
    std::function<void()> onAtlasProjectionChanged;
private:
    PageReader pageReader_;DetailReader detailReader_;QTableWidget* table_;EmptyHint* tableHint_{};QTreeWidget* details_;QLabel* status_;FactLine* summary_;QStackedWidget* statusSlot_{};QLineEdit* search_;TicketScope* scope_{};QPushButton *openBlock_,*copy_;QTimer timer_;QJsonObject snapshot_,selected_;QString selectedId_,block_;int offset_{},renderedOffset_{-1};bool busy_{};QHash<QString,QJsonObject> detailCache_;
    QElapsedTimer lastPageRequest_;
public:
    struct TicketRewards { QList<int> counts{0,0,0,0};double goldMerit{-1};quint64 goldGap{}; }; // of its best Gold
    // The merits, rosettes and Gold blocks of all the tickets of a page at once, read beside the interface and answered
    // later on its thread. read false: the store could not be read now, what is shown stays. When set, readTicketRewards
    // and readGoldBlocks are not used and nothing of the store is read on the interface's thread.
    struct RewardsBatch { QHash<QString,TicketRewards> rewards;QHash<QString,QList<qint64>> golds;bool read{true}; };
    std::function<void(const QStringList&,const QStringList&,std::function<void(RewardsBatch)>)> readRewardsBatch;
private:
    // Rosettes found and not paid yet, by ticket number; asked again for other rows, at each block and every 15 s.
    QHash<QString,QList<int>> waitingRosettes_;QString waitingAsked_;QElapsedTimer waitingAge_;QJsonObject waitingPage_;
    void askWaitingRosettes(const QJsonObject page){
        waitingPage_=page;if(!readWaitingRosettes||!meritsRead_)return;QJsonArray leases;QString asked=page.value("bestblockhash").toString();
        for(const auto& value:page.value("leases").toArray()){const auto lease=value.toObject();if(lease.value("report_root").toString().isEmpty())continue;
            leases.append(lease);asked+=";"+lease.value("ticket_number").toString()+(lease.value("source")=="gateway_pending"?"-":"+");}
        if(leases.isEmpty()){
            // No row handed back is left on the page: the rosettes kept belong to rows that are gone.
            if(!waitingRosettes_.isEmpty()){waitingRosettes_.clear();waitingAsked_.clear();QTimer::singleShot(0,this,[this]{render();});}
            return;
        }
        if(asked==waitingAsked_&&waitingAge_.isValid()&&waitingAge_.elapsed()<15000)return;
        waitingAsked_=asked;waitingAge_.start();const QPointer<NetworkWorkView> guard(this);
        readWaitingRosettes(leases,[guard,asked](QHash<QString,QList<int>> found){
            if(!guard||guard->waitingAsked_!=asked||guard->waitingRosettes_==found)return;guard->waitingRosettes_=std::move(found);guard->render();});
    }
    static QString waitingText(const QList<int>& waiting,bool settled){
        static const char* names[]{"Gold","Silver","Bronze","Rust"};QStringList parts;for(int k=1;k<4;++k)if(waiting.value(k)>0)parts<<QString("%1 %2").arg(waiting.value(k)).arg(names[k]);
        return parts.isEmpty()?QString{}:QString("Found, waiting for payment: %1%2").arg(parts.join(", "),settled?QString{}:QString(" (colours at today's Gold target)"));
    }
    QHash<QString,TicketRewards> ticketRewards_;QHash<QString,QList<qint64>> goldBlocks_;bool meritsRead_{};  // of the tickets shown only
    const TicketRewards& rewardsOfTicket(const QString& number){
        if(readRewardsBatch){
            // Never read here, on the interface's thread: a ticket not read yet is asked for with its page and shows
            // nothing until then.
            static const TicketRewards none;const auto known=ticketRewards_.constFind(number);
            if(known!=ticketRewards_.cend())return *known;
            if(meritsRead_&&!number.isEmpty())wantRewards();
            return none;
        }
        auto found=ticketRewards_.find(number);if(found==ticketRewards_.end())found=ticketRewards_.insert(number,meritsRead_&&readTicketRewards&&!number.isEmpty()?readTicketRewards(number):TicketRewards{});
        return *found;
    }
    // The merits and Gold blocks of the tickets shown, read beside the interface (Alex, 22 Dec 2026: the window never
    // waits for a reading). One reading at a time; a block or a page that comes meanwhile is read once it ends. What is
    // shown stays until the new values are here, and the table is drawn once, only when one of them changed.
    bool rewardsBusy_{},rewardsAgain_{},rewardsQueued_{};
    void wantRewards(){
        if(rewardsBusy_){rewardsAgain_=true;return;}
        if(rewardsQueued_)return;rewardsQueued_=true;
        QTimer::singleShot(0,this,[this]{rewardsQueued_=false;askRewards();});
    }
    void askRewards(){
        if(!readRewardsBatch)return;
        if(rewardsBusy_){rewardsAgain_=true;return;}
        QStringList numbers,requests;
        for(const auto* page:{&snapshot_,&exactSnapshot_}){
            for(const auto& value:page->value("leases").toArray()){const auto number=value.toObject().value("ticket_number").toString();if(!number.isEmpty()&&!numbers.contains(number))numbers.append(number);}
            for(const auto& value:page->value("reports").toArray()){const auto report=value.toObject();const auto request=report.value("request_id").toString();
                if(report.value("gold").toBool()&&!request.isEmpty()&&!requests.contains(request))requests.append(request);}
        }
        rewardsBusy_=true;rewardsAgain_=false;const QPointer<NetworkWorkView> guard(this);
        readRewardsBatch(numbers,requests,[guard,numbers,requests](RewardsBatch batch){
            if(!guard)return;guard->rewardsBusy_=false;
            if(!batch.read){if(guard->rewardsAgain_)guard->askRewards();return;}
            bool changed=!guard->meritsRead_;guard->meritsRead_=true;
            if(guard->ticketRewards_.size()>4000)guard->ticketRewards_.clear();
            if(guard->goldBlocks_.size()>4000)guard->goldBlocks_.clear();
            for(const auto& number:numbers){const auto fresh=batch.rewards.value(number),old=guard->ticketRewards_.value(number);
                changed|=old.counts!=fresh.counts||old.goldMerit!=fresh.goldMerit;guard->ticketRewards_.insert(number,fresh);}
            for(const auto& request:requests){const auto fresh=batch.golds.value(request);
                changed|=guard->goldBlocks_.value(request)!=fresh;guard->goldBlocks_.insert(request,fresh);}
            guard->waitingAsked_.clear();
            if(guard->rewardsAgain_)guard->askRewards();
            if(changed)guard->render();else guard->askWaitingRosettes(guard->waitingPage_);
        });
    }
    QJsonObject pageWithGoldBlocks(const QJsonObject& page){
        if(!meritsRead_||(!readGoldBlocks&&!readRewardsBatch))return page;QHash<QString,QList<qint64>> found;
        for(const auto& value:page.value("reports").toArray()){const auto report=value.toObject();const auto request=report.value("request_id").toString();if(!report.value("gold").toBool()||request.isEmpty())continue;
            if(readRewardsBatch){const auto known=goldBlocks_.constFind(request);if(known==goldBlocks_.cend())wantRewards();else if(!known->isEmpty())found.insert(request,*known);continue;}
            auto it=goldBlocks_.find(request);if(it==goldBlocks_.end())it=goldBlocks_.insert(request,readGoldBlocks(request));if(!it->isEmpty())found.insert(request,*it);}
        return workPageWithGoldBlocks(page,found);
    }
    QJsonArray observedAuditRows_;
    int ordinaryRefreshMilliseconds_{5000};
    bool auditRefreshPending_{},selectionDismissed_{};
    StageSwitches* stages_{};QSet<QString> hiddenStages_; // Stages switched off above the table, for this session only.
    QStringList prefetch_;bool prefetchBusy_{};quint64 prefetchGeneration_{},selectionGeneration_{};QString seekRequest_;bool revealRequested_{};
    TicketAtlasView* atlas_{};CoverageBanner* coverage_{};TicketTableMotion* moves_{};
    QSplitter *content_{},*workspace_{};
    static constexpr int PageRows=100;
    TablePager* pager_{};QLabel* pageTotal_{};
    FoldChevron* fold_{};QVBoxLayout* filterLines_{};QHBoxLayout* filterTop_{};
    // The evidence is written here first, never shown; only what differs reaches the panel (Alex, 22 Dec 2026).
    std::unique_ptr<QTreeWidget> evidenceDraft_;
    // Folded, one thin line is left: the chevron, the count of tickets and Refresh (Alex, 22 Dec 2026).
    void foldFilters(bool folded,bool remember){
        search_->setVisible(!folded);scope_->setVisible(!folded);stages_->setVisible(!folded);
        filterLines_->setContentsMargins(12,folded?4:7,12,folded?4:7);
        filterTop_->setStretch(3,folded?0:1);filterTop_->setStretch(5,folded?1:0);  // the count moves next to the chevron
        summary_->setAlignment((folded?Qt::AlignLeft:Qt::AlignRight)|Qt::AlignVCenter);
        setProperty("pgn_work_filters_folded",folded);
        if(remember){QSettings settings;settings.setValue("network-work/filters-folded",folded);}
    }
    QString ownScript_,ownGenesis_;QStringList linkedScripts_; // this computer's script; those of the wallet and of the linked computers
    bool known()const{return !ownScript_.isEmpty()||!linkedScripts_.isEmpty();}
    bool mine_{};
    quint64 scopeGeneration_{};
    // One bounded window of the existing network order. Never scan the ledger on each refresh.
    static constexpr int OwnWindow=4*PageRows;
    static constexpr int SettledTicketsShown=5; // settled tickets kept left of the first missing one on the ticket bar
    int pageSpan()const{return mine_?OwnWindow:PageRows;}
    bool myLease(const QJsonObject& page,const QJsonObject& lease)const{
        if(page.value("genesis")!=ownGenesis_)return false;
        const auto miner=lease.value("miner_script").toString();return !miner.isEmpty()&&(miner==ownScript_||linkedScripts_.contains(miner));
    }
    // A discarded rival row must not turn a contradiction into an ordinary cache miss.
    // Keep only the conflicting IDs, never another owner's evidence, in the filtered window.
    QSet<QString> ownConflicts_;
    // Alex 20 Dec 2026, 23:45: switching between All tickets and My tickets is instant. The newest page of each scope
    // is kept and shown at once, then read again in the background. When the whole network fits on the newest page,
    // my tickets are taken from it, so the first My tickets click needs no read either.
    QJsonObject scopeSnapshots_[2];QSet<QString> scopeConflicts_[2];
    bool ownFromAll(const QJsonObject& state,QJsonObject& own,QSet<QString>& conflicts)const{
        const auto total=state.value("active_lease_count").toInteger(-1);const auto leases=state.value("leases").toArray();
        if(!known()||state.value("genesis")!=ownGenesis_||state.value("bestblockhash").toString().isEmpty()||
           total<0||total>PageRows||leases.size()!=total)return false;
        QJsonArray mine,reports,audits;QSet<QString> seen;
        for(const auto& item:leases){
            const auto lease=item.toObject();
            if(!myLease(state,lease))continue;
            const auto request=lease.value("request").toString();
            if(request.isEmpty()||seen.contains(request))return false;
            seen.insert(request);mine.append(lease);
            const bool badReport=conflictingRows(state.value("reports").toArray(),lease,&reports);
            const bool badAudit=conflictingRows(state.value("audits").toArray(),lease,&audits);
            if(badReport||badAudit)conflicts.insert(request);
        }
        own=state;own.insert("leases",mine);own.insert("reports",reports);own.insert("audits",audits);
        return true;
    }
    static bool conflictingRows(const QJsonArray& rows,const QJsonObject& lease,QJsonArray* kept=nullptr){
        bool incompatible=false,matched=false;
        for(const auto& item:rows){
            const auto row=item.toObject();
            if(!workRowForRequest(row,lease.value("request")))continue;
            if(workRowForLease(row,lease)){
                matched=true;
                if(kept)kept->append(item);
            }else incompatible=true;
        }
        return incompatible&&!matched;
    }
    void resetScope(){
        ownConflicts_.clear();
        ++scopeGeneration_;++prefetchGeneration_;prefetch_.clear();
        clearInspection();detailCache_.clear();exactTicketCache_.clear();
        offset_=0;renderedOffset_=-1;returnOffset_=-1;
        snapshot_=scopeSnapshots_[mine_];selectionDismissed_=false;
        if(snapshot_.isEmpty()&&!mine_)snapshot_=keptPage_;
        if(!snapshot_.isEmpty()){ownConflicts_=scopeConflicts_[mine_];renderedOffset_=0;}
        if(atlas_)atlas_->setSelected({});
        if(search_->text().isEmpty())searchChanged();else search_->clear();
        if(!snapshot_.isEmpty())render();
        refresh();
    }
    void readWindow(int first,int offset,quint64 generation,QJsonObject collected,Result done,QSet<QString> conflicts={}){
        if(!mine_){
            if(offset==0&&latestPageReader)latestPageReader(offset,std::move(done));
            else pageReader_(offset,std::move(done));
            return;
        }
        const QPointer<NetworkWorkView> guard(this);
        pageReader_(offset,[guard,first,offset,generation,collected=std::move(collected),done=std::move(done),conflicts=std::move(conflicts)]
                    (QJsonObject state,QString error)mutable{
            if(!guard)return;
            if(generation!=guard->scopeGeneration_||guard->offset_!=first){done({},{});return;}
            if(!error.isEmpty()){done({},error);return;}
            const auto total=state.value("active_lease_count").toInteger(-1);
            const auto leases=state.value("leases").toArray();
            if(state.value("genesis")!=guard->ownGenesis_||state.value("bestblockhash").toString().isEmpty()||
               total<0||total>2147483647||leases.size()!=std::clamp<qint64>(total-offset,0,PageRows)||
               (state.contains("lease_offset")&&state.value("lease_offset").toInteger(-1)!=offset)){
                done({},"My tickets · incomplete page");return;
            }
            if(offset==first){
                // The network is told at once: the other pages, or one that changed meanwhile, only concern the rows.
                if(!guard->waitingForHead(state))guard->presentNetwork(state,first);
                collected=state;
                for(const auto* key:{"leases","reports","audits"})collected.insert(key,QJsonArray{});
            }else for(const auto* key:{"genesis","height","bestblockhash","active_lease_count","work_order","ticket_page_revision"}){
                if(state.value(key)!=collected.value(key)){done({},"Work changed · retry");return;}
            }
            auto mine=collected.value("leases").toArray();
            QSet<QString> seen;
            for(const auto& item:mine)seen.insert(item.toObject().value("request").toString());
            auto reports=collected.value("reports").toArray(),audits=collected.value("audits").toArray();
            for(const auto& item:leases){
                const auto lease=item.toObject();
                if(!guard->myLease(state,lease))continue;
                const auto request=lease.value("request").toString();
                if(request.isEmpty()||seen.contains(request)){done({},"Work changed · retry");return;}
                seen.insert(request);mine.append(lease);
                const bool badReport=conflictingRows(state.value("reports").toArray(),lease,&reports);
                const bool badAudit=conflictingRows(state.value("audits").toArray(),lease,&audits);
                if(badReport||badAudit)conflicts.insert(request);
            }
            collected.insert("leases",mine);collected.insert("reports",reports);collected.insert("audits",audits);
            if(qint64(offset)+PageRows<total&&offset-first+PageRows<OwnWindow){
                guard->readWindow(first,offset+PageRows,generation,std::move(collected),std::move(done),std::move(conflicts));return;
            }
            guard->ownConflicts_=std::move(conflicts);
            done(std::move(collected),{});
        });
    }
    int returnOffset_{-1};QString returnId_; // Page shown before a point of the map led to another one.
    bool rowLayoutPending_{};
    // What the table's model really did, to draw again only when a cell changed (Alex, 22 Dec 2026).
    quint64 tableWrites_{},sortedWrites_{};int renders_{};
    // A presentation is first written on a loose cell; only the roles that differ reach the table's cell.
    static void adoptCell(QTableWidgetItem* to,const QTableWidgetItem& from){
        const bool look=to->data(Qt::ForegroundRole)!=from.data(Qt::ForegroundRole)||to->data(Qt::UserRole+2)!=from.data(Qt::UserRole+2)||
                        to->data(Qt::UserRole+3)!=from.data(Qt::UserRole+3)||to->icon().isNull()!=from.icon().isNull();
        for(const int role:{int(Qt::DisplayRole),int(Qt::ToolTipRole),int(Qt::ForegroundRole),int(Qt::TextAlignmentRole),int(Qt::AccessibleTextRole),int(Qt::UserRole+2),int(Qt::UserRole+3)})
            if(to->data(role)!=from.data(role))to->setData(role,from.data(role));
        if(look)to->setIcon(from.icon());
    }
    void compactRows(){
        rowLayoutPending_=false;if(!table_||!table_->rowCount())return;
        const auto metrics=table_->fontMetrics();const bool updates=table_->updatesEnabled();table_->setUpdatesEnabled(false);
        int fixed=0,interval=metrics.horizontalAdvance(table_->horizontalHeaderItem(1)->text())+20;
        for(int col=0;col<table_->columnCount();++col){if(col==1||table_->isColumnHidden(col))continue;
            int width=metrics.horizontalAdvance(table_->horizontalHeaderItem(col)->text())+20;
            for(int row=0;row<table_->rowCount();++row)width=std::max(width,table_->sizeHintForIndex(table_->model()->index(row,col)).width()+2);
            if(col>=8)width=std::max(width,34); // a rosette icon in the header
            table_->setColumnWidth(col,width);fixed+=width;
        }
        for(int row=0;row<table_->rowCount();++row){interval=std::max(interval,table_->sizeHintForIndex(table_->model()->index(row,1)).width()+2);table_->setRowHeight(row,std::max(24,metrics.lineSpacing()+8));}
        // The width left over is shared by the columns of text, so none of them leaves a hole (Alex, 7 and 20 Dec 2026).
        // Range start keeps the width of its text (Robert 20 Dec 2026, 22:02); Stage, Issued and Expires share the rest.
        table_->setColumnWidth(1,interval);const int spare=std::max(0,table_->viewport()->width()-fixed-interval);static constexpr int shared[]{4,5,6};
        for(int k=0;k<3;++k){const int col=shared[k];table_->setColumnWidth(col,table_->columnWidth(col)+spare/3+(k<spare%3));}
        table_->setUpdatesEnabled(updates);
    }
    void scheduleCompactRows(){
        if(rowLayoutPending_)return;
        rowLayoutPending_=true;QTimer::singleShot(0,this,[this]{compactRows();});
    }
    // A local submission is display evidence only. Older pages can omit audit
    // details, and an included report can also have source gateway_pending.
    static bool stagedReport(const QJsonObject& view,const QJsonObject& lease){
        if(lease.value("report_staged")!=true||lease.value("source")!="gateway_pending"||
           lease.value("miner_script").toString().isEmpty()||lease.value("audited").toBool()||
           lease.value("ticket_in_block").toBool()||lease.value("ticket_closed").toBool()||
           lease.contains("settlement_height")||lease.contains("commitment_height")||
           lease.contains("commitment_block")||!view.value("audits").isArray())return false;
        static const QRegularExpression digest("^[0-9a-f]{64}$");
        const auto root=lease.value("report_root").toString();
        if(root==QString(64,'0')||!digest.match(root).hasMatch())return false;
        const auto request=lease.value("request");
        // The list uses the owner's display key. An exact lookup can echo
        // the physical request instead, so the two IDs may also be equal.
        const auto physical=lease.value("ticket_request").toString(request.toString());
        if(!digest.match(request.toString()).hasMatch()||request==QString(64,'0')||
           !digest.match(physical).hasMatch()||physical==QString(64,'0'))return false;
        for(const auto& audit:view.value("audits").toArray())
            if(workRowForRequest(audit.toObject(),request))return false;
        bool found=false;
        for(const auto& entry:view.value("reports").toArray()){
            const auto report=entry.toObject();
            if(!workRowForRequest(report,request))continue;
            if(found||report.value("request_id")!=request||report.value("report_root")!=root||
               (report.contains("ticket_request")&&report.value("ticket_request")!=physical)||
               report.value("miner_script")!=lease.value("miner_script")||report.value("source")!="gateway_pending"||
               report.value("scientific_accepted")!=false||report.contains("commitment_height")||
               report.contains("commitment_block")||report.contains("height")||report.contains("block"))return false;
            found=true;
        }
        return found;
    }
    // A row with positive evidence of a different report is not a cache miss.
    // The detail reader accepts only an id. It cannot disambiguate these rows.
    bool pageConflict(const QString& id)const{
        if(mine_)return ownConflicts_.contains(id);
        for(const auto& item:snapshot_.value("leases").toArray()){
            const auto lease=item.toObject();
            if(lease.value("request").toString()!=id)continue;
            for(const auto* key:{"reports","audits"})
                if(conflictingRows(snapshot_.value(key).toArray(),lease))return true;
        }
        return false;
    }
    QJsonObject pageDetail(const QString& id)const{
        if(pageConflict(id))return {};
        if(!snapshot_.value("reports").isArray()||!snapshot_.value("audits").isArray())return {};
        for(const auto& item:snapshot_.value("leases").toArray())if(item.toObject().value("request").toString()==id){
            auto value=snapshot_;value.insert("leases",QJsonArray{item});bool report=false,audit=false;
            for(const auto* key:{"reports","audits"}){QJsonArray rows;for(const auto& row:snapshot_.value(key).toArray())if(workRowForLease(row.toObject(),item.toObject()))rows.append(row);if(QString::fromLatin1(key)=="reports")report=!rows.isEmpty();else audit=!rows.isEmpty();value.insert(key,rows);}
            // Empty page arrays can mean omitted details, not absent reports.
            if(item.toObject().contains("report_root")&&(!report||(!audit&&!stagedReport(value,item.toObject()))))return {};
            return value;
        }return {};
    }
    void remember(const QString& id,const QJsonObject& value){if(detailCache_.size()>=64&&!detailCache_.contains(id))detailCache_.erase(detailCache_.begin());detailCache_.insert(id,value);setProperty("pgn_ticket_detail_cache_size",detailCache_.size());}
    void prefetchNext(){
        if(prefetchBusy_||prefetch_.isEmpty()||!isVisible()||!activeExactNumber_.isEmpty())return;
        const auto id=prefetch_.takeFirst(),anchor=snapshot_.value("bestblockhash").toString();const auto generation=prefetchGeneration_;prefetchBusy_=true;const QPointer<NetworkWorkView> guard(this);
        detailReader_(id,[guard,id,anchor,generation](QJsonObject value,QString error){if(!guard)return;guard->prefetchBusy_=false;const auto leases=value.value("leases").toArray();if(error.isEmpty()&&generation==guard->prefetchGeneration_&&value.value("bestblockhash")==anchor&&guard->snapshot_.value("bestblockhash")==anchor&&leases.size()==1&&leases.first().toObject().value("request").toString()==id)guard->remember(id,value);QTimer::singleShot(0,guard,[guard]{if(guard)guard->prefetchNext();});});
    }
    void prefetchVisible(){
        ++prefetchGeneration_;prefetch_.clear();if(!isVisible()||!activeExactNumber_.isEmpty())return;
        const int first=std::max(0,table_->rowAt(0)),last=std::min(table_->rowCount(),first+8);
        for(int row=first;row<last;++row){const auto id=table_->item(row,0)->data(Qt::UserRole).toString();if(id==selectedId_||!pageDetail(id).isEmpty()||pageConflict(id))continue;const auto cached=detailCache_.value(id);if(!cached.isEmpty()&&cached.value("bestblockhash")==snapshot_.value("bestblockhash"))continue;prefetch_.append(id);}prefetchNext();
    }
    using TicketNumberReader=std::function<void(const QString&,Result,std::function<void(QJsonObject)>)>;
    TicketNumberReader numberReader_;
    // The verified header, identified by hash as well as height. A replacement
    // block can occupy a height while its predecessor's lookup is in flight.
    using BlockTimeReader=std::function<void(qint64,std::function<void(QString,qint64)>)>;
    BlockTimeReader blockTimeReader_;
    QHash<qint64,QPair<QString,qint64>> blockTimes_;
    QHash<qint64,QString> blockTimesPending_;
    QSet<QString> missingBlockTimes_;
    quint64 blockReaderGeneration_{};
    bool blockTimeRenderQueued_{};
    TicketIssuedPresentation issuedFor(const QJsonObject& lease,const QJsonObject& report,bool read){
        const auto height=ticketIssuedBoundRecord(lease,report);
        QString hash;
        if(height>0){
            if(report.value("commitment_height").toInteger()==height)hash=report.value("commitment_block").toString();
            if(hash.isEmpty()&&report.value("height").toInteger()==height)hash=report.value("block").toString();
        }
        const auto zone=localZone();
        if(hash.size()!=64)return ticketIssuedPresentation(lease,report,zone);
        const auto cached=blockTimes_.value(height);
        if(cached.first==hash)return ticketIssuedPresentation(lease,report,zone,{{height,cached.second}});
        if(read)requestBlockTime(height,hash);
        const auto result=blockTimes_.value(height); // The reader can also complete synchronously.
        if(result.first==hash)return ticketIssuedPresentation(lease,report,zone,{{height,result.second}});
        return ticketIssuedPresentation(lease,report,zone);
    }
    void requestBlockTime(qint64 height,const QString& hash){
        if(!blockTimeReader_||blockTimesPending_.value(height)==hash||missingBlockTimes_.contains(hash))return;
        if(blockTimesPending_.size()>=16&&!blockTimesPending_.contains(height))return;
        blockTimesPending_.insert(height,hash);
        const QPointer<NetworkWorkView> self(this);
        const auto generation=blockReaderGeneration_;
        blockTimeReader_(height,[self,height,hash,generation](QString observed,qint64 time){
            if(!self||generation!=self->blockReaderGeneration_||self->blockTimesPending_.value(height)!=hash)return;
            self->blockTimesPending_.remove(height);
            // A gateway can already know the replacement while the local Core is catching up.
            // Try each missing block only once per page read, even if it supplies many rows.
            if(time<=0||observed!=hash)self->missingBlockTimes_.insert(hash);
            else self->blockTimes_.insert(height,qMakePair(hash,time));
            if(self->blockTimeRenderQueued_)return;self->blockTimeRenderQueued_=true;
            QTimer::singleShot(0,self,[self]{
                if(!self)return;
                self->blockTimeRenderQueued_=false;
                self->render();
                self->refreshIssuedDetail();
            });
        });
    }
    // Alex 22 Dec 2026: the panel right of the table "reloads very, very violently" at each block. A new block now changes
    // its values in place: a row keeps its place while its name stays, and only a row that is no longer there goes. What
    // is open, chosen or scrolled stays as it was.
    static void adoptEvidenceRow(QTreeWidgetItem* to,const QTreeWidgetItem* from){
        for(int column=0;column<2;++column){
            const bool look=to->data(column,Qt::DisplayRole)!=from->data(column,Qt::DisplayRole)||to->data(column,Qt::ForegroundRole)!=from->data(column,Qt::ForegroundRole);
            for(const int role:{int(Qt::DisplayRole),int(Qt::UserRole),int(Qt::UserRole+1),int(Qt::ToolTipRole),int(Qt::FontRole),int(Qt::ForegroundRole)})
                if(to->data(column,role)!=from->data(column,role))to->setData(column,role,from->data(column,role));
            if(look||to->icon(column).isNull()!=from->icon(column).isNull())to->setIcon(column,from->icon(column));
        }
    }
    static void adoptEvidence(QTreeWidgetItem* to,const QTreeWidgetItem* from){
        int row=0;
        for(;row<from->childCount();++row){
            const auto* source=from->child(row);
            int match=-1;for(int at=row;at<to->childCount();++at)if(to->child(at)->text(0)==source->text(0)){match=at;break;}
            if(match<0){to->insertChild(row,source->clone());continue;}
            while(match>row){delete to->takeChild(row);--match;}
            adoptEvidenceRow(to->child(row),source);adoptEvidence(to->child(row),source);
        }
        while(to->childCount()>row)delete to->takeChild(row);
    }
    void refreshIssuedDetail(){
        const auto leases=selected_.value("leases").toArray(),reports=selected_.value("reports").toArray();
        if(leases.isEmpty()||reports.isEmpty()||selectedId_.isEmpty()||
           details_->property("pgn_evidence_id").toString()!=selectedId_)return;
        const auto lease=leases.first().toObject(),report=reports.first().toObject();
        if(!workRowForLease(report,lease))return;
        const auto issued=issuedFor(lease,report,false);
        for(int i=0;i<details_->topLevelItemCount();++i){
            auto* item=details_->topLevelItem(i);
            if(item->data(0,Qt::UserRole).toString()!="ticket-issued")continue;
            item->setText(0,issued.heading);item->setText(1,issued.text);item->setToolTip(1,issued.tooltip);
            break;
        }
    }
    WorkSearchIndicator* searchProgress_{};
    QJsonObject exactSnapshot_;
    QHash<QString,QJsonObject> exactTicketCache_;
    std::function<bool(const QJsonObject&)> ticketCacheAnchorValidator_;
    QString exactSnapshotNumber_,exactError_,activeExactNumber_;
    quint64 numberSearchGeneration_{};
    bool numberLookupBusy_{},numberLookupQueued_{};
    bool currentTicketSearchAnchor(const QJsonObject& state)const{
        const auto pageHeight=snapshot_.value("height").toInteger(-1),height=state.value("height").toInteger(-1);
        const auto pageTip=snapshot_.value("bestblockhash").toString(),tip=state.value("bestblockhash").toString();
        return !tip.isEmpty()&&(pageTip.isEmpty()||height>pageHeight||(height==pageHeight&&tip==pageTip));
    }
    QJsonObject cachedExactTicket(const QString& number)const{
        const auto value=exactTicketCache_.value(number);
        const auto tip=snapshot_.value("bestblockhash");
        if(tip.toString().isEmpty()||value.value("bestblockhash")!=tip||
           value.value("height")!=snapshot_.value("height")||
           value.value("genesis")!=snapshot_.value("genesis"))return {};
        if(ticketCacheAnchorValidator_&&!ticketCacheAnchorValidator_(snapshot_))return {};
        return value;
    }
    void readExactNumber(const QString& number,quint64 generation){
        if(generation!=numberSearchGeneration_)return;
        if(numberLookupBusy_){numberLookupQueued_=true;return;}
        numberLookupBusy_=true;
        const QPointer<NetworkWorkView> guard(this);
        numberReader_(number,[guard,number,generation](QJsonObject state,QString error){
            if(!guard)return;
            guard->numberLookupBusy_=false;
            if(generation==guard->numberSearchGeneration_){
                if(error.isEmpty()&&!guard->currentTicketSearchAnchor(state)){
                    error="Ticket lookup changed ledger snapshot · refresh work to retry";
                    state={};
                }
                const auto leases=state.value("leases").toArray();
                if(error.isEmpty()&&leases.size()==1&&leases.first().toObject().value("ticket_number")==number){
                    auto& cache=guard->exactTicketCache_;
                    if(cache.size()>=64&&!cache.contains(number))cache.erase(cache.begin());
                    cache.insert(number,state);
                }
                guard->exactSnapshot_=std::move(state);
                guard->exactSnapshotNumber_=number;
                guard->exactError_=std::move(error);
                guard->render();
                if(guard->table_->rowCount()&&guard->selectedId_.isEmpty())guard->table_->selectRow(0);
            }
            if(guard&&std::exchange(guard->numberLookupQueued_,false))
                guard->readExactNumber(exactWorkTicketNumber(guard->search_->text()),guard->numberSearchGeneration_);
        },[guard,generation](QJsonObject summary){
            if(!guard||generation!=guard->numberSearchGeneration_||!guard->currentTicketSearchAnchor(summary))return;
            guard->exactSnapshot_=std::move(summary);
            guard->render();
        });
    }
    bool retryDetail_{};
    void clearEvidence(){
        block_.clear();selected_={};
        details_->clear();details_->setProperty("pgn_evidence_id",QString{});
        details_->setHeaderLabels({"Evidence","Value"});
        setProperty("pgn_selected_ticket_evidence",QJsonObject{});
        sayBlock(ChooseFirst);copy_->setEnabled(false);
    }
    static constexpr const char* ChooseFirst="Choose a ticket in the table first: this opens the block that holds its report.";
    // The button that opens the block, and in its tooltip why it cannot yet.
    void sayBlock(const QString& why={}){
        openBlock_->setEnabled(why.isEmpty());openBlock_->setToolTip(why.isEmpty()?QString("Open the block that holds the report of this ticket"):why);
        openBlock_->setAccessibleDescription(openBlock_->toolTip());
    }
    void clearInspection(){
        ++selectionGeneration_;
        selectedId_.clear();seekRequest_.clear();revealRequested_=false;retryDetail_=false;evidenceAsked_.clear();
        clearEvidence();
    }
    void dismissSelection(){
        selectionDismissed_=true;
        clearInspection();
        table_->clearSelection();
        if(atlas_)atlas_->setSelected({});
        if(returnOffset_>=0)showPage(std::exchange(returnOffset_,-1));
    }
    void showPage(int offset){
        if(offset==offset_)return;
        // The page kept is the first one: the others are read once the node answers.
        if(!keptPage_.isEmpty()&&snapshot_==keptPage_){presentPages();return;}
        offset_=offset;
        presentPages();
        refresh();
    }
    // A page chosen by the user replaces any pending move to a selected ticket.
    void openPage(int page){
        returnOffset_=-1;revealRequested_=false;seekRequest_.clear();
        showPage(page*pageSpan());
    }
    void followTicket(int offset){
        if(offset!=offset_&&returnOffset_<0){returnOffset_=offset_;returnId_=selectedId_;}
        offset_=offset;search_->clear();setMine(false);showStages({});presentPages();refresh();
    }
    void setMine(bool mine){
        scope_->setMine(mine);
        if(mine==mine_)return;
        mine_=mine;resetScope();
    }
    void showStages(const QSet<QString>& hidden){
        if(hidden==hiddenStages_)return;
        hiddenStages_=hidden;
        stages_->present(hiddenStages_);
        const auto rowOf=[this](const QString& id){for(int row=0;row<table_->rowCount();++row)if(table_->item(row,0)->data(Qt::UserRole).toString()==id)return row;return -1;};
        const auto selected=selectedId_;const bool wasShown=!selected.isEmpty()&&rowOf(selected)>=0;
        render();
        // The panel never keeps the details of a ticket this click has just hidden.
        if(wasShown&&selectedId_==selected&&rowOf(selected)<0){selectionDismissed_=true;clearInspection();if(atlas_)atlas_->setSelected({});}
        if(isVisible())prefetchVisible();
    }
    void toggleStage(const QString& stage){
        auto hidden=hiddenStages_;
        if(!hidden.remove(stage))hidden.insert(stage);
        showStages(hidden);
    }
    bool partialTickets()const{
        return !snapshot_.contains("active_lease_count")&&snapshot_.contains("ticket_count_minimum");
    }
    qint64 totalTickets()const{
        if(partialTickets())return snapshot_.value("ticket_count_minimum").toInteger();
        return snapshot_.value("active_lease_count").toInteger(offset_+snapshot_.value("leases").toArray().size());
    }
    void presentPages(){
        const bool exactLookup=numberReader_&&!exactWorkTicketNumber(search_->text().trimmed()).isEmpty();
        const int span=pageSpan();
        const int pages=int(std::clamp<qint64>((totalTickets()+span-1)/span,1,2147483647/span));
        pager_->setPages(offset_/span,pages,!exactLookup&&!snapshot_.isEmpty());
        if(partialTickets()){
            pageTotal_->setText(QString("At least %L1 pages").arg(pages));
            return;
        }
        pageTotal_->setText(snapshot_.isEmpty()?QString{}:pages==1?QStringLiteral("1 page"):QString("%L1 pages").arg(pages));
    }
    void searchChanged(bool bypassExactCache=false){
        if(!bypassExactCache)selectionDismissed_=false;
        exactSnapshot_={};exactSnapshotNumber_.clear();exactError_.clear();
        if(numberReader_&&(!exactWorkTicketNumber(search_->text()).isEmpty()||
           !activeExactNumber_.isEmpty()))clearInspection();
        numberLookupQueued_=false;
        const auto generation=++numberSearchGeneration_;
        const auto number=exactWorkTicketNumber(search_->text());
        activeExactNumber_=number;
        if(numberReader_&&!number.isEmpty()){
            ++prefetchGeneration_;
            prefetch_.clear();
            for(const auto& entry:snapshot_.value("leases").toArray()){
                const auto lease=entry.toObject();
                if(lease.value("ticket_number")!=number)continue;
                const auto id=lease.value("request").toString();
                exactSnapshot_=pageDetail(id);
                // A number alone cannot resolve a contradiction on the current page.
                // Keep the search active for the next refresh. Do not revive an old
                // proof via the atlas, the number cache or an earlier async reply.
                if(exactSnapshot_.isEmpty()&&pageConflict(id)){
                    exactTicketCache_.remove(number);
                    exactSnapshotNumber_=number;
                    exactError_="Conflicting ticket evidence · refresh work";
                    render();
                    return;
                }
                break;
            }
            if(exactSnapshot_.isEmpty()&&!bypassExactCache)exactSnapshot_=cachedExactTicket(number);
            if(!exactSnapshot_.isEmpty())exactSnapshotNumber_=number;
            if(exactSnapshotNumber_.isEmpty())
                QTimer::singleShot(WorkTicketSearchDelayMs,this,[this,number,generation]{readExactNumber(number,generation);});
        }
        render();
        if(numberReader_&&!number.isEmpty()&&table_->rowCount()&&selectedId_.isEmpty())table_->selectRow(0);
    }
    void render(){
        setProperty("pgn_work_renders",++renders_);const auto writes=tableWrites_,sortedWrites=sortedWrites_;const int rowsBefore=table_->rowCount();
        const QSignalBlocker selectionGuard(table_);table_->setUpdatesEnabled(false);const bool sorting=table_->isSortingEnabled();table_->setSortingEnabled(false);
        const int scroll=table_->verticalScrollBar()->value();
        const auto query=search_->text().trimmed(),number=exactWorkTicketNumber(query);
        const bool exactReady=!number.isEmpty()&&exactSnapshotNumber_==number;
        const bool exactSummary=exactSnapshot_.value("ticket_search_summary").toBool()&&currentTicketSearchAnchor(exactSnapshot_);
        const auto display=pageWithGoldBlocks(exactReady||exactSummary?exactSnapshot_:snapshot_);
        const bool exactLookup=numberReader_&&!number.isEmpty();
        const auto visibleLeases=exactLookup&&!exactReady&&!exactSummary?QJsonArray{}:display.value("leases").toArray();
        QList<QJsonObject> leases;
        leases.reserve(visibleLeases.size());
        for(const auto& entry:visibleLeases)leases.append(entry.toObject());
        // The open tickets come first: when the first page has them all, what it tells is kept for the other pages and for
        // a ticket looked up alone. A larger network needs the next pages too (readOpenTickets).
        if(!exactLookup&&offset_==0&&wholeOpenList(visibleLeases,display.value("active_lease_count").toInteger(-1)))
            learnComputing(visibleLeases);
        // The chain gives the tickets of one block by number, so their hours went up and down: newest issue first
        // inside each block (Alex, 20 Dec 2026). The blocks keep their order; an unknown hour comes last.
        // The tickets that wait are one such group, whatever their colour: a node orders them by deadline, which a
        // report awaiting its audits does not carry, so it stood under older ones.
        // Alex 20 Dec 2026, 22:50: every ticket not settled yet is that one group, whatever its source (ticket 2010,
        // awaiting its audits at 22:44, stood under blue rows of 22:34-22:42).
        const auto settled=[](const QJsonObject& lease){return lease.value("source")!="gateway_pending"&&lease.value("settlement_height").toInteger(-1)>0;};
        const auto group=[&](const QJsonObject& lease){return settled(lease)?lease.value("settlement_height").toInteger(-1):qint64(0);};
        const auto hour=[](const QJsonObject& lease){const auto issued=lease.value("issued_time").toInteger();return issued>0?issued:lease.value("reported_time").toInteger();};
        for(auto from=leases.begin();from!=leases.end();){
            const auto block=group(*from);auto to=from+1;while(to!=leases.end()&&group(*to)==block)++to;
            if(block>=0)std::stable_sort(from,to,[&](const QJsonObject& a,const QJsonObject& b){return hour(a)>hour(b);});
            from=to;}
        // What moves is what changed in the same view (Alex, 24 Dec 2026).
        QHash<QString,qint64> issuedAt;for(const auto& lease:leases)issuedAt.insert(lease.value("request").toString(),lease.value("issued_time").toInteger());
        moves_->before(QStringList{QString::number(mine_),QString::number(offset_),query,QString::number(exactReady*2+exactSummary),QStringList(hiddenStages_.cbegin(),hiddenStages_.cend()).join(','),display.value("genesis").toString()}.join('/'),
                       (keptPage_.isEmpty()||snapshot_!=keptPage_)&&!(provisionalPage&&provisionalPage()),std::move(issuedAt));
        int renderedRows=0,withoutHour=0;QJsonArray railStages;
        // The reports and audits of each ticket are found once for the page. Every row read them all again, five times:
        // 50 000 rows read to draw 100 (Alex, 22 Dec 2026: the window held at each drawing).
        const auto allReports=display.value("reports").toArray(),allAudits=display.value("audits").toArray();const bool auditsGiven=display.value("audits").isArray();
        QHash<QString,QJsonArray> reportsOf,auditsOf;
        const auto byRequest=[](const QJsonArray& rows,QHash<QString,QJsonArray>& found){for(const auto& value:rows){const auto row=value.toObject();
            const auto id=row.value("request_id").toString(),ticket=row.value("ticket_request").toString();
            if(!id.isEmpty())found[id].append(value);if(!ticket.isEmpty()&&ticket!=id)found[ticket].append(value);}};
        byRequest(allReports,reportsOf);byRequest(allAudits,auditsOf);
        for(const auto& lease:leases){const auto ticketNumber=lease.value("ticket_number").toString();
            if(mine_&&!myLease(display,lease))continue;
            // Same rows, in the same order, as workRowForRequest keeps; a ticket without a request still reads them all.
            const auto requestKey=lease.value("request").toString();
            const auto ownReports=requestKey.isEmpty()?allReports:reportsOf.value(requestKey),ownAudits=requestKey.isEmpty()?allAudits:auditsOf.value(requestKey);
            if(!number.isEmpty()&&ticketNumber!=number)continue;
            const auto summaryStage=exactSummary?lease.value("stage").toString():QString{};
            QJsonObject auditState;for(const auto& check:ownAudits)if(workRowForLease(check.toObject(),lease)){auditState=check.toObject();break;}const bool submitted=exactSummary?summaryStage!="assigned":lease.contains("report_root");
            const bool audited=exactSummary?summaryStage=="audits_passed":
                lease.value("audited").toBool()||auditState.value("audited").toBool();
            // The rail shows each ticket of this page in the very stage its Stage cell shows: a finished ticket is
            // orange there too (Alex, 17 Dec 2026).
            const bool staged=!exactSummary&&auditsGiven&&stagedReport(QJsonObject{{"audits",ownAudits},{"reports",ownReports}},lease);
            const auto railStage=staged?QStringLiteral("pending_audits"):ticketStageForTicket(summaryStage,auditState,audited,submitted);
            // Told: by its miner through the node, or by the miner of this computer. Otherwise the turquoise is a deduction.
            const bool toldBegun=rangeBegun(lease)||(!begunHere_.isEmpty()&&myLease(display,lease)&&(begunHere_.contains(requestKey)||begunHere_.contains(lease.value("ticket_request").toString())));
            const auto legendKey=ticketLegendKey(summaryStage,auditState,audited,submitted,staged,
                toldBegun||(lease.value("started")!=QJsonValue(false)&&computing_.contains(heldTicket(lease))));
            bool knownStage=false;for(const auto* stage:pgn::wallet::AtlasStates)knownStage|=railStage==QLatin1String(stage);
            if(knownStage&&lease.value("start").isString()&&lease.value("end").isString())
                railStages.append(QJsonObject{{"request",lease.value("request")},{"ticket_number",ticketNumber},
                    {"start",lease.value("start")},{"end",lease.value("end")},{"stage",railStage},
                    // Committed audits and reserved tickets stay in their lane, in the colour of the Stage cell (Alex, 18 Dec 2026).
                    {"shade",legendKey=="audits_committed"||legendKey=="reserved"?legendKey:QString{}}});
            // A ticket asked for by its number always shows.
            if(number.isEmpty()&&hiddenStages_.contains(legendKey))continue;
            const auto id=lease.value("request").toString();
            if(number.isEmpty()&&!query.isEmpty()&&!id.contains(query,Qt::CaseInsensitive)&&
               !(QString("Ticket ")+ticketNumber).contains(query,Qt::CaseInsensitive)&&
               !lease.value("start").toString().contains(query)&&!lease.value("end").toString().contains(query)&&
               !lease.value("miner_script").toString().contains(query,Qt::CaseInsensitive))continue;
            const int row=renderedRows++;if(row>=table_->rowCount())table_->insertRow(row);const auto label=lease.value("ticket_number").toString();
            QJsonObject reportRow;for(const auto& report:ownReports)if(workRowForLease(report.toObject(),lease)){reportRow=report.toObject();break;}
            const auto issuedCell=issuedFor(lease,reportRow,true);
            const auto goldText=ticketGoldText(ticketGold(ownReports,lease));
            const auto& issued=issuedCell.text;if(lease.value("issued_time").toInteger()<=0&&issuedCell.text!=QString("Ledger record %1").arg(lease.value("issued").toInteger(-1)))++withoutHour;
            const auto deadlineText=ticketExpiryText(lease,localZone(),audited);
            const QStringList cells{label.isEmpty()?QStringLiteral("Ticket"):"Ticket "+label,ticketRangeStartText(lease.value("start").toString()),QString{},QString{},audited?"Audits passed":submitted?"Report submitted":"Assigned",issued,deadlineText};
            for(int col=0;col<cells.size();++col){auto* item=table_->item(row,col);const bool presented=col>=2&&col<=4;const bool changed=!item||(!presented&&item->text()!=cells[col]);if(!item){item=new WorkTableItem;table_->setItem(row,col,item);if(col==1||col>=5)item->setTextAlignment(Qt::AlignCenter);}if(changed)item->setText(cells[col]);
                auto flags=item->flags();
                flags.setFlag(Qt::ItemIsSelectable,!exactSummary);
                if(item->flags()!=flags)item->setFlags(flags);
                auto* sortable=static_cast<WorkTableItem*>(item);
                if(col==0)sortable->setNumber(ticketNumber);
                if(col==1)sortable->setNumber(lease.value("start").toString());
                if(item->data(Qt::UserRole).toString()!=id)item->setData(Qt::UserRole,id);auto tip="Exact request: "+lease.value("ticket_request").toString(id)+"\nOwned lower-prime interval: ["+lease.value("start").toString()+", "+lease.value("end").toString()+")";if(col==5)tip+="\n"+issuedCell.tooltip;
                if(col==0){if(!goldText.isEmpty())tip=goldText+"\n"+tip;
                    if(item->data(Qt::AccessibleDescriptionRole).toString()!=goldText)item->setData(Qt::AccessibleDescriptionRole,goldText);}
                if(!presented&&item->toolTip()!=tip)item->setToolTip(tip);
                if(col==4){QTableWidgetItem stage;presentAuditStatus(&stage,staged
                    ?stagedReportPresentation():legendKey=="reserved"?reservedTicketPresentation(lease,openSeen_.contains(heldTicket(lease)))
                    :legendKey=="assigned"&&!toldBegun?deducedSearchingPresentation()
                    :ticketAuditPresentation(summaryStage,auditState,audited,submitted));
                    if(stage.text()=="Assigned audits passed")stage.setText("Passed"); // the switch above says the same
                    adoptCell(item,stage);}
                if(col==4)if(auto* ticket=table_->item(row,0))if(const auto ink=item->foreground().color();ticket->data(ticketEdgeRole).value<QColor>()!=ink)ticket->setData(ticketEdgeRole,ink);
            }
            if(table_->columnCount()>7){auto* item=table_->item(row,7);if(!item){item=new WorkTableItem;table_->setItem(row,7,item);item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);}
                const auto paid=rewardsOfTicket(ticketNumber);const auto merit=paid.goldMerit<0?QString():QString::number(paid.goldMerit,'f',3);
                const auto text=merit.isEmpty()||!paid.goldGap?merit:QString("%1 · %2").arg(paid.goldGap).arg(merit); // never one without the other (Alex, 26 Dec 2026)
                // Robert 20 Dec 2026, 22:02: the merit and the rosettes in their own column, right of Range start.
                if(item->data(gapRosetteMeritRole).toString()!=text){item->setData(gapRosetteMeritRole,text);static_cast<WorkTableItem*>(item)->setNumber(merit);}
                if(const auto gold=table_->item(row,0)?table_->item(row,0)->data(Qt::AccessibleDescriptionRole).toString():QString();item->data(Qt::AccessibleDescriptionRole).toString()!=gold){item->setIcon(gold.isEmpty()?QIcon{}:gapRosetteIcon(MeritTier::Gold,false));item->setData(Qt::AccessibleDescriptionRole,gold);}
                {const auto tip=text.isEmpty()?(meritsRead_?QString("No Gold from this range"):QString("Gold merits are still being read from the chain")):QString("Best Gold of this range, gap and merit: %1 (Network › Blocks › Rewards lists every coin it was paid)").arg(text);
                    const auto waiting=waitingRosettes_.value(ticketNumber);const auto more=waitingText(waiting,settled(lease));const auto whole=more.isEmpty()?tip:tip+"\n"+more;if(item->toolTip()!=whole)item->setToolTip(whole);
                    QVariantList cells;if(!waiting.isEmpty())for(const int n:waiting)cells<<n;if(item->data(gapRosetteWaitingRole).toList()!=cells)item->setData(gapRosetteWaitingRole,cells);}
                if(item->data(Qt::UserRole).toString()!=id)item->setData(Qt::UserRole,id);auto flags=item->flags();flags.setFlag(Qt::ItemIsSelectable,!exactSummary);if(item->flags()!=flags)item->setFlags(flags);}
            if(table_->columnCount()>11){const auto counts=rewardsOfTicket(ticketNumber).counts;
                // One fixed place per colour (Alex 20 Dec, proposal A), in the rosettes column (Robert 20 Dec, 22:02).
                if(auto* ticket=table_->item(row,7)){QVariantList cells;for(int k=0;k<4;++k)cells<<counts.value(k);
                    if(ticket->data(gapRosetteCountsRole).toList()!=cells)ticket->setData(gapRosetteCountsRole,cells);}
                static const char* names[]{"Gold","Silver","Bronze","Rust"};
                for(int k=0;k<4;++k){auto* item=table_->item(row,8+k);if(!item){item=new WorkTableItem;table_->setItem(row,8+k,item);item->setTextAlignment(Qt::AlignCenter);}
                    const int n=counts.value(k);const auto text=n>0?QString::number(n):QString();
                    if(item->text()!=text){item->setText(text);static_cast<WorkTableItem*>(item)->setNumber(QString::number(n));}
                    const auto tip=n>0?QString("%1 %2 rosette%3 paid to this ticket").arg(n).arg(names[k]).arg(n>1?"s":""):QString("No %1 rosette paid to this ticket yet").arg(names[k]);
                    if(item->toolTip()!=tip)item->setToolTip(tip);
                    if(item->data(Qt::UserRole).toString()!=id)item->setData(Qt::UserRole,id);auto flags=item->flags();flags.setFlag(Qt::ItemIsSelectable,!exactSummary);if(item->flags()!=flags)item->setFlags(flags);}}
            for(int slot=0;slot<2;++slot){
                auto* item=table_->item(row,2+slot);QTableWidgetItem audit;
                presentAuditSlot(&audit,auditState,slot,submitted,staged?QStringLiteral("pending_audits"):railStage);
                if(staged)audit.setToolTip(QString("Audit %1: available to the next miners.").arg(slot+1));
                adoptCell(item,audit);
            }
        }
        askWaitingRosettes(display);
        rowsWithoutHour_=withoutHour;
        table_->setRowCount(renderedRows);
        if(atlas_)atlas_->setTableStages(railStages,display.value("genesis").toString(),
            !mine_&&number.isEmpty()&&query.isEmpty()&&hiddenStages_.isEmpty()&&offset_==0);
        // Sorting again re-lays every row out: only when a row came or went or a value of the sorted column changed.
        const bool touched=tableWrites_!=writes||rowsBefore!=renderedRows;
        if(sorting){if(touched&&(sortedWrites_!=sortedWrites||rowsBefore!=renderedRows))table_->setSortingEnabled(true);
            else{const QSignalBlocker quiet(table_->model());table_->setSortingEnabled(true);}}
        if(touched)compactRows();
        bool selectedVisible=false;for(int row=0;row<table_->rowCount();++row)if(table_->item(row,0)->data(Qt::UserRole).toString()==selectedId_){table_->selectRow(row);selectedVisible=true;break;}
        if(!selectedVisible)table_->clearSelection();
        table_->verticalScrollBar()->setValue(scroll);
        table_->setUpdatesEnabled(true);
        moves_->after();
        searchProgress_->setActive(exactLookup&&!exactReady&&renderedRows==0);
        presentPages();
        if(exactSummary)summary_->setFacts(QString("Loading details for Ticket %1…").arg(number));
        else if(exactLookup&&!exactReady)summary_->setFacts(QString("Looking up Ticket %1…").arg(number));
        else if(exactReady&&!exactError_.isEmpty()){summary_->setFacts(QString("Ticket %1 not read").arg(number),{},exactError_);}
        else if(mine_&&exactReady&&!renderedRows)summary_->setFacts("No matching own ticket");
        else if(mine_)summary_->setFacts(QString("%1 mine · rows %2–%3").arg(renderedRows)
            .arg(totalTickets()?offset_+1:0).arg(std::min<qint64>(qint64(offset_)+OwnWindow,totalTickets())));
        else if(exactReady&&leases.isEmpty())summary_->setFacts(QString("Ticket %1 not given out").arg(number));
        else if(partialTickets())
            summary_->setFacts(QString("At least %1 tickets on the network").arg(totalTickets()));
        else summary_->setFacts(hiddenStages_.isEmpty()&&query.isEmpty()?QString("%1 tickets on the network").arg(totalTickets()):QString("%1 shown · %2 tickets").arg(table_->rowCount()).arg(totalTickets()));
        if(stale_)tellStale();
        else if(!keptPage_.isEmpty()&&snapshot_==keptPage_&&!mine_&&query.isEmpty()&&hiddenStages_.isEmpty())tellKept();
        tellEmpty(exactLookup&&!exactReady?QString{}: // the search line is moving
            exactReady&&!exactError_.isEmpty()?NodePresence::plain(exactError_):
            mine_&&exactReady?QString("Ticket %1 is not one of yours.\nAll tickets looks for it on the whole network.").arg(number):
            exactReady?QString("Ticket %1 was not given to any miner yet.\nThe cross in the search field brings the list back.").arg(number):
            !query.isEmpty()?QString("Nothing on this page matches \u201c%1\u201d.\nA ticket number is looked up on the whole network.").arg(query):
            !hiddenStages_.isEmpty()?QString("No ticket of this page is at a stage you show.\nPress a stage above to show it again."):
            mine_?QString("No ticket of yours yet.\nStart mining in tab 01: each ticket you take shows here, with its two audits."):
            QString("No ticket yet on this network."));
        offerNearest(number,exactReady&&exactError_.isEmpty()&&!renderedRows);
    }
    // A ticket nobody has: the closest ones that exist are offered instead.
    NearestTickets* nearest_{};
    void offerNearest(const QString& number,bool absent){
        if(!absent){nearest_->clear();return;}
        QStringList here;
        for(const auto& entry:snapshot_.value("leases").toArray()){const auto lease=entry.toObject();if(!mine_||myLease(snapshot_,lease))here.append(lease.value("ticket_number").toString());}
        nearest_->offer(number,snapshot_.value("bestblockhash").toString(),here,mine_);
    }
    // An empty table says why it is empty and what to do.
    void tellEmpty(const QString& words){if(!tableHint_)return;tableHint_->setText(words);tableHint_->refresh();}
    // The first missing ticket opens only from a reading that still holds.
    void allowFirstMissing(){const auto number=coverage_->firstMissing();coverage_->openFirst->setEnabled(numberReader_&&!stale_&&!number.isEmpty()&&exactWorkTicketNumber(number)==number);}
    void openFirstMissing(){
        const auto number=coverage_->firstMissing();if(number.isEmpty())return;
        setMine(false);if(search_->text()==number)searchChanged(true);else search_->setText(number);
        table_->setFocus(Qt::OtherFocusReason);
    }
    // The band counts every confirmed ticket of the window under way (Alex, 25 Dec 2026). The page only knows the total and
    // the first hole: the node counts the window, once for each block. Until it answers the band keeps its last numbers, so
    // that its counters and its bar move together.
    struct WindowCount{QString block,start;qint64 tickets{-1};QVector<double> boxes{};bool read{};};
    // Two blocks without a count of their own: no figure rather than one that no longer moves.
    void missedCount(const QString& block){
        if(missedAt_==block)return;
        missedAt_=block;if(++missed_>=2)window_.tickets=-1;
    }
    // The share of the tickets confirmed in each box of the window.
    static QVector<double> boxShares(const QJsonObject& value){
        // By positions: a ticket that lies over two boxes counts in each one only for what it covers there.
        QVector<double> shares;
        for(const auto& one:value.value("bins").toArray()){
            const auto box=one.toObject();const auto span=pgn::wallet::atlasInteger(box.value("end"))-pgn::wallet::atlasInteger(box.value("start"));
            const auto done=pgn::wallet::atlasInteger(box.value("stages").toObject().value("audits_passed").toObject().value("positions"));
            // Never a full box while a position is missing, whatever the rounding.
            shares.append(span<=0||done<=0?0:done>=span?1.:std::min(done.convert_to<double>()/span.convert_to<double>(),.999));
        }
        // Another cut than the one asked, near the end of the domain: the bar stays plain.
        return shares.size()==ScientificCoveragePresentation::RangeBoxes?shares:QVector<double>{};
    }
    QString missedAt_;int missed_{};quint64 windowTurn_{};static constexpr int CountMs=4000;
    // block: the block this page describes. Boxes counted at another block could stand beside a front that has moved.
    void showBand(ScientificCoveragePresentation coverage,const QString& block={}){
        if(coverage.available&&coverage.rangeStart==window_.start){coverage.countRange(window_.tickets);if(coverage.rangeTickets>=0&&(block.isEmpty()||block==window_.block))coverage.rangeBoxes=window_.boxes;}
        coverage_->present(coverage);allowFirstMissing();
    }
    void presentBand(const ScientificCoveragePresentation& coverage,const QJsonObject& page){
        const auto genesis=page.value("genesis").toString(),block=page.value("bestblockhash").toString();
        if(window_.block.isEmpty()){
            const auto kept=QSettings().value(WindowKey).toStringList();
            if(kept.size()==4&&kept[0]==genesis&&kept[1]==block)window_={kept[1],kept[2],kept[3].toLongLong()};
        }
        // The count kept from the last session has no boxes: they are asked once.
        const bool known=window_.block==block&&window_.start==coverage.rangeStart&&window_.read,asked=windowAsked_==block+coverage.rangeStart;
        // The count of this very block is on its way: the band keeps its last numbers until it is there.
        if(asked&&coverage.available&&!coverage_->firstMissing().isEmpty())return;
        if(!coverage.available){windowAsked_.clear();++aroundTurn_;around_={};} // no late answer brings the figures back
        if(!coverage.available||!windowReader_||known||asked){showBand(coverage,block);return;}
        if(coverage_->firstMissing().isEmpty())showBand(coverage,block);
        const auto ask=block+coverage.rangeStart;windowAsked_=ask;const auto turn=++windowTurn_;const QPointer<NetworkWorkView> guard(this);
        // A count that takes too long holds nothing: the page goes on without it, and the next one asks again.
        QTimer::singleShot(CountMs,this,[this,turn,coverage,block]{if(windowTurn_!=turn||windowAsked_.isEmpty())return;windowAsked_.clear();missedCount(block);showBand(coverage,block);});
        windowReader_(coverage.rangeStart,coverage.rangeEnd,ScientificCoveragePresentation::RangeBoxes,[guard,turn,coverage,genesis,block,where=page.value("scientific_coverage").toObject()](QJsonObject value,QString error){
            if(!guard||guard->windowTurn_!=turn||guard->windowAsked_.isEmpty())return;
            guard->windowAsked_.clear();
            if(error.isEmpty())error=pgn::wallet::validateTicketAtlas(value,genesis,coverage.rangeStart,coverage.rangeEnd,ScientificCoveragePresentation::RangeBoxes);
            // A count that failed: the other figures go on beside the last one. A count made at a newer block than the page
            // would say more tickets than they do: the band keeps its last numbers, once, and the next page asks again.
            const bool exact=error.isEmpty()&&value.value("bestblockhash").toString()==block;
            const bool kept=!exact&&guard->window_.start==coverage.rangeStart&&guard->window_.tickets>=0;
            if(kept&&error.isEmpty()&&!std::exchange(guard->windowHeld_,true))return;
            if(exact){guard->windowHeld_=false;guard->missed_=0;}
            else if(kept)guard->missedCount(block);
            if(error.isEmpty()&&!kept&&(exact||guard->missed_<2)){
                const auto tickets=value.value("totals").toObject().value("audits_passed").toObject().value("tickets").toInteger(-1);
                guard->window_={exact?block:QString("-"),coverage.rangeStart,tickets,boxShares(value),true};
                if(exact)QSettings().setValue(WindowKey,QStringList{genesis,block,coverage.rangeStart,QString::number(tickets)});
            }
            guard->tellPiece(coverage,where,genesis);
        });
    }
    // The tickets around the first missing one, one by one (24A). Read again at each block, so that the day it is confirmed
    // the band shows what was done before and what is done now. Without them the band only slides its bar.
    struct Around{QString genesis;qint64 first{},missing{};pgn::wallet::AtlasInteger start,width;QVector<bool> done;};
    static constexpr int AroundTickets=26,AroundBefore=9;
    static std::optional<Around> aroundFirst(const QJsonObject& coverage,const QString& genesis,qint64 missing){
        try{
            Around at;at.genesis=genesis;at.missing=missing;at.width=pgn::wallet::atlasInteger(coverage.value("range_width"));
            const auto end=pgn::wallet::atlasInteger(coverage.value("contiguous_end"));if(missing<1||at.width<=0)return {};
            const auto before=std::min<qint64>(AroundBefore,missing-1);at.first=missing-before;at.start=end-at.width*before;return at;
        }catch(const std::exception&){return {};}
    }
    void readAround(const Around& at,std::function<void(QVector<bool>)> give){
        const auto text=[](const pgn::wallet::AtlasInteger& n){return QString::fromStdString(n.str());};
        const auto start=text(at.start),end=text(at.start+at.width*AroundTickets);const QPointer<NetworkWorkView> guard(this);
        windowReader_(start,end,AroundTickets,[guard,at,start,end,give=std::move(give)](QJsonObject value,QString error){
            if(!guard)return;
            if(error.isEmpty())error=pgn::wallet::validateTicketAtlas(value,at.genesis,start,end,AroundTickets);
            QVector<bool> done;
            if(error.isEmpty())for(const auto& one:value.value("bins").toArray()){
                const auto box=one.toObject();if(pgn::wallet::atlasInteger(box.value("end"))-pgn::wallet::atlasInteger(box.value("start"))!=at.width)break;
                done.append(box.value("stages").toObject().value("audits_passed").toObject().value("tickets").toInteger()>0);
            }
            give(done.size()==AroundTickets?done:QVector<bool>{});
        });
    }
    // One reading for each block, and none while nobody looks: what is done now is what was done before at the next block.
    void tellPiece(const ScientificCoveragePresentation& coverage,const QJsonObject& where,const QString& genesis){
        const auto turn=++aroundTurn_;const auto missing=coverage.firstMissing.toLongLong();
        if(!motion::Motion::possible(coverage_)){around_={};showBand(coverage);return;}
        const bool told=!around_.done.isEmpty()&&around_.genesis==genesis&&missing>around_.missing&&coverage_->firstMissing().toLongLong()==around_.missing;
        // The same tickets as long as the next hole is among them, with a few after it.
        const bool stays=!around_.done.isEmpty()&&around_.genesis==genesis&&missing>=around_.missing&&missing<around_.first+AroundTickets-AroundBefore;
        const auto at=told||stays?std::optional<Around>(around_):aroundFirst(where,genesis,missing);
        if(!told)showBand(coverage);
        if(!at)return;
        const QPointer<NetworkWorkView> guard(this);const auto old=*at;
        if(told)QTimer::singleShot(CountMs,this,[this,turn,coverage]{if(aroundTurn_!=turn||aroundRead_==turn)return;++aroundTurn_;around_={};showBand(coverage);});
        readAround(old,[guard,turn,old,coverage,told,stays,missing](QVector<bool> done){
            if(guard->aroundTurn_!=turn)return;
            guard->aroundRead_=turn;
            if(told&&!done.isEmpty())guard->coverage_->tell({old.first,old.done,done});
            guard->around_=old;guard->around_.missing=missing;guard->around_.done=!told||stays?done:QVector<bool>{};
            if(told)guard->showBand(coverage);
        });
    }
    Around around_;quint64 aroundTurn_{},aroundRead_{};
    static constexpr const char* WindowKey="network/window_tickets";
    WindowCount window_;bool windowHeld_{};QString windowAsked_;TicketAtlasView::Reader windowReader_;
    ScientificCoveragePresentation presentCoverage(const QJsonObject& page){
        const auto coverage=scientificCoveragePresentation(page);presentBand(coverage,page);
        // Robert 20 Dec 2026: the ticket bar opens a few tickets before the first missing one, not on the settled history.
        if(atlas_){std::optional<pgn::wallet::AtlasInteger> from;
            if(coverage.available)try{const auto value=page.value("scientific_coverage").toObject();
                const auto end=pgn::wallet::atlasInteger(value.value("contiguous_end")),width=pgn::wallet::atlasInteger(value.value("range_width")),origin=pgn::wallet::atlasInteger(value.value("origin"));
                // Nothing done from the first ticket up, but tickets done above it: the bar still opens at the first one.
                if(width>0&&(end>origin||value.value("validated_ranges").toInteger()>0))from=std::max(origin,pgn::wallet::AtlasInteger(end-width*SettledTicketsShown));}catch(const std::exception&){}
            atlas_->setSettledFrom(from);}
        return coverage;
    }
    // The band above the table, and the counters of tab 01.
    void presentNetwork(const QJsonObject& state,int page){
        const auto total=state.value("active_lease_count").toInteger(-1);
        const auto coverage=presentCoverage(state);
        if(onNetworkTicketCounts&&total>=0)onNetworkTicketCounts(total,coverage.confirmedTickets);
        if(onNetworkGoldState&&total>=0){
            // Tab 01 counts the miners of the grey rows of this same page (Alex, 22 Dec 2026: 1 miner there, 2 grey rows here).
            auto shown=state;if(page==0){const auto now=atWork(state.value("leases").toArray());shown.insert("active_miners",now.miners);shown.insert("active_workers",now.workers);}
            onNetworkGoldState(shown);}
        if(onChainTip)onChainTip(int(state.value("height").toInteger(-1)));
    }
    bool currentSelection(const QString& id,quint64 generation)const{
        return selectedId_==id&&selectionGeneration_==generation;
    }
    void seekTicketPage(const QString& id,quint64 generation,const QJsonObject& lease,int low,int high,int depth=0){
        if(!currentSelection(id,generation)||seekRequest_!=id)return;
        if(low>high||depth>20){seekRequest_.clear();presentStatus("Selected ticket details are available; its table page changed");return;}
        const int page=low+(high-low)/2;const QPointer<NetworkWorkView> guard(this);
        pageReader_(page*PageRows,[guard,id,generation,lease,low,high,page,depth](QJsonObject state,QString error)mutable{
            if(!guard||!guard->currentSelection(id,generation)||guard->seekRequest_!=id)return;
            if(!error.isEmpty()){guard->seekRequest_.clear();guard->presentStatus(error,true);return;}
            // An atlas jump is explicit navigation. Its first exact read
            // supplies the upper bound that the newest window cannot know.
            if(depth==0&&guard->partialTickets()){
                const auto total=state.value("active_lease_count").toInteger();
                if(total>0)high=int(std::min<qint64>((total-1)/PageRows,2147483647/PageRows));
            }
            const auto rows=state.value("leases").toArray();
            for(const auto& item:rows)if(item.toObject().value("request").toString()==id){guard->followTicket(page*PageRows);return;}
            if(rows.isEmpty()){guard->seekTicketPage(id,generation,lease,low,page-1,depth+1);return;}
            const bool liveFirst=state.value("work_order")=="live_then_confirmed";
            const auto before=[liveFirst](const QJsonObject& a,const QJsonObject& b){
                const bool aLive=a.value("source")=="gateway_pending",bLive=b.value("source")=="gateway_pending";
                if(liveFirst&&aLive!=bLive)return aLive;
                const auto height=[](const QJsonObject& row){return row.value("settlement_height").toInteger(row.value("issued").toInteger());};
                const auto x=height(a),y=height(b);
                return x!=y?x>y:pgn::booking::compareUnsigned(a.value("start").toString(),b.value("start").toString())<0;
            };
            if(before(lease,rows.first().toObject()))guard->seekTicketPage(id,generation,lease,low,page-1,depth+1);
            else if(before(rows.last().toObject(),lease))guard->seekTicketPage(id,generation,lease,page+1,high,depth+1);
            else{guard->seekRequest_.clear();guard->presentStatus("Selected ticket details are available; its table page changed");}
        });
    }
    bool revealSelectedRow(){
        if(!revealRequested_)return true;
        for(int row=0;row<table_->rowCount();++row)if(table_->item(row,0)->data(Qt::UserRole).toString()==selectedId_){const QSignalBlocker guard(table_);table_->selectRow(row);table_->scrollToItem(table_->item(row,0),QAbstractItemView::PositionAtCenter);seekRequest_.clear();revealRequested_=false;return true;}
        return false;
    }
    void inspect(const QString& id,const QString& atlasNumber={}){
        const auto exactLeases=exactSnapshot_.value("leases").toArray();
        const bool summary=exactSnapshot_.value("ticket_search_summary").toBool();
        if(!activeExactNumber_.isEmpty()&&exactSnapshotNumber_!=activeExactNumber_){
            const auto pending=[&](const QJsonValue& entry){
                const auto lease=entry.toObject();
                return lease.value("request")==id&&lease.value("ticket_number")==activeExactNumber_;
            };
            const auto page=snapshot_.value("leases").toArray();
            if(atlasNumber==activeExactNumber_||(!exactLeases.isEmpty()&&pending(exactLeases.first()))||
               std::any_of(page.cbegin(),page.cend(),pending)){
                revealRequested_=false;
                return;
            }
        }
        const bool changed=selectedId_!=id;
        const auto generation=++selectionGeneration_;
        retryDetail_=false;
        seekRequest_.clear();
        // A row chosen in the table means the user stays on the page a point led to.
        if(returnOffset_>=0&&id!=returnId_){if(revealRequested_)returnId_=id;else returnOffset_=-1;}
        selectedId_=id;
        selectionDismissed_=false;
        if(atlas_){
            QJsonObject ticket;
            for(const auto* page:{&snapshot_,&exactSnapshot_})for(const auto& item:page->value("leases").toArray())
                if(item.toObject().value("request")==id)ticket=item.toObject();
            atlas_->setSelected(id,ticket);
        }
        revealSelectedRow();
        const QPointer<NetworkWorkView> guard(this);
        if(changed){const QSignalBlocker guard(table_);table_->clearSelection();for(int row=0;row<table_->rowCount();++row)if(table_->item(row,0)->data(Qt::UserRole).toString()==id){table_->selectRow(row);break;}}
        if(changed){sayBlock("Reading this ticket\u2026");copy_->setEnabled(false);presentStatus("Reading report and audit details…");if(!detailCache_.contains(id)){details_->setUpdatesEnabled(false);details_->clear();details_->setProperty("pgn_evidence_id",QString{});for(const auto& item:snapshot_.value("leases").toArray()){const auto lease=item.toObject();if(lease.value("request").toString()!=id)continue;new QTreeWidgetItem(details_,{"Ticket",lease.value("ticket_number").toString()});new QTreeWidgetItem(details_,{"Owned interval","["+lease.value("start").toString()+", "+lease.value("end").toString()+")"});new QTreeWidgetItem(details_,{"Stage",lease.value("state").toString()});if(lease.contains("report_root"))new QTreeWidgetItem(details_,{"Report root",lease.value("report_root").toString()});break;}details_->setUpdatesEnabled(true);}}
        auto consume=[guard,id,generation](QJsonObject value,QString error){
            if(!guard||!guard->currentSelection(id,generation))return;
            if(!error.isEmpty()){guard->presentStatus(error,true);if(!guard->openBlock_->isEnabled())guard->sayBlock("This ticket could not be read for now. Refresh asks again.");return;}
            const auto reports=value.value("reports").toArray();
            guard->block_=reports.isEmpty()?QString{}:reports.first().toObject().value("block").toString();
            guard->sayBlock(!guard->block_.isEmpty()?QString{}:reports.isEmpty()?QString("This ticket has no report yet, so no block holds it.")
                :QString("The report of this ticket waits for its block. This button works once a block holds it."));
            guard->copy_->setEnabled(true);
            const auto old=guard->selected_;const bool same=guard->details_->property("pgn_evidence_id").toString()==id&&old.value("leases")==value.value("leases")&&old.value("reports")==value.value("reports")&&old.value("audits")==value.value("audits");guard->selected_=value;guard->setProperty("pgn_selected_ticket_evidence",value);if(!guard->revealSelectedRow()&&guard->seekRequest_!=id&&!value.value("leases").toArray().isEmpty()){guard->seekRequest_=id;
                const auto item=value.value("leases").toArray().first().toObject();
                const auto knownOffset=item.value("work_page_offset").toInt(-1);
                if(knownOffset>=0&&knownOffset/PageRows*PageRows!=guard->offset_){
                    guard->followTicket(knownOffset/PageRows*PageRows);
                }else{
                    const int total=std::max(1,int(guard->snapshot_.value("active_lease_count").toInteger()));
                    guard->seekTicketPage(id,generation,item,0,(total-1)/PageRows);
                }
            }if(same){guard->presentStatus(QString("Evidence verified at ledger record %1 · %2").arg(value.value("height").toInteger()).arg(value.value("bestblockhash").toString().left(12)));return;}const int scroll=guard->details_->verticalScrollBar()->value();guard->evidenceDraft_->clear();guard->setProperty("pgn_ticket_detail_rebuilds",guard->property("pgn_ticket_detail_rebuilds").toInt()+1);guard->details_->setProperty("pgn_evidence_id",id);const auto leases=value.value("leases").toArray();const auto lease=leases.isEmpty()?QJsonObject{}:leases.first().toObject();
            const bool staged=stagedReport(value,lease);
            const auto field=[guard](const QString& name,const QString& text){return new QTreeWidgetItem(guard->evidenceDraft_.get(),QStringList{name,text});};
            const auto first=lease.value("start").toString(),last=lease.value("end").toString();
                const auto coordinates=positionRangeFormats(first,last);
                field("Ticket request",lease.value("ticket_request").toString(id));
                if(lease.contains("audit_request"))field("Audit key",lease.value("audit_request").toString());
                if(lease.isEmpty())field("Lease","Ticket no longer leased");
                else {
                    field("Ticket",lease.value("ticket_number").toString());
                    if(coordinates.valid){
                        field("Owned interval","["+first+", "+last+")");
                        // A narrow panel never leaves "≈" or "×" alone at the end of a line.
                        const auto whole=[](QString text){return text.replace(QStringLiteral("≈ "),QStringLiteral("≈\u00a0")).replace(QStringLiteral(" × "),QStringLiteral("\u00a0×\u00a0"));};
                        field("Positions",whole(positionFormats(pgn::booking::subtractUnsigned(coordinates.end.exact,coordinates.start.exact)).inlineText()));
                        field("Start · scientific / binary",whole(coordinates.start.decimal+" · "+coordinates.start.binary));
                        field("End · scientific / binary",whole(coordinates.end.decimal+" · "+coordinates.end.binary));
                    }else field("Owned interval","Unavailable");
                    {const auto issued=guard->issuedFor(lease,reports.isEmpty()?QJsonObject{}:reports.first().toObject(),false);
                     auto* item=field(issued.heading,issued.text);
                     item->setData(0,Qt::UserRole,"ticket-issued");item->setToolTip(1,issued.tooltip);}
                    field(computeLeaseDeadlineHeading(lease),ticketDeadlineDetailText(lease));
                    if(const auto reported=lease.value("reported_time").toInteger();reported>0)
                        field("Report received (local)",localDateText(reported,true));
                    // Report status (Alex, 10 Dec 2026): the only time shown is E, the ticket's hour.
                    if(const auto deadline=lease.contains("report_root")?ticketHour(lease):0;lease.contains("report_root")){
                        bool audited=lease.value("audited").toBool();
                        for(const auto& check:value.value("audits").toArray())if(workRowForLease(check.toObject(),lease)&&check.toObject().value("audited").toBool())audited=true;
                        field("Report status",staged?QStringLiteral("Awaiting audits")
                            :lease.contains("settlement_height")?QStringLiteral("Settled")
                            :audited?QStringLiteral("Waiting for block · both audits passed, the next Gold block settles it")
                            :lease.value("ticket_closed").toBool()?QStringLiteral("Closed · its miner never filed the final receipt; its block stays in the chain")
                            :lease.value("ticket_in_block").toBool()?QStringLiteral("In a block · its other Golds settle when their audits pass")
                            :deadline>0?localDateText(deadline)+" · not audited by then, it returns to the pool"
                            :QStringLiteral("Awaiting audits"));
                    }
                    field("Owner signing script",lease.value("miner_script").toString());
                    field("Reward signing script",lease.value("reward_script").toString());
                }
                if(const auto name=publicReportName(value))field("Public discoverer name",*name);
                if(reports.isEmpty())field("Report","Not submitted");
            else {
                const auto report=reports.first().toObject();
                field("Immutable report root",report.value("report_root").toString());
                if(report.contains("commitment_height")) {
                    field("Report commitment",QString::number(report.value("commitment_height").toInteger()));
                    field("Report confirming block",report.value("commitment_block").toString());
                    if(report.contains("height")){
                        field("Audit confirmation",QString::number(report.value("height").toInteger()));
                        field("Audit confirming block",guard->block_);
                    }else field("Audit confirmation","Awaiting settlement");
                } else if(report.value("height").toInteger(-1)>=0&&!guard->block_.isEmpty()){
                    field("Report confirmation",QString::number(report.value("height").toInteger()));
                    field("Confirming block",guard->block_);
                }
            }
            const auto audits=value.value("audits").toArray();if(audits.isEmpty())field("Audits",staged?"No audit recorded":"Waiting for a committed report");else{const auto audit=audits.first().toObject();presentAuditStatus(field("Audit verdict",{}),auditReportPresentation(audit));const auto jobs=audit.value("jobs").toArray();if(jobs.isEmpty())field("Audit allocation","No auditor assigned");for(const auto& item:jobs){const auto job=item.toObject();auto* parent=field(QString("Audit %1 · attempt %2").arg(job.value("slot").toInt()+1).arg(job.value("attempt").toInt()+1),job.value("state").toString());presentAuditStatus(parent,auditStatusPresentation(job.value("state").toString()));new QTreeWidgetItem(parent,{"Auditor",job.value("actor").toString()});const auto leaseLine=auditAssignmentLeaseLine(job);new QTreeWidgetItem(parent,{leaseLine.first,leaseLine.second});for(const auto& r:job.value("ranges").toArray()){const auto range=r.toObject();positionRangeItem(parent,QString("Partition %1").arg(range.value("index").toInt()),range.value("start").toString(),range.value("end").toString(),true);}parent->setExpanded(true);}}
            {QString number,status;for(int i=0;i<guard->evidenceDraft_->topLevelItemCount();++i){auto* row=guard->evidenceDraft_->topLevelItem(i);if(row->text(0)=="Ticket")number=row->text(1);else if(row->text(0)=="Report status")status=row->text(1);}
             // The panel's title says what it is about (Alex, mockup v3.2): "Ticket 667 · Settled".
             const QStringList labels{number.isEmpty()?QStringLiteral("Evidence"):"Ticket "+number,status.isEmpty()?QStringLiteral("Value"):status.section(QStringLiteral(" · "),0,0)};
             if(guard->details_->headerItem()->text(0)!=labels[0]||guard->details_->headerItem()->text(1)!=labels[1])guard->details_->setHeaderLabels(labels);
             guard->details_->headerItem()->setToolTip(1,status);}
            guard->details_->setUpdatesEnabled(false);adoptEvidence(guard->details_->invisibleRootItem(),guard->evidenceDraft_->invisibleRootItem());guard->evidenceDraft_->clear();
            guard->details_->verticalScrollBar()->setValue(scroll);guard->details_->setUpdatesEnabled(true);guard->presentStatus(QString("Evidence verified at ledger record %1 · %2").arg(value.value("height").toInteger()).arg(value.value("bestblockhash").toString().left(12)));
        };
        // The atomic page already carries the matching reports and audit jobs.
        // Project one ticket from that same anchor instead of issuing N RPCs.
        const auto complete=!summary&&exactLeases.size()==1&&exactLeases.first().toObject().value("request")==id?exactSnapshot_:pageDetail(id);
        if(!complete.isEmpty()){consume(complete,{});return;}
        if(pageConflict(id)){
            detailCache_.remove(id);clearEvidence();
            presentStatus("Ticket evidence differs from this page · waiting for refresh",true);
            return;
        }
        const auto tip=snapshot_.value("bestblockhash").toString();
        const auto cached=detailCache_.value(id);
        if(!tip.isEmpty()&&cached.value("bestblockhash")==tip){consume(cached,{});return;}
        detailCache_.remove(id);
        // Same ticket, new block: what is shown stays until its new evidence is read (Alex, 22 Dec 2026).
        if(!selected_.isEmpty()&&changed)clearEvidence();
        // A ticket just chosen whose evidence must be read from the node: the Refresh button says so until it is here.
        // The same ticket read again at a new block stays silent, like the refresh of the table.
        if(changed)evidenceAsked_=id;
        detailReader_(id,[guard,id,generation,consume](QJsonObject value,QString error){
            if(guard&&guard->evidenceAsked_==id)guard->evidenceAsked_.clear();
            if(!guard||!guard->currentSelection(id,generation))return;
            const auto tip=guard->snapshot_.value("bestblockhash").toString();
            if(error.isEmpty()&&!tip.isEmpty()&&value.value("bestblockhash")!=tip){
                guard->clearEvidence();
                error="Ticket evidence is from a different block · waiting for refresh";
            }
            guard->retryDetail_=!error.isEmpty();
            if(error.isEmpty()){
                    const auto leases=value.value("leases").toArray();
                    if(leases.size()==1&&leases.first().toObject().value("request").toString()==id)
                        guard->remember(id,value);
                    else guard->detailCache_.remove(id);
                }
            consume(value,error);
        });
    }
    // The last page known stands in the table until the node answers; every reading goes on as if the table were empty.
    QJsonObject keptPage_;
    bool blank()const{return snapshot_.isEmpty()||snapshot_==keptPage_;}
    bool waitingHead_{};
    bool waitingForHead(const QJsonObject& page={}){
        waitingHead_=false;
        if(!blank()||!initialPageReady||initialPageReady(page))return false;
        waitingHead_=true;
        // A node that is not there is said in plain words; nothing keeps turning for it.
        const auto trouble=nodeTrouble?nodeTrouble():QString{};
        if(trouble.isEmpty()&&!snapshot_.isEmpty()){tellKept();return true;}
        summary_->setFacts(trouble.isEmpty()?QString("Waiting for the latest tickets"):QString(trouble).replace(", ",QString::fromUtf8(" \u00b7 ")),{},
            trouble.isEmpty()||snapshot_.isEmpty()?QString{}:QString("The last tickets known are shown."));
        tellEmpty(trouble.isEmpty()?QString("The tickets appear as soon as the node has the latest block."):trouble+".");
        return true;
    }
    // What was on the screen before closing: the same count, and the hour it was true under the pointer (Alex, 24 Dec 2026).
    void tellKept(){
        const auto at=snapshot_.value("seen_at").toInteger();const bool counted=snapshot_.contains("active_lease_count")||snapshot_.contains("ticket_count_minimum");
        summary_->setFacts((counted?QString(partialTickets()?"At least %1 tickets on the network":"%1 tickets on the network").arg(totalTickets()):QString("Last tickets known"))+QString::fromUtf8(" \u00b7 updating"),{},
            at>0?QString("Last tickets known, as of %1.").arg(dateText(at,localZone())):QString{});
    }
    // The rows on the screen are older than the last reading: said until one succeeds. A number looked up keeps its own words.
    bool stale_{};int failedReads_{};QString staleWhy_;
    void tellStale(){
        if(numberReader_&&!exactWorkTicketNumber(search_->text()).isEmpty())return;
        const auto trouble=nodeTrouble?nodeTrouble():QString{};
        summary_->setFacts(trouble.isEmpty()?QString::fromUtf8("Last tickets known \u00b7 trying again"):QString(trouble).replace(", ",QString::fromUtf8(" \u00b7 ")),{},
            trouble.isEmpty()?staleWhy_:QString("The last tickets known are shown."));
    }
    // What the tab is still reading, in the order it is needed. The first opening names every step until the last one is
    // done; later only what the user asked for is named, never the silent refresh every few seconds.
    static constexpr int OpeningLimitMs=120000; // an hour no node knows must not keep the button busy for ever
    bool opening_{true},asked_{},firstReadFailed_{};QElapsedTimer openedFor_;int rowsWithoutHour_{};QString rosetteStep_,evidenceAsked_;
    QString loadingStep(){
        if(blank()){
            if(mine_&&!known())return {};
            if(busy_&&(asked_||!firstReadFailed_))return "Reading tickets\u2026";
            asked_=false;
            // Nothing moves on the screen for a node that is absent or for a read that failed: both are tried again in silence.
            if(firstReadFailed_||(nodeTrouble&&!nodeTrouble().isEmpty()))return {};
            return waitingHead_?QString("Waiting for the node\u2026"):QString("Reading tickets\u2026");
        }
        if(!openedFor_.isValid())openedFor_.start();
        if(asked_&&busy_)return "Reading tickets\u2026";
        if(!evidenceAsked_.isEmpty()&&evidenceAsked_==selectedId_)return "Reading evidence\u2026";
        const bool late=openedFor_.hasExpired(OpeningLimitMs);
        if((opening_||asked_)&&(!blockTimesPending_.isEmpty()||(opening_&&!late&&rowsWithoutHour_>0)))return "Reading issue hours\u2026";
        asked_=false;
        if(!opening_)return {};
        if(!rosetteStep_.isEmpty())return rosetteStep_;
        if(!late&&rosettesExpected&&!meritsRead_)return "Reading rosettes\u2026";
        if(!late&&graphStep)if(const auto step=graphStep();!step.isEmpty())return step;
        opening_=false;
        return {};
    }
    // The tickets whose range this computer has been seen computing: their row says so without waiting for the node.
    QSet<QString> begunHere_;
    QSet<QString> computing_; // told by the tickets each miner holds (computingTickets)
    QSet<QString> openSeen_;  // the tickets of that whole list
    bool readingOpen_{};QElapsedTimer openRead_;
    static constexpr int OpenLimit=5000,OpenEveryMs=15000;
    void learnComputing(const QJsonArray& open){
        computing_=computingTickets(open);openSeen_.clear();
        // A ticket no longer held is forgotten: the same range may be given again later.
        QSet<QString> held;
        for(const auto& entry:open)if(const auto lease=entry.toObject();openTicket(lease)){held<<lease.value("request").toString()<<lease.value("ticket_request").toString();openSeen_<<heldTicket(lease);}
        begunHere_.intersect(held);
    }
    // More open tickets than one page: the next pages are read behind the table, one after the other, until a finished
    // ticket shows. Pages of two different moments are never put together.
    void readOpenTickets(const QJsonObject& first){
        const auto total=first.value("active_lease_count").toInteger(-1);const auto leases=first.value("leases").toArray();
        if(readingOpen_||mine_||offset_||total<0||wholeOpenList(leases,total)||(openRead_.isValid()&&!openRead_.hasExpired(OpenEveryMs)))return;
        readingOpen_=true;openRead_.start();nextOpenPage(first,leases);
    }
    void nextOpenPage(QJsonObject first,QJsonArray open){
        const QPointer<NetworkWorkView> guard(this);const int from=int(open.size());
        pageReader_(from,[guard,from,first=std::move(first),open=std::move(open)](QJsonObject page,QString error)mutable{
            if(!guard)return;
            const auto rows=page.value("leases").toArray();bool same=error.isEmpty()&&!rows.isEmpty();
            for(const auto* key:{"genesis","bestblockhash","active_lease_count","ticket_page_revision"})same&=page.value(key)==first.value(key);
            if(!same){guard->readingOpen_=false;return;} // the work changed meanwhile: the next reading starts again
            for(const auto& row:rows)open.append(row);
            if(wholeOpenList(rows,first.value("active_lease_count").toInteger()-from)){
                const auto before=std::tuple{guard->computing_,guard->openSeen_,guard->begunHere_};
                guard->readingOpen_=false;guard->learnComputing(open);
                if(before!=std::tuple{guard->computing_,guard->openSeen_,guard->begunHere_})guard->render();
                return;
            }
            if(from+rows.size()>=OpenLimit){guard->readingOpen_=false;return;}
            guard->nextOpenPage(std::move(first),std::move(open));
        });
    }
    void noteRunningHere(){
        const auto request=runningHere?runningHere():QString{};
        if(request.isEmpty()||begunHere_.contains(request))return;
        if(begunHere_.size()>=1000)begunHere_.clear();
        begunHere_.insert(request);
        if(!snapshot_.isEmpty())render();
    }
    bool refreshQueued_{};
    void queueRefresh(){
        if(refreshQueued_)return;
        refreshQueued_=true;
        QTimer::singleShot(0,this,[this]{refreshQueued_=false;refresh();});
    }
    void refresh(bool retryExact=false){
        // The rosettes found come from a file of this computer: they need no answer of the node either.
        if(busy_)return;if(waitingForHead()){if(!snapshot_.isEmpty())askWaitingRosettes(waitingPage_);return;}
        if(mine_&&!known()){summary_->setFacts("Mining identity unavailable");tellEmpty("Your mining identity is not known yet.\nIt comes with the first start of mining, in tab 01.");return;}
        busy_=true;auditRefreshPending_=false;lastPageRequest_.start();
        const int page=offset_;const auto generation=scopeGeneration_;
        const QPointer<NetworkWorkView> guard(this);
        readWindow(page,page,generation,{},[guard,page,generation,retryExact,oldConflicts=ownConflicts_](QJsonObject state,QString error){
        if(!guard)return;guard->busy_=false;
        if(page!=guard->offset_||generation!=guard->scopeGeneration_){guard->refresh();return;}
        if(!error.isEmpty()){
            guard->exactTicketCache_.clear();guard->presentStatus(error,true);guard->firstReadFailed_=guard->blank();
            if(guard->firstReadFailed_&&!guard->mine_)guard->summary_->setFacts(guard->snapshot_.isEmpty()?QString::fromUtf8("Tickets cannot be read yet \u00b7 trying again"):QString::fromUtf8("Last tickets known \u00b7 trying again"));
            if(guard->mine_&&guard->snapshot_.isEmpty())guard->summary_->setFacts("Retry My tickets");
            // The rows on the screen get old: told at once to who pressed Refresh or when the node is known to be gone,
            // else at the second failure in a row. One silent reading that fails says nothing.
            if(!guard->blank()&&(++guard->failedReads_>1||guard->asked_||(guard->nodeTrouble&&!guard->nodeTrouble().isEmpty()))){
                guard->stale_=true;guard->staleWhy_=NodePresence::plain(error);guard->tellStale();guard->allowFirstMissing();}
            return;
        }
        guard->firstReadFailed_=false;guard->failedReads_=0;
        const bool wasStale=guard->stale_;guard->stale_=false;
        const auto total=state.value("active_lease_count").toInteger(-1);
        if(guard->waitingForHead(state))return;
        if(page>0&&total>=0&&page>=total){
            // Work expired while this page was open: the last remaining page replaces it.
            const int span=guard->pageSpan();
            guard->offset_=total>0?int((total-1)/span)*span:0;guard->refresh();return;
        }
        const auto& previous=guard->snapshot_;
        const bool turned=guard->renderedOffset_!=page;
        const bool changed=turned||oldConflicts!=guard->ownConflicts_||previous.value("bestblockhash")!=state.value("bestblockhash")||
            previous.value("ticket_count_minimum")!=state.value("ticket_count_minimum")||
            previous.value("active_lease_count")!=state.value("active_lease_count")||previous.value("leases")!=state.value("leases")||
            previous.value("reports")!=state.value("reports")||previous.value("audits")!=state.value("audits");
        const bool tipOnly=changed&&!turned&&oldConflicts==guard->ownConflicts_&&
            previous.value("ticket_count_minimum")==state.value("ticket_count_minimum")&&previous.value("active_lease_count")==state.value("active_lease_count")&&
            previous.value("leases")==state.value("leases")&&previous.value("reports")==state.value("reports")&&previous.value("audits")==state.value("audits");
        // Gateway work can arrive, finish or expire while the Gold tip stays fixed.
        if(changed)guard->exactTicketCache_.clear();
        guard->snapshot_=state;guard->keptPage_={};guard->renderedOffset_=page;
        if(page==0){
            guard->scopeSnapshots_[guard->mine_]=state;guard->scopeConflicts_[guard->mine_]=guard->ownConflicts_;
            QJsonObject own;QSet<QString> conflicts;
            if(!guard->mine_&&guard->ownFromAll(state,own,conflicts)){guard->scopeSnapshots_[1]=own;guard->scopeConflicts_[1]=conflicts;}
        }
        if(!guard->mine_)guard->presentNetwork(state,page); // My tickets told it from the first of its pages
        const bool exact=guard->numberReader_&&!exactWorkTicketNumber(guard->search_->text()).isEmpty();
        const bool retryTimes=!guard->missingBlockTimes_.isEmpty();
        guard->missingBlockTimes_.clear();
        if(exact&&(changed||retryExact||wasStale))guard->searchChanged(true);
        // A new block that changes nothing on this page draws nothing again (Alex, 22 Dec 2026): its evidence is checked below.
        else if((changed&&!tipOnly)||retryTimes||wasStale)guard->render();
        // Rosettes reach this node after their report, while the rows stay the same (Alex, 22 Dec 2026).
        else if(!exact)guard->askWaitingRosettes(guard->waitingPage_);
        if(turned&&!exact)guard->table_->verticalScrollBar()->setValue(0);
        // No ticket is chosen for the reader: the table opens at its top with nothing selected (Alex, 23 Dec 2026). Only a
        // number searched for selects the ticket found.
        if(exact&&guard->selectedId_.isEmpty()&&!guard->selectionDismissed_&&guard->table_->rowCount())guard->table_->selectRow(0);
        else if(!exact&&(changed||guard->retryDetail_)&&!guard->selectedId_.isEmpty())guard->inspect(guard->selectedId_);
        if(!exact&&guard->isVisible())guard->prefetchVisible();
        if(page==0&&!exact)guard->readOpenTickets(state);
    });}

protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==table_->viewport()&&((event->type()==QEvent::Resize&&static_cast<QResizeEvent*>(event)->oldSize().width()!=static_cast<QResizeEvent*>(event)->size().width())||event->type()==QEvent::FontChange))scheduleCompactRows();
        if(watched==table_&&event->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape&&!selectedId_.isEmpty()){
            dismissSelection();
            return true;
        }
        if(watched==table_->viewport()&&event->type()==QEvent::MouseButtonPress&&!selectedId_.isEmpty()){
            const auto* click=static_cast<QMouseEvent*>(event);
            const auto row=table_->rowAt(click->position().toPoint().y());
            const auto* item=row<0?nullptr:table_->item(row,0);
            if(click->button()==Qt::LeftButton&&item&&item->isSelected()){
                dismissSelection();
                return true;
            }
        }
        return QWidget::eventFilter(watched,event);
    }
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);if(!content_)return;const auto orientation=width()>=1050?Qt::Horizontal:Qt::Vertical;if(content_->orientation()!=orientation){content_->setOrientation(orientation);content_->setSizes(orientation==Qt::Horizontal?QList<int>{850,420}:QList<int>{320,220});}}
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);queueRefresh();if(onShown)onShown();}
void presentStatus(const QString& text,bool error=false){status_->setText(status_->fontMetrics().elidedText(error?NodePresence::plain(text):text,Qt::ElideRight,statusSlot_->width()));status_->setToolTip(text);statusSlot_->setCurrentWidget(summary_);if(table_)table_->setToolTip(text);}
public:
    // Before the first answer of the node only: what it says replaces this page at once.
    void showKept(const QJsonObject& page){
        if(!snapshot_.isEmpty()||mine_||offset_!=0||page.value("leases").toArray().isEmpty())return;
        keptPage_=snapshot_=page;renderedOffset_=0;
        if(page.contains("scientific_coverage"))presentCoverage(page);
        render();
        tellKept();
    }
    void observeAuditRows(const QJsonArray& rows){
        if(rows==observedAuditRows_)return;
        observedAuditRows_=rows;
        auditRefreshPending_=true;
    }
    void setMiningIdentity(const QString& genesis,const QString& address){
        const auto script=pgn::social::segwitV0Script(address);
        if(ownGenesis_==genesis&&ownScript_==script)return;
        ownGenesis_=genesis;ownScript_=script;forgetOwn();
    }
    // My tickets are those of the person, whichever of their computers mines them.
    void setLinkedScripts(const QString& genesis,const QStringList& scripts){
        if(ownGenesis_==genesis&&linkedScripts_==scripts)return;
        ownGenesis_=genesis;linkedScripts_=scripts;forgetOwn();
    }
    void forgetOwn(){
        scopeSnapshots_[1]={};scopeConflicts_[1].clear();
        if(mine_)resetScope();
    }
    // Robert (13 Dec 2026): the best merit of the Golds each range gave, by ticket number, as the explorer's Rewards
    // reads them from the Gold blocks (read only). A ticket without a Gold keeps an empty cell.
    // Robert 18 + 20 Dec 2026: how many Gold, Silver, Bronze and Rust rosettes each ticket was paid, by ticket number.
    // Only the tickets of the page are asked, when they are drawn: a long chain changes nothing here (Alex 20 Dec 2026).
    std::function<TicketRewards(const QString&)> readTicketRewards;
    std::function<QList<qint64>(const QString&)> readGoldBlocks;  // by report request
    // The rosettes the rows shown found and are not paid yet: {Gold, Silver, Bronze, Rust} by ticket number, answered later.
    std::function<void(const QJsonArray&,std::function<void(QHash<QString,QList<int>>)>)> readWaitingRosettes;
    // The merits are read again at each block (cc4bee1a). Only the tickets of this page are read again, nothing is cleared
    // before their new values are in hand, and the table is drawn again only when one of them changed (Alex, 22 Dec 2026).
    void rewardsRead(){
        if(readRewardsBatch){askRewards();return;}
        const bool first=!meritsRead_;meritsRead_=true;
        QHash<QString,TicketRewards> rewards;QHash<QString,QList<qint64>> golds;
        for(const auto* page:{&snapshot_,&exactSnapshot_}){
            for(const auto& value:page->value("leases").toArray()){const auto number=value.toObject().value("ticket_number").toString();
                if(!number.isEmpty()&&!rewards.contains(number))rewards.insert(number,readTicketRewards?readTicketRewards(number):TicketRewards{});}
            if(readGoldBlocks)for(const auto& value:page->value("reports").toArray()){const auto report=value.toObject();const auto request=report.value("request_id").toString();
                if(report.value("gold").toBool()&&!request.isEmpty()&&!golds.contains(request))golds.insert(request,readGoldBlocks(request));}
        }
        bool changed=first;
        for(auto it=rewards.cbegin();!changed&&it!=rewards.cend();++it){const auto old=ticketRewards_.constFind(it.key());
            changed=old==ticketRewards_.cend()||old->counts!=it->counts||old->goldMerit!=it->goldMerit;}
        for(auto it=golds.cbegin();!changed&&it!=golds.cend();++it){const auto old=goldBlocks_.constFind(it.key());changed=old==goldBlocks_.cend()?!it->isEmpty():*old!=*it;}
        ticketRewards_=std::move(rewards);goldBlocks_=std::move(golds);waitingAsked_.clear();
        if(changed)render();else askWaitingRosettes(waitingPage_);
    }
    // Asks the Wallet explorer to read the Gold merits from the chain (Fable audit of lots 141-142).
    std::function<void()> onShown;
    // The tip of each page read: the merits and rosettes of the table follow the chain while this tab stays open.
    std::function<void(int)> onChainTip;
    // True on a full node, where the explorer reads the rosettes of every ticket from the chain.
    bool rosettesExpected{};
    // The step of the graph above the table, empty once it is drawn.
    std::function<QString()> graphStep;
    // The request of the ticket whose range this computer is computing now; empty otherwise.
    std::function<QString()> runningHere;
    // Why no ticket can come now, in plain words; empty while the node answers or starts.
    std::function<QString()> nodeTrouble;
    // True while the page comes from the Core alone, without the hours and the tickets under way: until the node's own
    // service answers, the first opening asks again after 2.5 s, not at the next ordinary refresh (20 s).
    std::function<bool()> provisionalPage;
    void setRosetteStep(const QString& step){rosetteStep_=step;}
    void setTicketNumberReader(TicketNumberReader reader){numberReader_=std::move(reader);allowFirstMissing();}
    void showTicketNumber(const QString& number){search_->setText(number);search_->setFocus();}
    void setBlockTimeReader(BlockTimeReader reader){++blockReaderGeneration_;blockTimeReader_=std::move(reader);blockTimes_.clear();blockTimesPending_.clear();missingBlockTimes_.clear();}
    void setTicketCacheAnchorValidator(std::function<bool(const QJsonObject&)> validator){
        ticketCacheAnchorValidator_=std::move(validator);
    }
    void prepareStartupMap(){if(atlas_)atlas_->prepareStartup();}
    QJsonObject auditProjection(const QJsonArray& audits,QWidget* surface)const{
        if(!atlas_)return {};
        // The framing made here is part of this very projection: it must not ask for another one. Before 30 Dec 2026 the
        // first framing called the projection back before it was recorded as done, again and again until the stack was
        // full, and Horizon closed by itself (Beta 153 to 156).
        atlas_->observeAuditExtent(audits,false);
        return atlas_->auditProjection(audits,surface);
    }
    void resetAuditLayout(){if(!workspace_||workspace_->count()<2)return;QList<int> sizes;for(int i=0;i<workspace_->count();++i)sizes.append(0);sizes[0]=290;sizes.last()=std::max(1,workspace_->height()-290-(workspace_->count()-1)*workspace_->handleWidth());workspace_->setSizes(sizes);}
    void atlasCommand(const QJsonObject& command){if(command.value("action")=="reset_layout"){resetAuditLayout();return;}
        if(command.value("reset_split").toBool())resetAuditLayout(); // the bar's reset arrow (Alex, 22 Dec 2026)
        if(atlas_)atlas_->embeddedCommand(command);}
    void setAuditAnimation(QWidget* view){if(!view)return;workspace_->insertWidget(0,view);
#if defined(Q_OS_WIN) || defined(PGN_LINUX_NUMBER_LENS)
        if(atlas_)atlas_->embed();workspace_->setStretchFactor(0,0);workspace_->setStretchFactor(workspace_->count()-1,1);workspace_->setSizes({290,0,600});
#else
        workspace_->setStretchFactor(0,0);workspace_->setStretchFactor(1,0);workspace_->setStretchFactor(2,1);workspace_->setSizes({240,190,500});
#endif
    }
    NetworkWorkView(PageReader pageReader,DetailReader details,QWidget* parent=nullptr,TicketAtlasView::Reader atlas={}):QWidget(parent),pageReader_(std::move(pageReader)),detailReader_(std::move(details)){
        setObjectName("pgn-network-work-explorer");auto* box=new QVBoxLayout(this);box->setContentsMargins(18,14,18,10);coverage_=new CoverageBanner;coverage_->setObjectName("pgn-scientific-coverage");coverage_->setAccessibleName("Scientific coverage");box->addWidget(coverage_);search_=new QLineEdit;search_->setObjectName("pgn-work-ticket-search");search_->setPlaceholderText("Find a ticket number");search_->setToolTip("A ticket number is looked up on the whole network; any other text filters this page");search_->setClearButtonEnabled(true);search_->setMaximumWidth(320);search_->setFixedHeight(28);
        search_->setStyleSheet("QLineEdit#pgn-work-ticket-search{background:#041418;border:1px solid #1d4b52;border-radius:8px;color:#e8fffb;padding:0 10px;font:12px 'Segoe UI';min-height:0;} QLineEdit#pgn-work-ticket-search:focus{border-color:#4bc9b0;}");
        auto* refreshButton=new QPushButton("Refresh");refreshButton->setObjectName("pgn-work-refresh");
        dressRefreshButton(refreshButton);
        search_->addAction(searchGlass(),QLineEdit::LeadingPosition);
        scope_=new TicketScope;scope_->onScope=[this](bool mine){setMine(mine);};status_=new QLabel("Connecting to verified network work…");summary_=new FactLine;summary_->setObjectName("pgn-work-summary");summary_->setWordWrap(true);status_->hide();status_->setStyleSheet("color:#edc17c;font:12px 'Segoe UI';");summary_->setStyleSheet("color:#a3c2c4;font:12px 'Segoe UI';");summary_->setWordWrap(false);summary_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        workspace_=new QSplitter(Qt::Vertical);workspace_->setObjectName("pgn-network-map-split");workspace_->setChildrenCollapsible(false);workspace_->setHandleWidth(6);
        const auto nearestReader=atlas;windowReader_=atlas;
        if(atlas){atlas_=new TicketAtlasView(std::move(atlas));atlas_->inspect=[this](const QString& id,const QString& number){revealRequested_=true;inspect(id,number);};atlas_->dismiss=[this]{dismissSelection();};atlas_->onViewportChanged=[this]{if(onAtlasProjectionChanged)onAtlasProjectionChanged();};workspace_->addWidget(atlas_);}
        content_=new QSplitter(Qt::Horizontal);content_->setObjectName("pgn-network-evidence-split");content_->setChildrenCollapsible(false);content_->setHandleWidth(6);workspace_->addWidget(content_);box->addWidget(workspace_,1);
        table_=new QTableWidget(0,7);table_->setObjectName("pgn-network-ticket-table");tableHint_=new EmptyHint(table_,"The tickets appear as soon as the node answers.");
        nearest_=new NearestTickets(table_->viewport(),tableHint_,nearestReader);nearest_->onTicket=[this](const QString& number){search_->setText(number);};
        connect(coverage_->openFirst,&QPushButton::clicked,this,[this]{openFirstMissing();});
        connect(table_->model(),&QAbstractItemModel::dataChanged,this,[this](const QModelIndex& from,const QModelIndex& to){++tableWrites_;
            const int sorted=table_->horizontalHeader()->sortIndicatorSection();if(sorted>=from.column()&&sorted<=to.column())++sortedWrites_;});
        // One by one: under Windows a constant list of signals holds the address of this program's import, which Qt does not know.
        const auto rowsChanged=[this]{++tableWrites_;++sortedWrites_;};
        connect(table_->model(),&QAbstractItemModel::rowsInserted,this,rowsChanged);
        connect(table_->model(),&QAbstractItemModel::rowsRemoved,this,rowsChanged);
moves_=new TicketTableMotion(table_);moves_->coinsRead=[this](const QString& number){return ticketRewards_.contains(number);};
searchProgress_=new WorkSearchIndicator(table_->viewport());searchProgress_->setObjectName("pgn-work-search-progress");table_->setHorizontalHeaderLabels({"Ticket","Owned interval","Audit 1","Audit 2","Stage","Issued","Expires"});table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);table_->verticalHeader()->setMinimumSectionSize(22);table_->verticalHeader()->hide();table_->setWordWrap(false);table_->setItemDelegateForColumn(0,new GapRosetteDelegate(table_));{const int badge=std::clamp(table_->verticalHeader()->defaultSectionSize()-2,10,20);table_->setIconSize({std::max(9,badge*24/28),badge});}table_->setItemDelegateForColumn(2,new AuditSlotDelegate(table_));table_->setItemDelegateForColumn(3,new AuditSlotDelegate(table_));table_->installEventFilter(this);table_->viewport()->installEventFilter(this);table_->setSelectionBehavior(QAbstractItemView::SelectRows);table_->setSelectionMode(QAbstractItemView::SingleSelection);table_->setAlternatingRowColors(true);table_->setShowGrid(false);table_->verticalHeader()->setDefaultSectionSize(24);table_->horizontalHeader()->setFixedHeight(28);table_->setItemDelegateForColumn(4,new TicketStageDelegate(table_));table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        // Same look as the first tab's tables (Alex, 13 Dec 2026): rounded frame, no grid, alternate rows, a short readable header.
        table_->setStyleSheet("QTableWidget#pgn-network-ticket-table{font:12px 'Segoe UI';background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;border:1px solid #17434d;border-top:0;border-bottom-left-radius:10px;border-bottom-right-radius:10px;selection-background-color:#1c525b;selection-color:#ffffff;} QTableWidget#pgn-network-ticket-table QHeaderView{background:#0a2a30;} QTableWidget#pgn-network-ticket-table QHeaderView::section{font:600 12px 'Segoe UI';color:#8fc9c4;background:#0a2a30;border:0;border-top:1px solid #17434d;border-right:1px solid #1d4b52;border-bottom:1px solid #2b6f78;padding:2px 8px;} QTableWidget#pgn-network-ticket-table QHeaderView::section:last{border-right:0;} QTableWidget#pgn-network-ticket-table::item{padding:0px 6px;} QTableWidget#pgn-network-ticket-table::item:selected,QTableWidget#pgn-network-ticket-table::item:selected:!active{background-color:#1c525b;color:#ffffff;border-top:1px solid #5be3cc;border-bottom:1px solid #5be3cc;}");table_->setEditTriggers(QAbstractItemView::NoEditTriggers);table_->setMinimumSize(300,216);auto* tablePanel=new QWidget;tablePanel->setObjectName("pgn-network-table-panel");auto* tableBox=new QVBoxLayout(tablePanel);tableBox->setContentsMargins(0,0,0,0);tableBox->setSpacing(0);statusSlot_=new QStackedWidget;statusSlot_->setObjectName("pgn-network-status-slot");statusSlot_->setFixedSize(190,22);status_->setObjectName("pgn-network-work-status");status_->setWordWrap(false);statusSlot_->addWidget(summary_);statusSlot_->addWidget(status_);
        // One block (Alex, 20 Dec 2026): what to look for, whose tickets, which stages, then the rows.
        auto* bar=new QFrame;bar->setObjectName("pgn-work-table-bar");bar->setStyleSheet("#pgn-work-table-bar{background:#0a2a30;border:1px solid #17434d;border-bottom:0;border-top-left-radius:10px;border-top-right-radius:10px;} #pgn-work-table-bar QLabel,#pgn-network-status-slot,#pgn-network-state-legend{background:transparent;}");
        auto* lines=new QVBoxLayout(bar);lines->setSpacing(6);auto* top=new QHBoxLayout;top->setSpacing(10);fold_=new FoldChevron;top->addWidget(fold_);top->addWidget(search_,100);top->addWidget(scope_);top->addStretch(1);top->addWidget(statusSlot_);top->addStretch(0);top->addWidget(refreshButton);lines->addLayout(top);
        stages_=new StageSwitches;stages_->onToggle=[this](const QString& stage){toggleStage(stage);};lines->addWidget(stages_);tableBox->addWidget(bar);tableBox->addWidget(table_,1);content_->addWidget(tablePanel);
        // Alex 22 Dec 2026: the filters fold away behind the chevron, and stay folded the next time.
        filterLines_=lines;filterTop_=top;fold_->setChecked(QSettings().value("network-work/filters-folded").toBool());foldFilters(fold_->isChecked(),false);
        connect(fold_,&QToolButton::toggled,this,[this](bool folded){foldFilters(folded,true);});
        details_=new openPart::Tree;details_->setObjectName("pgn-network-ticket-evidence");details_->setHeaderLabels({"Evidence","Value"});details_->setColumnWidth(0,175);details_->setWordWrap(true);details_->setTextElideMode(Qt::ElideNone);details_->setUniformRowHeights(false);details_->setMinimumSize(280,140);details_->setStyleSheet("QTreeWidget{font:12px 'Segoe UI';} QTreeWidget::item{padding:1px 1px;}");details_->setIndentation(12);
        // The eye goes first to what a beginner needs (Alex, 13 Dec 2026): the ticket, its stage, the audits and who ran
        // them stand out; long proofs and hashes stay readable but quiet.
        evidenceDraft_=std::make_unique<QTreeWidget>();evidenceDraft_->setColumnCount(2);
        const auto styleEvidence=[](QTreeWidget* tree,const QModelIndex& parent,int first,int last){
            for(int row=first;row<=last;++row){
                auto* item=parent.isValid()?tree->itemFromIndex(parent)->child(row):tree->topLevelItem(row);
                // A row written in the draft comes styled; its look is kept as it is.
                if(!item||item->data(0,Qt::UserRole+1).toBool())continue;
                item->setData(0,Qt::UserRole+1,true);
                const auto name=item->text(0),value=item->text(1);
                static const QStringList key{"Ticket","Stage","Owned interval","Audit 1","Audit 2","Auditor","Owner","Miner","Result"};
                // "Audit key" and "Audit confirming block" are proofs before they are audits.
                const bool proof=isProofValue(value);
                if(key.contains(name)||(name.startsWith("Audit")&&!proof)){auto font=item->font(0);font.setBold(true);item->setFont(0,font);item->setFont(1,font);
                    item->setForeground(0,QColor("#9fd8cf"));item->setForeground(1,QColor("#e8fffb"));}
                else if(proof){item->setForeground(0,QColor("#6f9296"));item->setForeground(1,QColor("#6f9296"));
                    // Never cut (Alex, 13 Dec 2026): a long proof goes on to the next line (EvidenceValueDelegate).
                    item->setData(1,Qt::UserRole,value);item->setToolTip(1,value);}
                else if(parent.isValid())item->setForeground(0,QColor("#8aa7ab"));
            }
        };
        for(auto* tree:{details_,evidenceDraft_.get()})
            connect(tree->model(),&QAbstractItemModel::rowsInserted,tree,[tree,styleEvidence](const QModelIndex& parent,int first,int last){styleEvidence(tree,parent,first,last);});
        // The names grow like the values, and the second column never goes beyond the right edge of a narrow panel.
        details_->setItemDelegateForColumn(0,new EvidenceValueDelegate(details_,0));details_->header()->setMinimumSectionSize(40);
        // Rows that grow bring the vertical bar after the columns were laid out: the values then take the width that is left.
        connect(details_->horizontalScrollBar(),&QScrollBar::rangeChanged,details_,[this](int,int beyond){
            auto* header=details_->header();
            if(beyond>0)header->resizeSection(1,qMax(header->minimumSectionSize(),details_->viewport()->width()-header->sectionSize(0)));
        },Qt::QueuedConnection);
        details_->setItemDelegateForColumn(1,new EvidenceValueDelegate(details_,1));
        new EmptyHint(details_,"Choose a ticket in the table: its range, its report, its Gold and its two audits show here.\nEsc or a second click closes it.");
        content_->addWidget(details_);content_->setStretchFactor(0,2);content_->setStretchFactor(1,1);content_->setSizes({850,420});if(atlas_){workspace_->setStretchFactor(0,0);workspace_->setStretchFactor(1,1);workspace_->setSizes({200,650});}
        // Alex 22 Dec 2026: the pager is centred under the table, thinner, and a field replaces each "…". The count of pages
        // on the left is gone: the last page number says it. Its text stays, unseen, for the checks that read it.
        pager_=new TablePager;pager_->setObjectName("pgn-work-pager");pager_->setCompact(22);pager_->setGapFields(true);pager_->onPage=[this](int page){openPage(page);};
        auto* footer=new TableFooter(tablePanel,pager_);
        pageTotal_=new QLabel(footer);pageTotal_->setObjectName("pgn-work-page-total");pageTotal_->hide();
        openBlock_=new QPushButton("Open block");copy_=new QPushButton("Copy evidence");auto* audits=new QPushButton("Audit explorer");
        for(auto* b:{openBlock_,copy_,audits}){
            b->setStyleSheet("QPushButton{min-height:0;min-width:0;background:transparent;color:#a9d8d2;border:1px solid #23525a;border-radius:5px;padding:3px 10px;font:12px 'Segoe UI';}"
                             "QPushButton:hover{background:#0d3a40;color:#ffffff;border-color:#4bc9b0;} QPushButton:pressed{background:#082d31;}"
                             "QPushButton:disabled{color:#3c5d64;border-color:#163239;background:transparent;}");
            b->setFixedHeight(pager_->sizeHint().height());footer->addAction(b);
        }
        box->addWidget(footer);sayBlock(ChooseFirst);copy_->setEnabled(false);
        connect(table_->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{prefetchVisible();});
        auto* header=table_->horizontalHeader();
        header->setSectionsClickable(true);
        header->setSortIndicatorClearable(true);
        header->setSortIndicator(-1,Qt::AscendingOrder);
        // Robert (13 Dec 2026): where the range starts, and the best merit of the Golds it gave.
        table_->horizontalHeaderItem(1)->setText("Range start");table_->setColumnCount(8);table_->setHorizontalHeaderItem(7,new QTableWidgetItem("Gold merit"));table_->horizontalHeaderItem(7)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
        // Robert 20 Dec 2026, 22:02: Range start next to the ticket number, the merit and rosettes to its right.
        table_->horizontalHeaderItem(7)->setText("Rosettes");table_->horizontalHeaderItem(7)->setTextAlignment(Qt::AlignCenter);table_->setItemDelegateForColumn(7,new GapRosetteDelegate(table_));
        // Robert 18 + 20 Dec 2026: four rosette columns before Audit 1, the count each ticket was paid (icons as in the explorer).
        table_->setColumnCount(12);{const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};const char* names[]{"Gold","Silver","Bronze","Rust"};
            for(int k=0;k<4;++k){auto* head=new QTableWidgetItem(gapRosetteIcon(tiers[k],false),{});head->setToolTip(QString("%1 rosettes paid to this ticket").arg(names[k]));table_->setHorizontalHeaderItem(8+k,head);
                header->moveSection(header->visualIndex(8+k),2+k);table_->setColumnHidden(8+k,true);}} // drawn in the Rosettes cell
        header->moveSection(header->visualIndex(7),2);
        for(const int col:{1,2,3,5,6})table_->horizontalHeaderItem(col)->setTextAlignment(Qt::AlignCenter);
        table_->setSortingEnabled(true);
        for(int col=0;col<table_->columnCount();++col)
            table_->horizontalHeaderItem(col)->setToolTip("Click to sort this page. Cycle again to return to recent work.");
        connect(header,&QHeaderView::sortIndicatorChanged,this,[this](int column,Qt::SortOrder){
            if(column<0)render();
        });
        connect(search_,&QLineEdit::textChanged,this,[this]{searchChanged();});connect(refreshButton,&QPushButton::clicked,this,[this]{asked_=true;refresh(true);});new LoadingOutline(refreshButton,[this]{return loadingStep();});connect(table_,&QTableWidget::itemSelectionChanged,this,[this]{
            if(numberReader_&&!activeExactNumber_.isEmpty()&&exactSnapshotNumber_!=activeExactNumber_)return;
            const auto rows=table_->selectionModel()->selectedRows();if(!rows.isEmpty())if(auto* item=table_->item(rows.first().row(),0))inspect(item->data(Qt::UserRole).toString());});connect(openBlock_,&QPushButton::clicked,this,[this]{if(onOpenBlock)onOpenBlock(block_);});connect(audits,&QPushButton::clicked,this,[this]{if(onOpenAudits)onOpenAudits();});connect(copy_,&QPushButton::clicked,this,[this]{QApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(selected_).toJson(QJsonDocument::Indented)));});timer_.setInterval(1000);connect(&timer_,&QTimer::timeout,this,[this]{
                const bool visible=isVisible();
                noteRunningHere();
                if(blank()||(visible&&auditRefreshPending_&&lastPageRequest_.hasExpired(1000))||
                   (visible&&lastPageRequest_.hasExpired(ordinaryRefreshMilliseconds_))||
                   (visible&&opening_&&provisionalPage&&provisionalPage()&&lastPageRequest_.hasExpired(2500))||
                   (onNetworkTicketCounts&&lastPageRequest_.hasExpired(20000)))refresh();
            });timer_.start();queueRefresh();
    }
};
}
