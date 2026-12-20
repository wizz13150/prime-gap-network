#pragma once
#include "social/social_numbers.h"
#include "social/social_ranked_range.h"
#include "ui/gap_rosette.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/range_start_text.h"
#include "ui/social_leaderboard_table.h"
#include <QDateTime>
#include <QLocale>
namespace pgn::ui {
// Robert, 12 Dec 2026: the 100 best ranges of a period, in the rows, columns and colours of the Leaderboard.
// Alex 20 Dec 2026, 23:55: its left part IS the miners' one, column for column and width for width: Miner, the five
// rosettes Q G S B R, VALIDATED Positions (here the positions of the range). Then what only a range has: Points, Best
// merit, Date, Range start, Ticket. Switching between Miners and Top 100 moves none of the shared columns.
// Logical columns, as in the miners' table: 0 Miner, 1 Positions, 2 Points, 3 Best merit, 4 Date, 5 Range start,
// 6..10 rosettes Q G S B R, 11 Ticket.
class RankedRangesTable final:public QTableWidget {
public:
    static constexpr int Rows=100;
    enum Column { Miner=0,Positions=1,Points=2,BestMerit=3,Date=4,RangeStart=5,Quadrigantium=6,Gold=7,Silver=8,Bronze=9,Rust=10,Ticket=11 };
    struct Who { QString id,name;bool own{}; };
    // Whether the miners' table shows its Largest gap column: its Miner column is narrower then, and so is this one.
    std::function<bool()> minersShowGap;
    explicit RankedRangesTable(QWidget* parent=nullptr):QTableWidget(0,12,parent){
        setObjectName("pgn-social-record-ranges");setAccessibleName("The 100 best ranges by rosette points");setProperty("leaderboardHoverRow",-1);setItemDelegate(new LeaderboardDelegate(this));
        auto* header=new LeaderboardHeader(this);setHorizontalHeader(header);header->setObjectName("pgn-social-record-ranges-header");header->setAccessibleName("Record ranges columns");header->setFocusPolicy(Qt::NoFocus);header->setSectionsClickable(false);
        header->captions=QStringList{"Miner","Positions","Points","Best merit","Date","Range start","Ticket"};header->groups=QStringList{"","VALIDATED","","","","",""};header->bands={{{Quadrigantium,Rust},"ROSETTES"}};
        setHorizontalHeaderLabels({"Miner","Validated positions","Points","Best merit","Date","Range start","Quadrigantium","Gold","Silver","Bronze","Rust","Ticket"});
        const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};const char* worth[]{"8 points","4 points","2 points","1 point"};
        {auto* item=horizontalHeaderItem(Quadrigantium);item->setIcon(quadrigantiumRosetteIcon());item->setToolTip(QString::fromUtf8("Quadrigantium — merit 40, counted apart from G/S/B/R"));item->setSizeHint(QSize(LeaderboardAwardWidth,58));}
        for(int k=0;k<4;++k){auto* item=horizontalHeaderItem(Gold+k);item->setIcon(gapRosetteIcon(tiers[k],false));item->setToolTip(item->text()+": "+worth[k]+" each");item->setSizeHint(QSize(LeaderboardAwardWidth,58));}
        // The visual order of the miners: Miner, Q G S B R, Positions, then the columns of a range.
        for(int n=0;n<5;++n)header->moveSection(header->visualIndex(Quadrigantium+n),1+n);
        header->moveSection(header->visualIndex(Ticket),header->count()-1);
        header->setSortIndicator(Points,Qt::DescendingOrder);header->setStretchLastSection(false);
        for(int col=0;col<12;++col)header->setSectionResizeMode(col,QHeaderView::Fixed);
        verticalHeader()->hide();verticalHeader()->setMinimumSectionSize(LeaderboardRowHeight);verticalHeader()->setDefaultSectionSize(LeaderboardRowHeight);
        setShowGrid(false);setMouseTracking(true);setFrameShape(QFrame::NoFrame);setWordWrap(false);setEditTriggers(QAbstractItemView::NoEditTriggers);setSelectionBehavior(QAbstractItemView::SelectRows);setSelectionMode(QAbstractItemView::SingleSelection);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        layoutColumns();
    }
    // Miner and Positions as wide as in the miners' table, each rosette 44 like there; the rest shares what remains.
    void layoutColumns(){
        const int inner=leaderboardInnerWidth(this);
        const auto shared=leaderboardTextWidths(inner,minersShowGap?minersShowGap():true);
        auto* header=horizontalHeader();header->resizeSection(Miner,shared[0]);header->resizeSection(Positions,shared[1]);
        for(int col=Quadrigantium;col<=Rust;++col)header->resizeSection(col,LeaderboardAwardWidth);
        const int own[]{Points,BestMerit,Date,RangeStart,Ticket},base[]{92,116,146,146,96};
        const int rest=qMax(0,viewport()->width()-shared[0]-shared[1]-5*LeaderboardAwardWidth);int given=0;
        for(int k=0;k<5;++k){const int size=k<4?qMax(56,rest*base[k]/596):qMax(56,rest-given);header->resizeSection(own[k],size);given+=size;}
    }
    void setRanges(const QVector<social::RankedRange>& ranges,const std::function<Who(const QString&)>& who){
        setUpdatesEnabled(false);setRowCount(int(ranges.size()));
        const auto put=[this](int row,int col,const QString& value,const QString& tip={}){auto* cell=item(row,col);if(!cell){cell=new QTableWidgetItem;setItem(row,col,cell);}cell->setText(value);cell->setToolTip(tip);cell->setData(LeaderboardInkRole,{});return cell;};
        const auto dash=QString(QChar(0x2014));
        for(int row=0;row<ranges.size();++row){const auto& r=ranges[row];const auto miner=who(r.owner);
            auto* name=put(row,Miner,miner.name,QString(miner.own?"You\n":"")+"Miner identity: "+miner.id);name->setData(Qt::UserRole,miner.id);name->setData(LeaderboardRankRole,row+1);name->setData(LeaderboardOwnRole,miner.own);
            const auto size=rangePositions(r.start,r.end);
            put(row,Positions,size.isEmpty()?dash:social::leaderboardNumber(size),size.isEmpty()?QString("The report of this range is not settled yet"):"Validated positions of the range: "+size);
            const auto at=QDateTime::fromSecsSinceEpoch(r.time);put(row,Date,at.toString("yyyy-MM-dd HH:mm"),"Block that paid its first reward\n"+at.toUTC().toString("yyyy-MM-dd HH:mm 'UTC'"));
            put(row,RangeStart,r.start.isEmpty()?dash:ticketRangeStartText(r.start),r.start.isEmpty()?QString("The report of this range is not settled yet"):"["+r.start+", "+r.end+")");
            put(row,Ticket,r.ticketNumber.isEmpty()?dash:r.ticketNumber);
            put(row,Points,QString::number(r.points),QString("%1 \u00d7 8 + %2 \u00d7 4 + %3 \u00d7 2 + %4 \u00d7 1").arg(r.counts[0]).arg(r.counts[1]).arg(r.counts[2]).arg(r.counts[3]))->setData(LeaderboardInkRole,D::color(D::Accent));
            // A count wears the colour of its rosette; none is a quiet zero (as in the miners' table).
            put(row,Quadrigantium,QString::number(r.quadrigantium))->setData(LeaderboardInkRole,r.quadrigantium?QVariant(leaderboardRosetteInk(0)):QVariant{});
            for(int k=0;k<4;++k)put(row,Gold+k,QString::number(r.counts[k]))->setData(LeaderboardInkRole,r.counts[k]?QVariant(leaderboardRosetteInk(1+k)):QVariant{});
            const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
            const bool known=std::isfinite(r.merit);auto* merit=put(row,BestMerit,known?QString::number(r.merit,'f',3):dash);
            merit->setData(LeaderboardMeritRole,known?QVariant(quint64(r.merit*100.0)):QVariant{});merit->setData(LeaderboardMeritAbove40Role,known&&r.merit>=40.0);
            // From 30 the ranking's own merit colours; below, the colour of the best rosette.
            const int best=r.counts[0]?0:r.counts[1]?1:r.counts[2]?2:3;merit->setData(LeaderboardInkRole,known&&r.merit<30.0?QVariant(meritColor(tiers[best])):QVariant{});
            for(int col=0;col<12;++col)if(auto* cell=item(row,col))cell->setData(LeaderboardOwnRole,miner.own);}
        setUpdatesEnabled(true);layoutColumns();
    }
    // end - start of a settled range, in decimal; empty when either end is unknown.
    static QString rangePositions(const QString& start,const QString& end){
        if(start.isEmpty()||end.isEmpty()||start.size()>38||end.size()>38)return {};
        unsigned __int128 a=0,b=0;for(const auto c:start){if(c<'0'||c>'9')return {};a=a*10+unsigned(c.unicode()-'0');}
        for(const auto c:end){if(c<'0'||c>'9')return {};b=b*10+unsigned(c.unicode()-'0');}
        if(b<=a)return {};unsigned __int128 d=b-a;QString out;while(d){out.prepend(QChar('0'+int(d%10)));d/=10;}return out;
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QTableWidget::resizeEvent(event);layoutColumns();}
    void showEvent(QShowEvent* event)override{QTableWidget::showEvent(event);layoutColumns();}
    void mouseMoveEvent(QMouseEvent* event)override{const int row=indexAt(event->position().toPoint()).row();if(property("leaderboardHoverRow").toInt()!=row){setProperty("leaderboardHoverRow",row);viewport()->update();}QTableWidget::mouseMoveEvent(event);}
    bool viewportEvent(QEvent* event)override{if(event->type()==QEvent::Leave){setProperty("leaderboardHoverRow",-1);viewport()->update();}return QTableWidget::viewportEvent(event);}
};
}
