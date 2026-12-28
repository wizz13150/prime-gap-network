#include "app/horizon_user_paths.h"
#include <QFontMetricsF>
#include <QFileInfo>
#include "ui/mining_results_view.h"
#include "ui/merit_palette.h"
#include "ui/gap_rosette.h"
#include "ui/rows_open.h"
#include "ui/counter_motion.h"
#include "ui/panel_style.h"
#include "ui/mining_session_summary.h"
#include "ui/range_start_text.h"
#include "ui/empty_hint.h"
#include "science/mining_results.h"
#include "science/mining_scope_archive.h"
#include "booking/range_identity.h"
#include "mining/native_scientific_context.h"
#include "telemetry.h"
#include <QApplication>
#include <QComboBox>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QScrollBar>
#include <QToolTip>
#include <QPushButton>
#include <QSignalBlocker>
#include <QEvent>
#include <QTimer>
#include <QJsonArray>
#include <QFrame>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <atomic>
#include <cmath>
#include <memory>

namespace pgn::ui {
namespace {
struct ResultsTurn {QString key;science::MiningResults data;QStringList runs;};
QString miningArchivePath(const QString& root,bool testnet,const QString& legacyRootGenesis){
    const auto directory=pgn::app::mutableDataRoot(root)+(testnet?"/testnet/":"/mainnet/");
    const auto legacy=directory+"mining-scope-archive.json";
    if(legacyRootGenesis.isEmpty())return legacy;
    const auto scoped=directory+legacyRootGenesis+"/mining-scope-archive.json";
    if(QFileInfo::exists(scoped)||!QFileInfo::exists(legacy))return scoped;
    QFile profile(directory+"ui-runtime/wallet-core.json");
    if(profile.open(QIODevice::ReadOnly)&&profile.size()<=32768){
        const auto owner=QJsonDocument::fromJson(profile.readAll()).object();
        if(owner.value("schema")=="pgn-core-deployment-3"&&owner.value("genesis_hash")==legacyRootGenesis)
            return legacy;
    }
    return scoped;
}
constexpr int StatisticCountRole=Qt::UserRole+2,StatisticBarRole=Qt::UserRole+3,StatisticAverageRole=Qt::UserRole+4,StatisticAverageBarRole=Qt::UserRole+5;
// What this computer finds on average over as many positions as the scope on screen: its whole history, scaled to them
// (Robert, 22 Dec 2026: the bars of a session say more beside the average than alone).
struct StatisticAverage {
    double scale{};QJsonObject statistics;
    static StatisticAverage of(const QJsonObject& scope,const QJsonObject& history){
        const double mine=scope.value("positions").toVariant().toString().toDouble(),all=history.value("positions").toVariant().toString().toDouble();
        const auto statistics=history.value("statistics").toObject();
        if(!(mine>0)||!(all>mine)||statistics.isEmpty())return {};
        return {mine/all,statistics};
    }
    std::optional<double> count(const char* group,const QString& key={})const{
        const auto value=key.isEmpty()?statistics.value(QLatin1String(group)):statistics.value(QLatin1String(group)).toObject().value(key);
        bool ok=false;const double n=value.toVariant().toString().toDouble(&ok);return scale>0&&ok?std::optional<double>(n*scale):std::nullopt;
    }
    // The Gold line is comparable only when every ticket of the history had the target of the scope.
    std::optional<double> golds(std::optional<double> target,bool mixed)const{
        const auto past=statistics.value("statistics_target");
        return target&&!mixed&&!statistics.value("mixed_targets").toBool()&&past.isDouble()&&past.toDouble()==*target?count("at_or_above_target"):std::nullopt;
    }
};
// One line of a distribution. Its bar starts at the left edge, behind its label, and stops before the count, which has
// its own column: nothing ever crosses a number (Alex, 26 Dec 2026). The bar takes the colour of its line and a zero has
// none. The average is a thin line under the bar, on the same scale.
class StatisticBarDelegate final:public QStyledItemDelegate {
public:
    StatisticBarDelegate(QTableWidget* table,CounterMotion* counts):QStyledItemDelegate(table),counts_(counts){}
    static QString keyOf(const QModelIndex& index){return index.siblingAtColumn(0).data().toString();}
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        // 20A: a count that has just grown pushes its bar, which is brighter for a second, and its digits roll.
        const auto gesture=counts_->gesture(keyOf(index));
        const auto count=index.siblingAtColumn(1);
        double share=index.column()==0?std::clamp(count.data(StatisticBarRole).toDouble(),0.,1.):0.;
        if(gesture&&index.column()==0)share=motion::between(gesture->before,share,gesture->grown);
        if(share>0){
            const auto shade=index.data(Qt::ForegroundRole).value<QBrush>();
            const bool plain=shade.style()==Qt::NoBrush;
            const QColor ink=plain?QColor("#69efc5"):shade.color();const int lift=gesture?qRound(70*gesture->light):0;
            const QRectF cell=QRectF(option.rect).adjusted(0,2,0,-4);
            const QRectF bar(cell.left(),cell.top(),std::max(2.,cell.width()*share),cell.height());
            // Quiet under the label, vivid where it ends: the end of the bar is what is read.
            const auto tint=[&](int alpha){QColor c(ink.rgb());c.setAlpha(std::min(255,alpha+lift));return c;};
            QLinearGradient body(cell.left(),0,cell.left()+std::max(bar.width(),cell.width()*.35),0);body.setColorAt(0,tint(46));body.setColorAt(1,tint(150));
            painter->save();painter->setRenderHint(QPainter::Antialiasing);painter->setPen(Qt::NoPen);painter->setBrush(body);
            painter->drawRoundedRect(bar,2,2);
            painter->fillRect(QRectF(bar.right()-2,bar.top(),2,bar.height()),tint(235));
            if(gesture){
                // Its end is lit while it grows, as the front of something that advances.
                const auto light=plain?ink:motion::warm(ink);const double wide=std::min(46.,bar.width());
                QLinearGradient front(bar.right()-wide,0,bar.right(),0);front.setColorAt(0,motion::faded(QColor(light.rgb()),0));front.setColorAt(1,motion::faded(QColor(light.rgb()),.75*gesture->light));
                painter->fillRect(QRectF(bar.right()-wide,bar.top(),wide,bar.height()),front);
                painter->fillRect(QRectF(bar.right()-1.5,bar.top(),1.5,bar.height()),motion::faded(QColor("#ffffff"),.8*gesture->light));
            }
            painter->restore();
        }
        const auto average=index.column()==0?count.data(StatisticAverageBarRole):QVariant{};
        if(average.isValid()&&average.toDouble()>0){
            // The average is a mark on the same scale, below the letters.
            const QRectF cell(option.rect);
            const double at=std::clamp(cell.left()+cell.width()*average.toDouble(),cell.left()+2,cell.right()-1);
            painter->fillRect(QRectF(at-1,cell.bottom()-7,2,7),QColor("#e8f4f2"));
        }
        if(index.column()==1&&gesture&&gesture->rolled<1&&!(option.state&QStyle::State_Selected)){
            const auto font=index.data(Qt::FontRole).isValid()?index.data(Qt::FontRole).value<QFont>():option.font;
            const auto shade=index.data(Qt::ForegroundRole).value<QBrush>();
            painter->save();painter->setFont(font);
            QStyleOptionViewItem cell(option);initStyleOption(&cell,index);
            const auto* style=cell.widget?cell.widget->style():QApplication::style();
            motion::rollText(*painter,style->subElementRect(QStyle::SE_ItemViewItemText,&cell,cell.widget),gesture->from,index.data().toString(),gesture->rolled,
                             shade.style()==Qt::NoBrush?option.palette.color(QPalette::Text):shade.color(),true);
            painter->restore();return;
        }
        QStyledItemDelegate::paint(painter,option,index);
    }
private:
    CounterMotion* counts_;
};
class MiningResultsView final:public QWidget {
    QString root_,run_,request_,genesis_,start_,end_,revision_,activeKey_,wantedKey_,selectionKey_;
    QStringList sessionRequests_,sessionRuns_;quint32 minimum_{};std::optional<double> target_;
    // Alex 19 Dec 2026: tab 01 lives without a GPU. The network's Gold target (Core tip, merit_target_q16) colours
    // the merit tiers while no ticket brings its own target; a ticket's target always wins.
    std::optional<double> networkTarget_;QString nextTargetTip_;bool ticketTargetKnown_{};
    MiningSessionSummary* sessionSummary_;QLabel *heading_,*detail_,*state_,*legend_;
    QString scopeKey()const{return QStringLiteral("ticket");}
    QString scopeLabel()const{return QStringLiteral("Selected ticket");}
    QHash<QTableWidget*,EmptyHint*> hints_;
    QTableWidget *best_,*recent_,*gapStatistics_,*meritStatistics_;QLabel *gapTitle_{},*meritTitle_{};QWidget *bestHeader_{},*recentHeader_{};
    QSet<QString> eligibleRecords_;QHash<QString,double> rowTargets_;bool mixedTargets_{};
    science::MiningScopeArchive sessionArchive_,localArchive_,ticketArchive_{QString{},true};
    int fittedRows_{10};bool fittingQueued_{};
    // 18A: a line opens at its rank. 20A: the counts of the two distributions.
    QHash<QTableWidget*,RowsOpen*> opening_;QHash<QTableWidget*,QString> shownTicket_;
    QHash<QTableWidget*,std::shared_ptr<CounterMotion>> counts_;QString countedScope_;
    bool direct_{};QJsonObject directPacket_,presentedDirect_,retainedHistory_;QMap<quint32,qint64> cumulative_;
    QFutureWatcher<ResultsTurn> work_;std::shared_ptr<std::atomic_bool> cancel_;
    science::MiningResults latest_;
    void fitHeaders(){if(bestHeader_&&recentHeader_){const int required=std::max(16,legend_->heightForWidth(std::max(1,legend_->width())));if(bestHeader_->minimumHeight()!=required||recentHeader_->minimumHeight()!=required){bestHeader_->setFixedHeight(required);recentHeader_->setFixedHeight(required);}}}
    void fitStatistics(){
        int height=0;bool overflow=false;
        for(auto* table:{gapStatistics_,meritStatistics_}){
            table->verticalHeader()->setMinimumSectionSize(1);table->verticalHeader()->setDefaultSectionSize(23);
            // Keep distributions readable in a short window. A bounded table
            // scroll is preferable to silently shrinking its text to six pixels.
            table->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            table->horizontalHeader()->setStretchLastSection(false);
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
            table->setMinimumHeight(0);table->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
            const int h=table->viewport()->height(),count=std::max(1,table->rowCount());
            const int visible=std::max(1,std::min(count,h/18));const bool scrolling=table->rowCount()>visible;
            const int rowHeight=scrolling?std::max(18,h/visible):std::clamp(h/count,18,25);
            QFont font=table->font();font.setPixelSize(std::clamp(rowHeight-4,11,12));table->setFont(font);
            int content=0;
            // Each visible run spans the viewport exactly, including remainder
            // pixels. Item scrolling cannot expose a sliced row at either edge.
            for(int i=0;i<table->rowCount();++i){const int size=rowHeight+(scrolling&&i%visible<h%visible?1:0);table->setRowHeight(i,size);content+=size;for(int c=0;c<table->columnCount();++c)if(table->item(i,c))table->item(i,c)->setFont(font);}
            // The count column is as wide as its widest count; the bars have everything else.
            const QFontMetrics metrics(font);int counts=24;
            for(int i=0;i<table->rowCount();++i){
                if(auto* item=table->item(i,1))counts=std::max(counts,metrics.horizontalAdvance(item->text())+14);
            }
            const int total=table->viewport()->width(),countWidth=std::min(counts,total);
            table->setColumnWidth(1,countWidth);table->setColumnWidth(0,std::max(0,total-countWidth));
            height=std::max(height,table->horizontalHeader()->height()+content+4);
            overflow|=content>h;
        }
        setProperty("pgn_statistics_internal_scroll",overflow);
        setProperty("pgn_statistics_content_height",height);
    }
    QColor color(double merit,std::optional<double> rowTarget={})const{
        const auto target=rowTarget?rowTarget:target_;
        return meritColor(merit,target);
    }
    QTableWidget* table(const QStringList& labels,const char* name){
        auto* t=new QTableWidget;t->setObjectName(name);t->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);t->setMinimumHeight(0);t->setColumnCount(labels.size());t->setHorizontalHeaderLabels(labels);t->setEditTriggers(QAbstractItemView::NoEditTriggers);t->setSelectionBehavior(QAbstractItemView::SelectRows);t->setAlternatingRowColors(true);t->verticalHeader()->hide();t->setShowGrid(false);t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);t->horizontalHeader()->setStretchLastSection(true);t->verticalHeader()->setDefaultSectionSize(26);return t;
    }
    void fill(QTableWidget* table,const QVector<science::MiningResult>& records){
        // Which lines have just come? Another ticket, or the first reading, is no event; nor is the work of an audit.
        const auto nameOf=[table](int row){const auto* item=table->item(row,0);return item?item->data(Qt::UserRole).toString():QString{};};
        const auto ticket=directPacket_.value("ticket_id").toString();
        const bool follows=direct_&&!ticket.isEmpty()&&shownTicket_.value(table)==ticket&&directPacket_.value("work_role")!="audit"&&table->rowCount()==fittedRows_;
        shownTicket_.insert(table,ticket);
        QSet<QString> known;for(int row=0;row<table->rowCount();++row)known.insert(nameOf(row));
        QVector<int> arrived;
        if(follows)for(int i=0;i<std::min(fittedRows_,int(records.size()));++i)if(!known.contains(records[i].lower+":"+QString::number(records[i].gap)))arrived.append(i);
        auto* opening=opening_.value(table);
        if(!arrived.isEmpty())opening->before(nameOf);
        const QSignalBlocker signalBlocker(table);const QString selected=table->currentItem()?table->currentItem()->data(Qt::UserRole).toString():QString{};
        // Keep model indexes/items stable. Qt coalesces the cell updates into
        // the next paint; rebuilding the model on every stream packet both
        // discards selection indexes and repaints otherwise identical data.
        if(table->rowCount()!=fittedRows_)table->setRowCount(fittedRows_);
        const int badgeHeight=std::clamp(table->viewport()->height()/std::max(1,fittedRows_)-2,10,20);
        const QSize badgeSize(std::max(9,badgeHeight*24/28),badgeHeight);
        if(table->iconSize()!=badgeSize)table->setIconSize(badgeSize);
        QSet<QString> visibleBest;for(int i=0;i<std::min(fittedRows_,int(latest_.best.size()));++i){const auto& row=latest_.best[i];visibleBest.insert(row.lower+":"+QString::number(row.gap));}
        const bool audit=direct_&&directPacket_.value("work_role")=="audit";
        for(int i=0;i<std::min(fittedRows_,int(records.size()));++i){const auto& row=records[i];const bool eligible=!audit&&eligibleRecords_.contains(row.lower+":"+QString::number(row.gap));const QStringList values{(eligible?QString("★ "):QString{})+QString::number(row.gap),QString::number(row.merit.toDouble(),'f',4),row.lower};
            const QString pair=row.lower+":"+QString::number(row.gap);
            const auto rowTarget=rowTargets_.contains(pair)?std::optional<double>(rowTargets_.value(pair)):target_;
            const auto tier=meritTier(row.merit.toDouble(),audit?std::nullopt:rowTarget);
            const auto decoration=gapRosetteDescription(tier,eligible);
            const QColor foreground=audit?QColor("#69efc5"):
                table==recent_&&!visibleBest.contains(pair)?QColor("#e7f9f1"):color(row.merit.toDouble(),rowTargets_.contains(pair)?std::optional<double>(rowTargets_.value(pair)):std::nullopt);
            const QString tooltip=(eligible?QString("Verified improvement against the current prime-gap list reference.\n"):QString{})+(decoration.isEmpty()?QString{}:decoration+" · discovery, not a credited payment.\n")+QString("Exact pair: [%1, %2]\nSource observation; network validation is separate.").arg(row.lower,row.upper);
            for(int c=0;c<values.size();++c){
                auto* item=table->item(i,c);if(!item){item=new QTableWidgetItem;table->setItem(i,c,item);}
                if(item->text()!=values[c])item->setText(values[c]);
                if(item->data(Qt::UserRole).toString()!=pair)item->setData(Qt::UserRole,pair);
                if(item->foreground().color()!=foreground)item->setForeground(foreground);
                if(item->textAlignment()!=Qt::AlignCenter)item->setTextAlignment(Qt::AlignCenter);
                if(item->toolTip()!=tooltip)item->setToolTip(tooltip);
                if(c==0&&item->data(Qt::UserRole+1).toString()!=decoration){item->setIcon(gapRosetteIcon(tier,eligible));item->setData(Qt::UserRole+1,decoration);item->setData(Qt::AccessibleDescriptionRole,decoration);}
            }}
        for(int row=std::min(fittedRows_,int(records.size()));row<table->rowCount();++row)
            for(int c=0;c<table->columnCount();++c)delete table->takeItem(row,c);
        if(auto* hint=hints_.value(table))hint->refresh();
        if(table==best_){QJsonArray rows;for(int i=0;i<std::min(fittedRows_,int(records.size()));++i){const auto& row=records[i];rows.append(QJsonObject{{"lower_prime",row.lower},{"gap",int(row.gap)},{"merit",row.merit.toDouble()}});}setProperty("pgn_visible_best",QJsonObject{{"ticket_id",presentedDirect_.value("ticket")},{"target_merit",target_?QJsonValue(*target_):QJsonValue{}},{"rows",rows}});}
        bool restored=false;if(!selected.isEmpty())for(int row=0;row<table->rowCount();++row)if(table->item(row,0)&&table->item(row,0)->data(Qt::UserRole).toString()==selected){table->setCurrentCell(row,0);table->selectRow(row);restored=true;break;}if(!restored){table->clearSelection();table->setCurrentCell(-1,-1);}
        table->setMinimumHeight(0);table->verticalHeader()->setMinimumSectionSize(1);
        // Do not hide long integers by shrinking text or forcing a percentage
        // narrower than its values. Preserve the full-width layout when it
        // fits; a local horizontal scroll exposes complete columns otherwise.
        // Measure at the preferred font independently of available row height,
        // so scrollbar appearance cannot oscillate as the viewport shrinks.
        QFont preferred("Consolas");preferred.setPixelSize(13);QFont endpointFont(preferred);endpointFont.setPixelSize(11);
        int minimum[3]{};for(int c=0;c<3;++c){const QFontMetrics metrics(c==2?endpointFont:preferred);minimum[c]=metrics.horizontalAdvance(table->horizontalHeaderItem(c)->text())+18;for(int i=0;i<fittedRows_;++i)if(auto* item=table->item(i,c))minimum[c]=std::max(minimum[c],metrics.horizontalAdvance(item->text())+18+(!c||!item->icon().isNull()?table->iconSize().width()+6:0));}
        table->horizontalHeader()->setStretchLastSection(false);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        table->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        const int width=table->viewport()->width(),extra=std::max(0,width-minimum[0]-minimum[1]-minimum[2]);
        table->setColumnWidth(0,minimum[0]+extra*16/100);table->setColumnWidth(1,minimum[1]+extra*24/100);table->setColumnWidth(2,minimum[2]+extra-extra*16/100-extra*24/100);
        const int available=table->viewport()->height();for(int i=0;i<fittedRows_;++i){const int rowHeight=available/fittedRows_+(i<available%fittedRows_?1:0);if(table->rowHeight(i)!=rowHeight)table->setRowHeight(i,rowHeight);for(int c=0;c<table->columnCount();++c)if(auto* item=table->item(i,c)){QFont font("Consolas");font.setPixelSize(std::max(11,std::min(13,rowHeight-3)));if(c==2){const int limit=std::max(1,table->columnWidth(c)-12);while(font.pixelSize()>11&&QFontMetrics(font).horizontalAdvance(item->text())>limit)font.setPixelSize(font.pixelSize()-1);}if(item->font()!=font)item->setFont(font);}}
        if(!arrived.isEmpty()){
            QVector<RowsOpen::Fresh> fresh;for(const int row:arrived)fresh.append({row,table->item(row,0)->foreground().color()});
            opening->after(nameOf,std::move(fresh));
        }
    }
    void presentStatistics(const science::MiningResults& data,const QMap<quint32,qint64>& cumulative,bool mixed,std::optional<double> target,bool direct,const StatisticAverage& average={}){
        // The difficulty moves from one ticket to the next, so a session often mixes targets. Its tiers then take the
        // current one, and say so: without it no line of a session had a colour any more (Alex, 26 Dec 2026).
        const double ticket=directPacket_.value("target_merit").toDouble();
        const auto current=ticket>0&&std::isfinite(ticket)?std::optional<double>(ticket):target_?target_:networkTarget_;
        const auto shown=target?target:mixed?current:std::nullopt;
        const auto tiers=[&](const QString& text){return target||!shown?text:text+QString("\nThese tickets had several Gold targets: the colors follow the current one, merit %1.").arg(*shown,0,'f',1);};
        QHash<QTableWidget*,int> nextRows;
        // A zero is always quiet, even on an award-tier line: a tier colour
        // announces discoveries, and there are none to announce.
        const auto stat=[&nextRows](QTableWidget* table,const QString& title,qint64 n,const QColor& tier=QColor(),const QString& tip=QString(),std::optional<double> usual=std::nullopt){
            const int row=nextRows[table]++;if(table->rowCount()<=row)table->setRowCount(row+1);
            const QStringList text{title,QString::number(n)};
            QString note=tip;
            if(usual){
                const QString change=*usual>=10?QString(" (%1%2 %)").arg(double(n)>=*usual?"+":"\u2212").arg(std::abs(double(n)/ *usual-1)*100,0,'f',0):QString();
                note=QString("Here: %1. Your average over as many positions: %2%3").arg(n).arg(*usual>0&&*usual<.01?QStringLiteral("less than 0.01"):QString::number(*usual,'f',*usual<10?2:0)).arg(change)+(tip.isEmpty()?QString():"\n"+tip);
            }
            const QBrush shade=!n?QBrush(QColor("#70918f")):tier.isValid()?QBrush(tier):QBrush{};
            for(int column=0;column<2;++column){
                auto* item=table->item(row,column);if(!item){item=new QTableWidgetItem;table->setItem(row,column,item);}
                if(item->text()!=text[column])item->setText(text[column]);
                item->setForeground(shade);item->setToolTip(note);
                if(column==1){item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);item->setData(StatisticCountRole,n);item->setData(StatisticAverageRole,usual?QVariant(*usual):QVariant{});}
            }
        };
        // The total has its own line only where no other line tells it: tickets of several minimum gaps share the larger
        // thresholds alone, and nothing is counted before the first ticket (Robert, 28 Dec 2026).
        if(direct?cumulative.isEmpty()||cumulative.first()!=data.points:data.gapSizes.isEmpty())
            stat(gapStatistics_,"Larger gaps",data.points,QColor(),QString(),average.count("count_total"));
        if(direct){
            bool ok=false;const double end=end_.toDouble(&ok);const bool tiered=shown&&ok&&end>1;
            for(auto it=cumulative.cbegin();it!=cumulative.cend();++it)
                stat(gapStatistics_,QString("≥ %1").arg(it.key()),it.value(),
                     tiered?meritColor(double(it.key())/std::log(end),shown):QColor(),
                     tiered?tiers("Cumulative count: all these gaps meet at least the colored tier across the selected scope. Higher award tiers are included."):QString(),average.count("threshold_counts",QString::number(it.key())));
        }else if(!data.gapSizes.isEmpty()){
            const auto base=minimum_?minimum_:data.gapSizes.firstKey();
            QVector<quint32> thresholds{base};for(quint64 n=(quint64(base)/100+1)*100;n<=std::max(quint32(1500),data.gapSizes.lastKey())&&thresholds.size()<16;n+=100)thresholds.append(quint32(n));
            for(const auto threshold:thresholds){qint64 n=0;for(auto it=data.gapSizes.lowerBound(threshold);it!=data.gapSizes.cend();++it)n+=it.value();stat(gapStatistics_,QString("≥ %1").arg(threshold),n);}
        }
        if(!data.meritBands.isEmpty()){
            const int first=data.meritBands.firstKey();const int last=target?int(std::ceil(*target))-1:data.meritBands.lastKey();
            for(int band=first;band<=last&&band-first<64;++band){
                const bool final=target&&double(band+1)>*target;
                const auto end=final?QStringLiteral("target"):QString::number(band+1);
                const bool tiered=shown&&band>=*shown-3;
                stat(meritStatistics_,band==first?"< "+end:QString("%1–%2").arg(band).arg(end),data.meritBands.value(band),
                     tiered?meritColor(band,shown):QColor(),
                     tiered?tiers("Color indicates the minimum award tier guaranteed by the band lower bound; higher tiers may also occur inside the band."):QString(),average.count("merit_band_counts",QString::number(band)));
            }
        }
        if(target||mixed)stat(meritStatistics_,"≥ target",data.atOrAboveTarget,QColor("#ffd700"),
                              target?QString("Exact target: merit ≥ %1").arg(*target,0,'g',17):QString("Each result is compared with its original ticket target"),average.golds(target,mixed));
        // Another scope or another ticket: these counts are a first reading.
        const auto scope=sessionSummary_->selectedScope();
        const auto counted=scope=="ticket"?scope+"/"+directPacket_.value("ticket_id").toString():scope;
        if(counted!=countedScope_){countedScope_=counted;for(const auto& counts:std::as_const(counts_))counts->forget();}
        for(auto* table:{gapStatistics_,meritStatistics_}){
            if(table->rowCount()!=nextRows.value(table))table->setRowCount(nextRows.value(table));
            // Mini-bars show the shape of the distribution. The scale is
            // logarithmic, so one Gold stays visible next to hundreds of gaps.
            double largest=0;
            for(int row=0;row<table->rowCount();++row)largest=std::max({largest,double(table->item(row,1)->data(StatisticCountRole).toLongLong()),table->item(row,1)->data(StatisticAverageRole).toDouble()});
            // 20A: only what changes moves. The scale steps when the largest count doubles, not at every count.
            if(largest>0)largest=std::exp2(std::ceil(std::log2(largest+1)))-1;
            for(int row=0;row<table->rowCount();++row){
                const auto n=table->item(row,1)->data(StatisticCountRole).toLongLong();
                table->item(row,1)->setData(StatisticBarRole,n>0&&largest>0?std::log1p(double(n))/std::log1p(largest):0.);
                const auto usual=table->item(row,1)->data(StatisticAverageRole);
                table->item(row,1)->setData(StatisticAverageBarRole,usual.isValid()&&largest>0?QVariant(std::log1p(usual.toDouble())/std::log1p(largest)):QVariant{});
                const auto* count=table->item(row,1);
                counts_[table]->read(table->item(row,0)->text(),count->text(),count->data(StatisticBarRole).toDouble());
            }
        }
        const QString bars=average.scale>0?QStringLiteral("white mark: your average"):QStringLiteral("bars on a log scale");
        // With the line, its meaning is what the narrow column must show whole (Alex, 22 Dec 2026: cut after "white line: y").
        const bool line=average.scale>0;gapTitle_->setText(line?QStringLiteral("GAP SIZE · mark: your average"):QStringLiteral("GAP SIZE · cumulative · log bars"));meritTitle_->setText(line?QStringLiteral("MERIT · mark: your average"):QStringLiteral("MERIT · separate bands · log bars"));
        for(auto* title:{gapTitle_,meritTitle_})title->setToolTip((title==gapTitle_?"GAP SIZE · cumulative · ":"MERIT · separate bands · ")+bars+(average.scale>0?"\nThe white mark is what this computer finds on average over as many positions, from its whole history.\nBars and marks share a log scale.":""));
        fitStatistics();
        for(auto* table:{gapStatistics_,meritStatistics_}){
            auto& counts=*counts_[table];counts.clear();
            for(int row=0;row<table->rowCount();++row)counts.place(table->item(row,0)->text(),table->visualItemRect(table->item(row,0)).united(table->visualItemRect(table->item(row,1))));
            counts.settle();
        }
    }
    void presentStatisticsScope(){
        const auto selected=sessionSummary_->selectedScope();setProperty("pgn_statistics_scope",selected);
        const bool archivedHistory=!direct_&&selected=="history"&&!retainedHistory_.isEmpty();
        if(!direct_&&!archivedHistory){presentStatistics(latest_,cumulative_,mixedTargets_,target_,false);return;}
        const auto data=archivedHistory?retainedHistory_:directPacket_.value("scopes").toObject().value(selected).toObject();
        const auto stats=data.value("statistics").toObject();
        setProperty("pgn_statistics_available",!stats.isEmpty());
        if(stats.isEmpty()){gapStatistics_->setRowCount(0);meritStatistics_->setRowCount(0);return;}
        science::MiningResults results;results.points=stats.value("count_total").toVariant().toLongLong();results.atOrAboveTarget=stats.value("at_or_above_target").toVariant().toLongLong();
        QMap<quint32,qint64> cumulative;const auto thresholds=stats.value("threshold_counts").toObject();for(auto it=thresholds.begin();it!=thresholds.end();++it)cumulative.insert(it.key().toUInt(),it.value().toVariant().toLongLong());
        const auto bands=stats.value("merit_band_counts").toObject();for(auto it=bands.begin();it!=bands.end();++it)if(!it.value().isNull())results.meritBands.insert(it.key().toInt(),it.value().toVariant().toLongLong());
        const auto target=stats.value("statistics_target");presentStatistics(results,cumulative,stats.value("mixed_targets").toBool(),target.isDouble()?std::optional<double>(target.toDouble()):std::nullopt,true,
            selected=="session"&&!archivedHistory?StatisticAverage::of(data,directPacket_.value("scopes").toObject().value("history").toObject()):StatisticAverage{});
    }
    void present(const ResultsTurn& turn){
        latest_=turn.data;
        fitHeaders();
        if(!latest_.error.isEmpty()){state_->show();state_->setText("Results unavailable · "+latest_.error);state_->setStyleSheet("color:#ffad4a");setProperty("pgn_results_error",latest_.error);return;}
        state_->hide();fill(best_,latest_.best);fill(recent_,latest_.recent);
        presentStatisticsScope();
        const auto sourceScope=scopeKey()=="history"?QStringLiteral("local archive"):QString("%1 source run(s)").arg(turn.runs.size());
        state_->setStyleSheet("color:#9ec7c1");state_->setText(QString("%1 · %2 retained gaps · %3 · verification separate").arg(scopeLabel()).arg(latest_.points).arg(sourceScope));
        setProperty("pgn_results_error",QString{});setProperty("pgn_results_points",latest_.points);setProperty("pgn_results_runs",turn.runs.size());setProperty("pgn_results_best_rows",latest_.best.size());setProperty("pgn_results_recent_rows",latest_.recent.size());setProperty("pgn_results_scope",scopeKey());
    }
    void refresh(){
        if(direct_){presentDirect();return;}
        const auto scope=scopeKey();auto requests=scope=="session"?sessionRequests_:QStringList{request_};requests.removeAll(QString{});
        auto known=scope=="session"?sessionRuns_:QStringList{run_};known.removeAll(QString{});
        const bool whole=scope=="history";
        const auto database=pgn::app::mutableDataRoot(root_)+"/runtime/scientific-history.sqlite";
        if(!whole&&requests.isEmpty()&&known.isEmpty()&&!retainedHistory_.isEmpty()&&!QFileInfo(database).isFile())return;
        const auto key=scope+"/"+requests.join(',')+"/"+known.join(',')+"/"+revision_+"/"+QString::number(fittedRows_)+"/"+(target_?QString::number(*target_,'g',17):QString{});
        const auto selection=scope+"/"+requests.join(',')+"/"+known.join(',')+"/"+(target_?QString::number(*target_,'g',17):QString{});
        if(selectionKey_!=selection){selectionKey_=selection;best_->setRowCount(0);recent_->setRowCount(0);gapStatistics_->setRowCount(0);meritStatistics_->setRowCount(0);setProperty("pgn_results_points",QVariant{});}
        wantedKey_=key;
        if(work_.isRunning()){if(activeKey_!=key&&cancel_)cancel_->store(true);return;}
        if(activeKey_==key)return;activeKey_=key;cancel_=std::make_shared<std::atomic_bool>(false);
        state_->setText("Loading "+scopeLabel().toLower()+"…");setProperty("pgn_results_loading",true);
        const auto root=root_,genesis=genesis_;const int limit=fittedRows_;const auto target=target_;const auto cancel=cancel_;
        work_.setFuture(QtConcurrent::run([root,genesis,known,requests,key,whole,limit,target,cancel,database]{
            ResultsTurn turn;turn.key=key;
            try{turn.runs=known;if(!whole&&!requests.isEmpty())turn.runs+=science::ticketSourceRuns(pgn::app::mutableDataRoot(root)+"/runtime/local-bookings.sqlite",requests,genesis);turn.runs.removeDuplicates();
                turn.data=science::readMiningResults(database,turn.runs,whole,limit,target,cancel.get());}
            catch(const std::exception& e){turn.data.error=QString::fromUtf8(e.what());}return turn;
        }));
    }
public:
    explicit MiningResultsView(QString root,QWidget* parent,bool testnet,bool ticketScopedTiming,const QString& legacyRootGenesis)
        :QWidget(parent),root_(std::move(root)),localArchive_(miningArchivePath(root_,testnet,legacyRootGenesis),false,ticketScopedTiming){
        setObjectName("pgn-mining-results");setStyleSheet(dataPanelStyle()+"QGroupBox{border:1px solid #1c424b;border-radius:9px;margin-top:12px;}QGroupBox::title{subcontrol-origin:margin;left:10px;padding:0 5px;color:#b5e5df;font-weight:600;}");auto* box=new QVBoxLayout(this);box->setContentsMargins(12,4,12,4);box->setSpacing(6);
        auto* top=new QHBoxLayout;heading_=new QLabel("CURRENT TICKET · waiting for source context");heading_->setStyleSheet("font-weight:600;color:#69efc5");heading_->setWordWrap(true);top->addWidget(heading_,1);box->addLayout(top);

        detail_=new QLabel("Ticket parameters will remain fixed across pauses, restarts and internal chunks.");detail_->setWordWrap(true);box->addWidget(detail_);
        auto* panels=new QSplitter(Qt::Horizontal);panels->setChildrenCollapsible(false);panels->setObjectName("pgn-results-three-columns");
        legend_=new QLabel("Merit colors appear when the ticket target is available.",this);legend_->setWordWrap(true);legend_->setStyleSheet("font-size:9px;");
        const auto panel=[&](const QString& label,QTableWidget* t){auto* group=new QGroupBox;group->setStyleSheet("QGroupBox{margin-top:0;}");auto* layout=new QVBoxLayout(group);layout->setContentsMargins(6,4,6,6);layout->setSpacing(4);auto* header=new QWidget;auto* row=new QHBoxLayout(header);row->setContentsMargins(0,0,0,0);row->setSpacing(8);auto* title=new QLabel(label);title->setStyleSheet("color:#b5e5df;font-weight:600;font-size:10px;");row->addWidget(title,0,Qt::AlignTop);if(t==best_){bestHeader_=header;row->addWidget(legend_,1);}else{recentHeader_=header;row->addStretch();}layout->addWidget(header);layout->addWidget(t,1);QFont endpointFont("Consolas");endpointFont.setPixelSize(11);const int completeEndpoint=QFontMetrics(endpointFont).horizontalAdvance(QString(29,QChar('8')))+18;group->setMinimumWidth(std::max(170,completeEndpoint+16));group->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);group->setMinimumHeight(0);panels->addWidget(group);};
        best_=table({"Gap","Merit (≈)","Lower prime"},"pgn-results-best");recent_=table({"Gap","Merit (≈)","Lower prime"},"pgn-results-recent");gapStatistics_=table({"Gap size","Count"},"pgn-results-gap-statistics");meritStatistics_=table({"Merit band","Count"},"pgn-results-merit-statistics");
        for(auto* result:{best_,recent_})result->horizontalHeaderItem(1)->setToolTip("Rounded display of gap / ln(lower prime). Exact integer endpoints and gap sizes are retained; native verification decides acceptance.");
        for(auto* table:{gapStatistics_,meritStatistics_}){table->setStyleSheet("QTableWidget::item{padding:0px 4px;}");table->viewport()->installEventFilter(this);table->horizontalHeader()->setMinimumSectionSize(24);table->horizontalHeader()->setStretchLastSection(false);counts_[table]=std::make_shared<CounterMotion>(table->viewport());for(int column=0;column<2;++column)table->setItemDelegateForColumn(column,new StatisticBarDelegate(table,counts_[table].get()));table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);}
        for(auto* table:{best_,recent_}){opening_[table]=new RowsOpen(table);table->setItemDelegateForColumn(0,new GapRosetteDelegate(table));table->viewport()->installEventFilter(this);table->verticalHeader()->setMinimumSectionSize(1);table->horizontalHeader()->setMinimumSectionSize(24);table->horizontalHeader()->setStretchLastSection(false);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);}
        for(auto* table:{best_,recent_,gapStatistics_,meritStatistics_}){table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);}
        for(auto* table:{gapStatistics_,meritStatistics_})table->verticalScrollBar()->setStyleSheet(
            "QScrollBar:vertical{width:7px;background:#071c24;margin:0;border:0;}"
            "QScrollBar::handle:vertical{background:#286c70;min-height:18px;border-radius:3px;}"
            "QScrollBar::handle:vertical:hover{background:#51b9a9;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;border:0;background:none;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:none;}");
        panel("BEST · largest gaps",best_);panel("RECENT · latest gaps",recent_);
        // Their blank rows stay: the first one tells whether a gap was found. The sentence survives a resize of the window.
        for(auto* table:{best_,recent_})hints_.insert(table,new EmptyHint(table,"The gaps found by this computer appear here while it computes a range.",
            [table]{const auto* first=table->item(0,0);return !first||first->text().isEmpty();}));
        new EmptyHint(gapStatistics_,"The sizes of the gaps found.");new EmptyHint(meritStatistics_,"The merits of the gaps found.");
        auto* statistics=new QGroupBox("STATISTICS · selected scope");statistics->setObjectName("pgn-results-statistics");auto* statLayout=new QHBoxLayout(statistics);statLayout->setContentsMargins(6,12,6,6);statLayout->setSpacing(8);auto* distributions=new QWidget;distributions->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);distributions->setMinimumSize(110,0);auto* column=new QVBoxLayout(distributions);column->setContentsMargins(0,0,0,0);column->setSpacing(4);
        const auto section=[&](const QString& title,QTableWidget* table){auto* header=new QHBoxLayout;auto* name=new QLabel(title);name->setStyleSheet("color:#69d9d0;font-size:10px;font-weight:600;");name->setMinimumWidth(0);name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);name->setToolTip(title);header->addWidget(name,1);auto* count=new QLabel("COUNT");count->setStyleSheet("color:#93bab6;font-size:9px;");header->addWidget(count);column->addLayout(header);table->horizontalHeader()->hide();column->addWidget(table,table==gapStatistics_?8:10);(table==gapStatistics_?gapTitle_:meritTitle_)=name;};
        section("GAP SIZE · cumulative · log bars",gapStatistics_);auto* horizontal=new QFrame;horizontal->setFrameShape(QFrame::HLine);horizontal->setStyleSheet("color:#2b5961;");column->addWidget(horizontal);section("MERIT · separate bands · log bars",meritStatistics_);statLayout->addWidget(distributions,1);auto* divider=new QFrame;divider->setFrameShape(QFrame::VLine);divider->setStyleSheet("color:#27515b");statLayout->addWidget(divider);sessionSummary_=new MiningSessionSummary;statLayout->addWidget(sessionSummary_);statistics->setTitle("STATISTICS · "+sessionSummary_->selectedScope());sessionSummary_->onScopeChanged=[this,statistics](const QString& selected){statistics->setTitle("STATISTICS · "+selected);presentStatisticsScope();};statistics->setMinimumWidth(330);statistics->setMinimumHeight(0);statistics->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);panels->addWidget(statistics);panels->setSizes({400,400,500});box->addWidget(panels,1);
        state_=new QLabel("Awaiting range results");state_->setWordWrap(true);box->addWidget(state_);state_->hide();
        connect(&work_,&QFutureWatcher<ResultsTurn>::finished,this,[this]{const auto result=work_.result();setProperty("pgn_results_loading",false);if(!direct_&&result.key==wantedKey_&&!result.data.cancelled)present(result);if(result.key!=wantedKey_||result.data.cancelled){activeKey_.clear();refresh();}});
        retainedHistory_=localArchive_.scope();
        if(!retainedHistory_.isEmpty()){
            sessionSummary_->present({},retainedHistory_,{});
            presentStatisticsScope();
        }
    }
    ~MiningResultsView()override{if(cancel_)cancel_->store(true);}
    bool eventFilter(QObject* watched,QEvent* event)override{
        if((watched==best_->viewport()||watched==recent_->viewport())&&event->type()==QEvent::Resize&&!fittingQueued_){fittingQueued_=true;QTimer::singleShot(0,this,[this]{fittingQueued_=false;fitHeaders();const int count=std::clamp(std::min(best_->viewport()->height(),recent_->viewport()->height())/26,3,100);const bool changed=count!=fittedRows_;fittedRows_=count;setProperty("pgn_results_fitted_rows",count);if(changed)refresh();if(!changed||latest_.best.isEmpty()){fill(best_,latest_.best);fill(recent_,latest_.recent);}});} // empty lists too use their whole width

        if((watched==gapStatistics_->viewport()||watched==meritStatistics_->viewport())&&event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{fitStatistics();});
        return QWidget::eventFilter(watched,event);
    }
    void presentDirect(){
        const auto scopes=directPacket_.value("scopes").toObject();
        const auto data=scopes.value(scopeKey()).toObject();
        const auto sessionData=scopes.value("session").toObject();
        const bool audit=directPacket_.value("work_role")=="audit";
        const auto label=audit?QStringLiteral("Current audit"):scopeLabel();
        if(audit)legend_->setText(data.isEmpty()?"Waiting for current audit results":"Current audit · observed gaps");
        sessionSummary_->present(sessionData,scopes.value("history").toObject(),directPacket_);auto ticketSummary=data;if(ticketArchive_.currentSource(directPacket_))ticketSummary=ticketArchive_.currentScope();else{for(const auto* key:{"positions","tests"})if(directPacket_.contains(key))ticketSummary.insert(key,directPacket_.value(key));}if(audit){ticketSummary.remove("observed_golds");ticketSummary.remove("completed_tickets");}sessionSummary_->presentTicket(ticketSummary);presentStatisticsScope();
        if(data.isEmpty()){presentedDirect_={};latest_={};fill(best_,{});fill(recent_,{});setProperty("pgn_results_best_rows",0);setProperty("pgn_results_recent_rows",0);presentStatisticsScope();setProperty("pgn_results_points",QVariant{});setProperty("pgn_results_error",QString{});state_->show();state_->setStyleSheet("color:#9ec7c1");state_->setText(audit?QString("The current audit has no result yet"):QString("No range computed since Horizon opened"));return;}
        // Progress/rates still reach the summary on every input. The result
        // tables only need work when their data, identity or layout changes.
        const QJsonObject presentation{{"ticket",directPacket_.value("ticket_id")},{"scope",scopeKey()},
            {"data",data},{"audit",audit},{"end",end_},{"minimum",int(minimum_)},{"target",directPacket_.value("target_merit")},{"network_target",networkTarget_?QJsonValue(*networkTarget_):QJsonValue{}},
            {"validation",directPacket_.value("validation_state")},{"rows",fittedRows_},
            {"best_width",best_->viewport()->width()},{"best_height",best_->viewport()->height()},
            {"recent_width",recent_->viewport()->width()},{"recent_height",recent_->viewport()->height()},
            {"statistics_height",gapStatistics_->viewport()->height()},{"font",font().toString()}};
        if(presentation==presentedDirect_)return;
        presentedDirect_=presentation;
        ResultsTurn turn;turn.runs={directPacket_.value("ticket_id").toString()};const auto stats=data.value("statistics").toObject();
        mixedTargets_=stats.value("mixed_targets").toBool();const auto exactTarget=stats.value("statistics_target");target_=exactTarget.isDouble()?std::optional<double>(exactTarget.toDouble()):std::nullopt;if(!target_&&!ticketTargetKnown_)target_=networkTarget_;rowTargets_.clear();
        for(const auto& key:{QString("best"),QString("recent")})for(const auto& value:data.value(key).toArray()){const auto row=value.toObject();if(row.value("target_merit").isDouble())rowTargets_.insert(row.value("lower_prime").toString()+":"+QString::number(row.value("gap").toInt()),row.value("target_merit").toDouble());}
        turn.data.points=stats.value("count_total").toVariant().toLongLong();turn.data.atOrAboveTarget=stats.value("at_or_above_target").toVariant().toLongLong();
        cumulative_.clear();const auto thresholds=stats.value("threshold_counts").toObject();for(auto it=thresholds.begin();it!=thresholds.end();++it)cumulative_.insert(it.key().toUInt(),it.value().toVariant().toLongLong());
        const auto bands=stats.value("merit_band_counts").toObject();for(auto it=bands.begin();it!=bands.end();++it)if(!it.value().isNull())turn.data.meritBands.insert(it.key().toInt(),it.value().toVariant().toLongLong());
        const auto parse=[this](const QJsonArray& array){QVector<science::MiningResult> records;const int count=std::min(fittedRows_,int(array.size()));for(int i=0;i<count;++i){const auto value=array[i].toObject();const auto lower=value.value("lower_prime").toString();const auto gap=value.value("gap").toInt();const auto merit=value.value("merit").toString();if(gap<=0||lower.isEmpty()||merit.isEmpty())continue;records.append({i,quint32(gap),lower,value.value("upper_prime").toString(),merit});}return records;};
        turn.data.best=parse(data.value("best").toArray());turn.data.recent=parse(data.value("recent").toArray());present(turn);
        state_->setText(QString("%1 · %2 larger gaps · %3")
            .arg(label).arg(turn.data.points)
            .arg(directPacket_.value("validation_state").toString("Awaiting independent audits")));
    }
    void productivity(const QJsonArray& devices,const QString& width){sessionSummary_->presentProductivity(devices,width);}
    void networkMetrics(const QJsonObject& metrics,const QString& genesis){
        sessionSummary_->presentNetworkMetrics(metrics,genesis);
        const auto points=metrics.value("points").toArray();
        if(points.isEmpty()||metrics.value("genesis")!=genesis)return;
        // The next range's difficulty, once read at this very tip, wins over the one the last block had to reach.
        if(nextTargetTip_.isEmpty()||metrics.value("bestblockhash")!=nextTargetTip_)takeNetworkTarget(points.last().toObject().value("merit_target_q16"));
    }
    void takeNetworkTarget(const QJsonValue& value){
        const auto q16=value.toDouble(-1);
        if(!(q16>=65536&&q16<=64.*65536&&std::floor(q16)==q16))return;
        const auto target=q16/65536.;if(networkTarget_&&*networkTarget_==target)return;networkTarget_=target;
        if(!ticketTargetKnown_)showNetworkTarget();
    }
    void showNetworkTarget(){
        target_=networkTarget_;if(!target_)return;
        legend_->setText(QString("<span style='color:#ffd700'>●&nbsp;Gold&nbsp;≈&nbsp;%1</span> &nbsp; <span style='color:#c0c0c0'>●&nbsp;Silver&nbsp;≈&nbsp;%2</span> &nbsp; <span style='color:#cd7f32'>●&nbsp;Bronze&nbsp;≈&nbsp;%3</span> &nbsp; <span style='color:#ff6474'>●&nbsp;Rust&nbsp;≈&nbsp;%4</span> · network target").arg(*target_,0,'f',1).arg(*target_-1,0,'f',1).arg(*target_-2,0,'f',1).arg(*target_-3,0,'f',1));
        legend_->setToolTip(QString("Network Gold target at the current block (no ticket assigned to this computer): Gold ≥ %1; Silver ≥ %2; Bronze ≥ %3; Rust ≥ %4").arg(*target_,0,'g',17).arg(*target_-1,0,'g',17).arg(*target_-2,0,'g',17).arg(*target_-3,0,'g',17));
        refresh();
    }
    void networkTicketCounts(qint64 total,qint64 confirmed){sessionSummary_->presentNetworkTicketCounts(total,confirmed);}
    void networkGoldState(const QJsonObject& state){
        sessionSummary_->presentNetworkGoldState(state);
        if(state.value("merit_target_q16").toDouble(-1)<65536)return;
        nextTargetTip_=state.value("bestblockhash").toString();takeNetworkTarget(state.value("merit_target_q16"));
    }
    void networkPower(std::optional<double> power){sessionSummary_->presentNetworkPower(power);}
    void observeNetworkTip(const QString& genesis,const QString& hash,qint64 height){sessionSummary_->observeNetworkTip(genesis,hash,height);}
    void recordEligibility(const QJsonArray& pairs){QSet<QString> keys;for(const auto& value:pairs){const auto pair=value.toObject();keys.insert(pair.value("lower_prime").toString()+":"+QString::number(pair.value("gap").toInt()));}if(keys==eligibleRecords_)return;eligibleRecords_=std::move(keys);fill(best_,latest_.best);fill(recent_,latest_.recent);}
    // Session and all time are those of this computer: every card it has, whichever is selected, and no card of another one.
    void observeOwn(const QJsonObject& packet){if(packet.value("pgn_remote_card").toBool())return;sessionArchive_.observe(packet);localArchive_.observe(packet);}
    QJsonObject ownScopes()const{return {{"session",sessionArchive_.scope()},{"history",localArchive_.scope()}};}
    void ticketData(const QJsonObject& packet){
        if(packet.value("schema")!="PGN_HORIZON_MINING_VIEW_V1")return;if(ticketArchive_.retiredSource(packet.value("stream_id").toString()))return;ticketArchive_.observe(packet);setProperty("pgn_ticket_statistics_error",ticketArchive_.error());heading_->hide();detail_->hide();direct_=true;directPacket_=packet;if(cancel_)cancel_->store(true);
        observeOwn(packet);setProperty("pgn_history_statistics_error",localArchive_.error());if(!packet.value("pgn_remote_card").toBool()){auto scopes=directPacket_.value("scopes").toObject();const auto own=ownScopes();for(auto each=own.begin();each!=own.end();++each)scopes.insert(each.key(),each.value());directPacket_.insert("scopes",scopes);}
        request_=packet.value("request_id").toString();start_=packet.value("start").toString();end_=packet.value("end").toString();minimum_=packet.value("minimum_gap").toInt();
        const auto target=packet.value("target_merit").toDouble();target_=target>0&&std::isfinite(target)?std::optional<double>{target}:std::nullopt;
        ticketTargetKnown_=target_.has_value();if(!target_)target_=networkTarget_;
        if(!target_)legend_->setText("Merit colors appear when the ticket target is available.");
        heading_->setText(packet.value("title").toString("Network ticket"));heading_->setToolTip("Request identity: "+request_);
        detail_->setToolTip({});detail_->setText(QString("%1 bits · %2 positions · %3").arg(packet.value("bits").toInt()).arg(packet.value("positions_label").toString(),packet.value("phase").toString()));
        if(target_&&!ticketTargetKnown_){showNetworkTarget();return;}
        if(target_)legend_->setText(QString("<span style='color:#ffd700'>●&nbsp;Gold&nbsp;≈&nbsp;%1</span> &nbsp; <span style='color:#c0c0c0'>●&nbsp;Silver&nbsp;≈&nbsp;%2</span> &nbsp; <span style='color:#cd7f32'>●&nbsp;Bronze&nbsp;≈&nbsp;%3</span> &nbsp; <span style='color:#ff6474'>●&nbsp;Rust&nbsp;≈&nbsp;%4</span>").arg(*target_,0,'f',1).arg(*target_-1,0,'f',1).arg(*target_-2,0,'f',1).arg(*target_-3,0,'f',1));
        if(target_)legend_->setToolTip(QString("Exact ticket thresholds: Gold ≥ %1; Silver ≥ %2; Bronze ≥ %3; Rust ≥ %4").arg(*target_,0,'g',17).arg(*target_-1,0,'g',17).arg(*target_-2,0,'g',17).arg(*target_-3,0,'g',17));
        refresh();
    }
    void source(const FrontierTelemetrySnapshot& lane){
      if(direct_)return;
      try{
        if(lane.runId.isEmpty())return;const auto manifest=lane.raw.value("pgn_native_manifest").toObject();run_=lane.runId;
        if(!sessionRuns_.contains(run_))sessionRuns_.append(run_);
        const auto work=manifest.value("native_scientific_context").toObject().value("rpc_work").toObject();
        request_=work.value("request_id").toString();genesis_=work.value("genesis").toString();
        if(!request_.isEmpty()&&!sessionRequests_.contains(request_))sessionRequests_.append(request_);
        start_=work.value("start").toString(lane.domainStart);const auto length=work.value("length").toString();
        end_=length.isEmpty()?lane.domainEnd:booking::addUnsigned(start_,length);
        bool ok=false;minimum_=lane.raw.value("pgn_native_min_gap").toString().toUInt(&ok);if(!ok)minimum_=0;
        const auto numerator=work.value("target_numerator").toString().toDouble(&ok);bool denominatorOk=false;const auto denominator=work.value("target_denominator").toString().toDouble(&denominatorOk);
        target_=(ok&&denominatorOk&&numerator>0&&denominator>0&&std::isfinite(numerator/denominator))?std::optional<double>(numerator/denominator):std::nullopt;
        ticketTargetKnown_=target_.has_value();if(!target_)target_=networkTarget_;  // Fable audit: a lane's ticket target wins
        heading_->setText("TICKET · "+booking::rangeDisplayTitle(start_,end_));heading_->setToolTip(request_.isEmpty()?QStringLiteral("Local source range; no network ticket has been established."):"Request identity: "+request_);
        detail_->setText(QString("%1 bits · min_gap %2 · target merit ≈ %3 · [%4, %5)").arg(lane.numberBits?QString::number(*lane.numberBits):QStringLiteral("—")).arg(minimum_?QString::number(minimum_):QStringLiteral("—")).arg(target_?QString::number(*target_,'f',0):QStringLiteral("—"),ticketRangeStartText(start_),ticketRangeStartText(end_)));
        // Robert, 22 Dec 2026: a range reads 1.5e20 here too; its exact ends stay one hover away.
        detail_->setToolTip("["+start_+", "+end_+")");
        legend_->setText(target_?QString("<span style='color:#ffd700'>●&nbsp;Gold&nbsp;≈&nbsp;%1</span> &nbsp; <span style='color:#c0c0c0'>●&nbsp;Silver&nbsp;≈&nbsp;%2</span> &nbsp; <span style='color:#cd7f32'>●&nbsp;Bronze&nbsp;≈&nbsp;%3</span> &nbsp; <span style='color:#ff6474'>●&nbsp;Rust&nbsp;≈&nbsp;%4</span> · ticket merit tiers").arg(*target_,0,'f',0).arg(*target_-1,0,'f',0).arg(*target_-2,0,'f',0).arg(*target_-3,0,'f',0):QStringLiteral("Target unavailable · no medal is inferred"));
        const auto exact=target_?QString("Exact thresholds: Gold ≥ %1; Silver ≥ %2; Bronze ≥ %3; Rust ≥ %4. Display labels are rounded; classification uses these unrounded values. Source observations are not network acceptance.").arg(*target_,0,'g',17).arg(*target_-1,0,'g',17).arg(*target_-2,0,'g',17).arg(*target_-3,0,'g',17):QStringLiteral("Exact target unavailable");legend_->setToolTip(exact);detail_->setToolTip(exact);
        refresh();
      }catch(const std::exception& e){state_->setText("Source context unavailable · "+QString::fromUtf8(e.what()));}
    }
    void index(const QJsonObject& packet){if(packet.value("complete")!=true)return;revision_=QString::number(packet.value("all").toObject().value("length").toObject().value("revision").toInteger());refresh();}
};
}
QWidget* createMiningResultsView(const QString& root,QWidget* parent,bool testnet,bool ticketScopedTiming,const QString& legacyRootGenesis){
    return new MiningResultsView(root,parent,testnet,ticketScopedTiming,legacyRootGenesis);
}
void presentMiningRecordEligibility(QWidget* widget,const QJsonArray& pairs){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->recordEligibility(pairs);}
void presentMiningResultsSource(QWidget* widget,const FrontierTelemetrySnapshot& lane){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->source(lane);}
void presentMiningTicketData(QWidget* widget,const QJsonObject& packet){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->ticketData(packet);}
QJsonObject miningScopesOfThisComputer(QWidget* widget){auto* view=dynamic_cast<MiningResultsView*>(widget);return view?view->ownScopes():QJsonObject{};}
void observeMiningTicketData(QWidget* widget,const QJsonObject& packet){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->observeOwn(packet);}
void presentMiningProductivity(QWidget* widget,const QJsonArray& devices,const QString& width){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->productivity(devices,width);}
void presentMiningNetworkMetrics(QWidget* widget,const QJsonObject& metrics,const QString& genesis){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->networkMetrics(metrics,genesis);}
void presentMiningNetworkTicketCounts(QWidget* widget,qint64 total,qint64 confirmed){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->networkTicketCounts(total,confirmed);}
void presentMiningNetworkGoldState(QWidget* widget,const QJsonObject& state){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->networkGoldState(state);}
void presentMiningNetworkPower(QWidget* widget,std::optional<double> power){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->networkPower(power);}
void observeMiningNetworkTip(QWidget* widget,const QString& genesis,const QString& hash,qint64 height){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->observeNetworkTip(genesis,hash,height);}
void presentMiningResultsIndex(QWidget* widget,const QJsonObject& packet){if(auto* view=dynamic_cast<MiningResultsView*>(widget))view->index(packet);}
}
