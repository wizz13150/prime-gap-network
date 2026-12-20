#pragma once
#include "social/social_ranked_range.h"
#include "ui/gap_rosette.h"
#include "ui/range_start_text.h"
#include "ui/social_leaderboard_table.h"
#include <QDateTime>
#include <QLocale>
namespace pgn::ui {
// Robert, 12 Dec 2026: the 100 best ranges of a period, in the rows, columns and colours of the Leaderboard.
class RankedRangesTable final:public QTableWidget {
public:
    static constexpr int Rows=100;
    struct Who { QString id,name;bool own{}; };
    explicit RankedRangesTable(QWidget* parent=nullptr):QTableWidget(0,12,parent){
        setObjectName("pgn-social-record-ranges");setAccessibleName("The 100 best ranges by rosette points");setProperty("leaderboardHoverRow",-1);setItemDelegate(new LeaderboardDelegate(this));
        auto* header=new LeaderboardHeader(this);setHorizontalHeader(header);header->setObjectName("pgn-social-record-ranges-header");header->setAccessibleName("Record ranges columns");header->setFocusPolicy(Qt::NoFocus);header->setSectionsClickable(false);
        header->captions=QStringList{"Miner","Date","Range start","Ticket","Points","","Best merit"};header->groups=QStringList{"","FIRST REWARD","","","","",""};header->bands={{{7,10},"ROSETTES"}};
        setHorizontalHeaderLabels({"Miner","Date","Range start","Ticket","Points","","","Gold","Silver","Bronze","Rust","Best merit"});
        const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};const char* worth[]{"8 points","4 points","2 points","1 point"};
        for(int k=0;k<4;++k){auto* item=horizontalHeaderItem(7+k);item->setIcon(gapRosetteIcon(tiers[k],false));item->setToolTip(item->text()+": "+worth[k]+" each");}
        setColumnHidden(5,true);setColumnHidden(6,true);
        // The rosettes follow the miner, as in the miners' ranking (Alex, 20 Dec 2026).
        for(int k=0;k<4;++k)header->moveSection(header->visualIndex(7+k),1+k);header->moveSection(header->visualIndex(4),5);header->moveSection(header->visualIndex(11),6);header->setSortIndicator(4,Qt::DescendingOrder);
        for(int col=0;col<12;++col)header->setSectionResizeMode(col,col?QHeaderView::Fixed:QHeaderView::Stretch);
        for(const auto& [col,width]:{std::pair{1,146},{2,146},{3,96},{4,92},{7,74},{8,74},{9,74},{10,74},{11,116}})header->resizeSection(col,width);
        verticalHeader()->hide();verticalHeader()->setMinimumSectionSize(LeaderboardRowHeight);verticalHeader()->setDefaultSectionSize(LeaderboardRowHeight);
        setShowGrid(false);setMouseTracking(true);setFrameShape(QFrame::NoFrame);setWordWrap(false);setEditTriggers(QAbstractItemView::NoEditTriggers);setSelectionBehavior(QAbstractItemView::SelectRows);setSelectionMode(QAbstractItemView::SingleSelection);
    }
    void setRanges(const QVector<social::RankedRange>& ranges,const std::function<Who(const QString&)>& who){
        setUpdatesEnabled(false);setRowCount(int(ranges.size()));
        const auto put=[this](int row,int col,const QString& value,const QString& tip={}){auto* cell=item(row,col);if(!cell){cell=new QTableWidgetItem;setItem(row,col,cell);}cell->setText(value);cell->setToolTip(tip);return cell;};
        for(int row=0;row<ranges.size();++row){const auto& r=ranges[row];const auto miner=who(r.owner);
            auto* name=put(row,0,miner.name,QString(miner.own?"You\n":"")+"Miner identity: "+miner.id);name->setData(Qt::UserRole,miner.id);name->setData(LeaderboardRankRole,row+1);name->setData(LeaderboardOwnRole,miner.own);
            const auto at=QDateTime::fromSecsSinceEpoch(r.time);put(row,1,at.toString("yyyy-MM-dd HH:mm"),"Block that paid its first reward\n"+at.toUTC().toString("yyyy-MM-dd HH:mm 'UTC'"));
            put(row,2,r.start.isEmpty()?QString(QChar(0x2014)):ticketRangeStartText(r.start),r.start.isEmpty()?QString("The report of this range is not settled yet"):"["+r.start+", "+r.end+")");
            put(row,3,r.ticketNumber.isEmpty()?QString(QChar(0x2014)):r.ticketNumber);
            put(row,4,QString::number(r.points),QString("%1 \u00d7 8 + %2 \u00d7 4 + %3 \u00d7 2 + %4 \u00d7 1").arg(r.counts[0]).arg(r.counts[1]).arg(r.counts[2]).arg(r.counts[3]));
            // A count wears the colour of its rosette; none is a quiet zero.
            const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
            for(int k=0;k<4;++k)put(row,7+k,QString::number(r.counts[k]))->setData(LeaderboardInkRole,r.counts[k]?QVariant(meritColor(tiers[k])):QVariant{});
            item(row,4)->setData(LeaderboardInkRole,D::color(D::Accent));
            const bool known=std::isfinite(r.merit);auto* merit=put(row,11,known?QString::number(r.merit,'f',3):QString(QChar(0x2014)));
            merit->setData(LeaderboardMeritRole,known?QVariant(quint64(r.merit*100.0)):QVariant{});merit->setData(LeaderboardMeritAbove40Role,known&&r.merit>=40.0);
            // From 30 the ranking's own merit colours; below, the colour of the best rosette.
            const int best=r.counts[0]?0:r.counts[1]?1:r.counts[2]?2:3;merit->setData(LeaderboardInkRole,known&&r.merit<30.0?QVariant(meritColor(tiers[best])):QVariant{});
            for(int col=0;col<12;++col)if(auto* cell=item(row,col))cell->setData(LeaderboardOwnRole,miner.own);}
        setUpdatesEnabled(true);
    }
protected:
    void mouseMoveEvent(QMouseEvent* event)override{const int row=indexAt(event->position().toPoint()).row();if(property("leaderboardHoverRow").toInt()!=row){setProperty("leaderboardHoverRow",row);viewport()->update();}QTableWidget::mouseMoveEvent(event);}
    bool viewportEvent(QEvent* event)override{if(event->type()==QEvent::Leave){setProperty("leaderboardHoverRow",-1);viewport()->update();}return QTableWidget::viewportEvent(event);}
};
}
