#pragma once
#include "ui/merit_palette.h"
#include "ui/social_presentation.h"
#include "ui/social_miner_profile_panel.h"
#include <QHash>
#include <QScrollBar>
#include <array>
#include <QHeaderView>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <functional>

namespace pgn::ui {
namespace D=SocialDark;
// Presentation roles only. The existing model's exact values, provenance and
// canonical ID remain authoritative; no rank, presence or award is fabricated.
enum LeaderboardRole { LeaderboardOwnRole=Qt::UserRole+180, LeaderboardRankRole, LeaderboardMeritRole,
                       LeaderboardMeritAbove40Role, LeaderboardInkRole };
constexpr int LeaderboardRowHeight=36;
constexpr quint64 LeaderboardMeritColorStart=3000;
inline bool leaderboardAwardColumn(int col){return col>=6&&col<=10;}
// The widths of the six text columns of the miners (Miner, Positions, Reported, Validated, Audits, Last activity) for
// a table of that inner width, with or without its Largest gap column. The Top 100 takes its Miner and Positions widths
// from here, so the columns both tables share never move from one to the other (Alex 20 Dec 2026, 23:55).
constexpr int LeaderboardAwardWidth=44,LeaderboardGapWidth=156;
// The colour of a rosette count, Q G S B R, in both tables; a zero stays quiet (Alex 20 Dec 2026, 23:55).
inline QColor leaderboardRosetteInk(int rosette){
    const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
    return rosette<=0?QColor("#b7dbd6"):meritColor(tiers[qMin(rosette,4)-1]);
}
inline std::array<int,6> leaderboardTextWidths(int available,bool gap){
    const int minimum[]{264,148,110,110,100,146},weights[]{4,2,1,1,1,1};
    const int g=gap?LeaderboardGapWidth:0;const int extra=qMax(0,available-1098-g);int used=5*LeaderboardAwardWidth+g;std::array<int,6> widths{};
    for(int col=0;col<6;++col){widths[col]=minimum[col]+extra*weights[col]/10;used+=widths[col];}
    // Integer remainder belongs to the identity, never a surprise scroll.
    if(available>=1098+g)widths[0]+=available-used;
    return widths;
}
// The inner width of a leaderboard table, its vertical scroll bar included: the same for both tables.
inline int leaderboardInnerWidth(const QAbstractScrollArea* table){
    const auto* bar=table->verticalScrollBar();return table->viewport()->width()+(bar&&bar->isVisible()?bar->width():0);
}
inline QColor leaderboardMeritColor(quint64 hundredths,bool above40){return meritInk(hundredths,above40);}
class LeaderboardDelegate final:public QStyledItemDelegate {
public:
    explicit LeaderboardDelegate(QObject* parent):QStyledItemDelegate(parent){}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&)const override{return {80,LeaderboardRowHeight};}
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        p->save();p->setClipRect(option.rect);p->setRenderHint(QPainter::Antialiasing);
        const bool selected=option.state&QStyle::State_Selected,hover=(option.state&QStyle::State_MouseOver)||(parent()&&parent()->property("leaderboardHoverRow").toInt()==index.row()),own=index.data(LeaderboardOwnRole).toBool();
        auto summary=option.rect;summary.setHeight(qMin(summary.height(),LeaderboardRowHeight));
        p->fillRect(summary,D::color(selected?D::Selected:hover?D::Raised:own?D::Surface:D::Base));
        p->setPen(D::color(D::Border));p->drawLine(summary.bottomLeft(),summary.bottomRight());
        QFont body("Segoe UI");body.setPixelSize(13);p->setFont(body);p->setPen(D::color(D::TextSoft));
        if(index.column()==0){
            const auto id=index.data(Qt::UserRole).toString(),name=index.data().toString();
            const auto rect=summary;const auto rank=index.data(LeaderboardRankRole).toLongLong();
            QFont small("Segoe UI");small.setPixelSize(11);p->setFont(small);p->setPen(D::color(D::TextMuted));p->drawText(QRect(rect.left()+8,rect.top(),26,36),Qt::AlignCenter,QString::number(rank));
            const QRect avatar(rect.left()+42,rect.top()+6,24,24);p->setPen(Qt::NoPen);p->setBrush(SocialAvatarColor(id));p->drawEllipse(avatar);
            small.setWeight(QFont::DemiBold);p->setFont(small);p->setPen(D::color(D::Text));p->drawText(avatar,Qt::AlignCenter,SocialAvatarInitials(id,name));
            const int x=avatar.right()+10,w=rect.right()-x-10;body.setPixelSize(14);body.setWeight(QFont::DemiBold);p->setFont(body);p->setPen(D::color(D::Text));
            // Your own row carries a "You" badge after the name (Robert, 7 December).
            const int badgeWidth=own?28:0,badgeGap=own?6:0;
            const auto shown=p->fontMetrics().elidedText(name,Qt::ElideRight,qMax(0,w-badgeWidth-badgeGap));
            p->drawText(QRect(x,rect.top()+2,w,17),Qt::AlignVCenter,shown);
            if(own){
                const QRect badge(x+qMin(p->fontMetrics().horizontalAdvance(shown),qMax(0,w-badgeWidth-badgeGap))+badgeGap,rect.top()+3,badgeWidth,15);
                p->setPen(Qt::NoPen);p->setBrush(D::color(D::AccentDeep));p->drawRoundedRect(badge,7,7);
                QFont tag("Segoe UI");tag.setPixelSize(10);tag.setWeight(QFont::DemiBold);p->setFont(tag);p->setPen(D::color(D::Accent));
                p->drawText(badge,Qt::AlignCenter,QStringLiteral("You"));
            }
            small.setWeight(QFont::Normal);small.setPixelSize(11);p->setFont(small);p->setPen(D::color(D::TextFaint));
            // A miner shown by its key only read as anonymous with no reason (Alex, 9 Dec): say why.
            const bool unnamed=name.startsWith(QStringLiteral("Miner "))&&!id.isEmpty()&&name.contains(id.left(8));
            const auto detail=unnamed?QStringLiteral("No public name linked yet · ")+id:id;
            p->drawText(QRect(x,rect.top()+19,w,14),Qt::AlignVCenter,p->fontMetrics().elidedText(detail,Qt::ElideMiddle,w));
            if(own){p->setPen(Qt::NoPen);p->setBrush(D::color(D::Accent));p->drawRoundedRect(QRect(rect.left()+1,rect.top()+7,3,22),1,1);}
        }else{
            // The profile and accessible description retain the exact values.
            const bool award=leaderboardAwardColumn(index.column());p->setPen(D::color(award?D::TextMuted:D::TextSoft));
            const auto merit=index.data(LeaderboardMeritRole);
            if(merit.isValid()) // the merit's column differs from Miners to Top 100
                p->setPen(leaderboardMeritColor(merit.toULongLong(),index.data(LeaderboardMeritAbove40Role).toBool()));
            if(const auto ink=index.data(LeaderboardInkRole);ink.isValid())p->setPen(ink.value<QColor>());
            const QRect textRect=award?summary.adjusted(2,0,-2,0):summary.adjusted(10,0,-14,0);
            const QString text=award?p->fontMetrics().elidedText(index.data().toString(),Qt::ElideRight,textRect.width()):index.data().toString();
            p->drawText(textRect,award?Qt::AlignCenter:Qt::AlignRight|Qt::AlignVCenter,text);
        }
        if(option.state&QStyle::State_HasFocus){p->setBrush(Qt::NoBrush);p->setPen(QPen(D::color(D::AccentDim),1));p->drawRoundedRect(summary.adjusted(2,2,-2,-3),4,4);}
        p->restore();
    }
};
class LeaderboardHeader final:public QHeaderView {
    int focused_{1},hovered_{-1};
public:
    std::function<void(int)> onSort;
    // The words of the seven text columns (the last one is column 11), and the bands above several columns.
    QStringList captions{"Miner","Positions","Reported","Validated","Audits","Last activity","Largest gap"},groups{"","VALIDATED","","","VALIDATED","BLOCK HEIGHT","RECORDED"};
    // Separated columns, and a line under a band that covers exactly its columns: the miners and the Top 100 alike
    // (Alex 20 Dec 2026, 23:35: one look for the whole leaderboard).
    bool delimited{true};
    QList<QPair<QPair<int,int>,QString>> bands{{{6,10},"ROSETTES"},{{2,3},"TICKETS"}};
    explicit LeaderboardHeader(QWidget* parent):QHeaderView(Qt::Horizontal,parent){
        setFocusPolicy(Qt::StrongFocus);setSectionsClickable(true);setSortIndicatorShown(true);setHighlightSections(false);setMouseTracking(true);setFixedHeight(58);setDefaultAlignment(Qt::AlignRight|Qt::AlignVCenter);
        setObjectName("pgn-social-miner-sort-header");setAccessibleName("Sort leaderboard. Left and Right choose a metric. Enter or Space changes order.");
        connect(this,&QHeaderView::sectionClicked,this,[this](int col){if(!leaderboardAwardColumn(col)){focused_=col;if(onSort)onSort(col);}});
    }
protected:
    void keyPressEvent(QKeyEvent* event)override{
        const int key=event->key();
        if(key==Qt::Key_Left||key==Qt::Key_Right){int visual=visualIndex(focused_);do{visual+=key==Qt::Key_Right?1:-1;}while(visual>=0&&visual<count()&&(leaderboardAwardColumn(logicalIndex(visual))||isSectionHidden(logicalIndex(visual))));if(visual>=0&&visual<count())focused_=logicalIndex(visual);viewport()->update();event->accept();return;}
        if(key==Qt::Key_Home||key==Qt::Key_End){focused_=key==Qt::Key_Home?0:5;viewport()->update();event->accept();return;}
        if(key==Qt::Key_Return||key==Qt::Key_Enter||key==Qt::Key_Space){if(onSort)onSort(focused_);viewport()->update();event->accept();return;}
        QHeaderView::keyPressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event)override{hovered_=logicalIndexAt(event->position().toPoint());viewport()->update();QHeaderView::mouseMoveEvent(event);}
    void leaveEvent(QEvent* event)override{hovered_=-1;viewport()->update();QHeaderView::leaveEvent(event);}
    void paintSection(QPainter* p,const QRect& r,int col)const override{
        if(!r.isValid())return;p->save();p->fillRect(r,D::color(col==hovered_&&!leaderboardAwardColumn(col)?D::Raised:D::Surface));
        p->setPen(D::color(D::BorderStrong));p->drawLine(r.bottomLeft(),r.bottomRight());
        QFont font("Segoe UI");font.setPixelSize(11);font.setWeight(QFont::DemiBold);p->setFont(font);p->setPen(D::color(D::TextMuted));
        if(leaderboardAwardColumn(col)){const auto icon=qvariant_cast<QIcon>(model()->headerData(col,orientation(),Qt::DecorationRole));const int x=r.center().x()-19;icon.paint(p,QRect(x,r.top()+25,24,28));font.setPixelSize(12);font.setWeight(QFont::Bold);p->setFont(font);p->setPen(D::color(D::TextSoft));p->drawText(QRect(x+25,r.top()+27,13,23),Qt::AlignCenter,QString("QGSBR").mid(col-6,1));}
        else{
            const QRect textRect(r.left()+(col?8:16),r.top()+27,r.width()-(col?26:30),23);
            p->setPen(D::color(D::TextSoft));font.setPixelSize(12);p->setFont(font);p->drawText(textRect,col?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignLeft|Qt::AlignVCenter,captions.value(qMin(col,6)));
            font.setPixelSize(11);p->setFont(font);p->setPen(D::color(D::TextMuted));p->drawText(r.adjusted(12,4,-14,-30),col?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignLeft|Qt::AlignVCenter,groups.value(qMin(col,6)));
            if(sortIndicatorSection()==col){p->setPen(Qt::NoPen);p->setBrush(D::color(D::Accent));const int x=r.right()-8,y=r.top()+39;QPolygon triangle;const int d=sortIndicatorOrder()==Qt::AscendingOrder?-1:1;triangle<<QPoint(x-3,y-2*d)<<QPoint(x+3,y-2*d)<<QPoint(x,y+2*d);p->drawPolygon(triangle);}
        }
        if(hasFocus()&&focused_==col){p->setBrush(Qt::NoBrush);p->setPen(QPen(D::color(D::AccentDim),2));p->drawRoundedRect(r.adjusted(3,3,-3,-3),5,5);}
        p->restore();
    }
    void paintEvent(QPaintEvent* event)override{
        QHeaderView::paintEvent(event);QPainter p(viewport());QFont f("Segoe UI");f.setPixelSize(11);f.setWeight(QFont::DemiBold);p.setFont(f);p.setPen(D::color(D::TextMuted));
        for(const auto& group:bands){const int a=group.first.first,b=group.first.second;const QRect r(sectionViewportPosition(a),4,sectionViewportPosition(b)+sectionSize(b)-sectionViewportPosition(a),20);p.drawText(r,Qt::AlignCenter,group.second);if(delimited){p.setPen(D::color(D::BorderStrong));p.drawLine(r.left()+8,22,r.right()-8,22);p.setPen(D::color(D::TextMuted));}}
        if(delimited){p.setPen(D::color(D::BorderStrong));for(int visual=1;visual<count();++visual){const int col=logicalIndex(visual);if(isSectionHidden(col))continue;const int x=sectionViewportPosition(col);
            bool inside=false;for(const auto& group:bands)inside|=visual>visualIndex(group.first.first)&&visual<=visualIndex(group.first.second);p.drawLine(x,inside?30:8,x,height()-8);}}
    }
};
class LeaderboardTable final:public QTableWidget {
    QString expandedOperator_,hoverAction_;
    int expandedRow_{-1};
    QHash<QString,social::MinerProfile> profiles_;
    bool canLink_{};
    void toggleProfile(int row){
        const auto* identity=item(row,0);
        if(!identity)return;
        const auto id=identity->data(Qt::UserRole).toString();
        if(id.isEmpty())return;
        expandedOperator_=expandedOperator_==id?QString{}:id;
        refreshExpandedProfile();
    }
    void layoutColumns(){
        if(columnCount()!=12)return;const int inner=leaderboardInnerWidth(this),bar=inner-viewport()->width();
        auto widths=leaderboardTextWidths(inner,!isColumnHidden(11));widths[5]=qMax(40,widths[5]-bar); // a scroll bar narrows the last column only
        auto* header=horizontalHeader();header->setStretchLastSection(false);header->setSectionResizeMode(11,QHeaderView::Fixed);header->resizeSection(11,LeaderboardGapWidth);
        for(int col=0;col<6;++col){header->setSectionResizeMode(col,QHeaderView::Fixed);header->resizeSection(col,widths[col]);}
    }
    void setHoverAction(const QString& action){
        if(hoverAction_==action)return;
        hoverAction_=action;viewport()->setCursor(action.isEmpty()?Qt::ArrowCursor:Qt::PointingHandCursor);viewport()->update();
    }
public:
    // (action, operator id): "mention", "messages", "link", "copy-id".
    std::function<void(QString,QString)> onProfileAction;
    explicit LeaderboardTable(QWidget* parent=nullptr):QTableWidget(0,12,parent){setColumnHidden(11,true);setProperty("leaderboardHoverRow",-1);setItemDelegate(new LeaderboardDelegate(this));setShowGrid(false);setMouseTracking(true);setFrameShape(QFrame::NoFrame);setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);setMinimumHeight(100);
        verticalHeader()->setMinimumSectionSize(LeaderboardRowHeight);verticalHeader()->setDefaultSectionSize(LeaderboardRowHeight);
        connect(this,&QTableWidget::cellClicked,this,[this](int row,int){toggleProfile(row);});
    }
    void showLargestGap(bool show){setColumnHidden(11,!show);layoutColumns();updateGeometry();}
    // Widths from the shared formula, also after the view set its columns up and each time the table is shown again.
    void relayout(){layoutColumns();}
    void resetExpandedProfile(){expandedOperator_.clear();refreshExpandedProfile();}
    void setProfiles(QHash<QString,social::MinerProfile> profiles,bool canLink){profiles_=std::move(profiles);canLink_=canLink;}
    QString expandedOperator()const{return expandedOperator_;}
    // The sheet under the expanded row, in viewport coordinates; empty when closed.
    QRect profilePanelRect()const{
        if(expandedRow_<0||isRowHidden(expandedRow_))return {};
        return QRect(0,rowViewportPosition(expandedRow_)+LeaderboardRowHeight,viewport()->width(),rowHeight(expandedRow_)-LeaderboardRowHeight);
    }
    QVector<MinerProfileItem> profileItems()const{
        const auto panel=profilePanelRect();const auto found=profiles_.constFind(expandedOperator_);
        if(panel.isEmpty()||found==profiles_.cend())return {};
        return MinerProfilePanel::layout(*found,panel,canLink_);
    }
    void refreshExpandedProfile(){
        expandedRow_=-1;
        for(int row=0;row<rowCount();++row){
            const auto* identity=item(row,0);
            const bool expanded=identity&&!expandedOperator_.isEmpty()&&identity->data(Qt::UserRole).toString()==expandedOperator_
                &&profiles_.contains(expandedOperator_);
            if(expanded)expandedRow_=row;
            setRowHeight(row,LeaderboardRowHeight+(expanded?MinerProfilePanelHeight:0));
        }
        setHoverAction({});
        updateGeometry();if(parentWidget())parentWidget()->updateGeometry();viewport()->update();
    }
    QSize sizeHint()const override{int height=0;for(int i=0;i<rowCount();++i)if(!isRowHidden(i))height+=rowHeight(i);return {1100,58+qMax(LeaderboardRowHeight,height)+2};}
    QSize minimumSizeHint()const override{return {0,100};}
protected:
    void paintEvent(QPaintEvent* event)override{
        QTableWidget::paintEvent(event);
        const auto panel=profilePanelRect();
        if(panel.isEmpty()||!panel.intersects(viewport()->rect()))return;
        QPainter painter(viewport());
        MinerProfilePanel::paint(painter,profileItems(),panel,hoverAction_);
    }
    void keyPressEvent(QKeyEvent* event)override{
        const int key=event->key();
        if((key==Qt::Key_Space||key==Qt::Key_Return||key==Qt::Key_Enter)&&currentRow()>=0){
            if(!event->isAutoRepeat())toggleProfile(currentRow());
            event->accept();return;
        }
        QTableWidget::keyPressEvent(event);
    }
    // The sheet is not part of the row: a click on it acts on the sheet and
    // never folds the row back.
    void mousePressEvent(QMouseEvent* event)override{
        if(profilePanelRect().contains(event->position().toPoint())){event->accept();return;}
        QTableWidget::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event)override{
        const auto at=event->position().toPoint();
        if(profilePanelRect().contains(at)){
            const auto action=MinerProfilePanel::hit(profileItems(),at);
            if(!action.isEmpty()&&event->button()==Qt::LeftButton&&onProfileAction)onProfileAction(action,expandedOperator_);
            event->accept();return;
        }
        QTableWidget::mouseReleaseEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event)override{
        const auto at=event->position().toPoint();const bool sheet=profilePanelRect().contains(at);
        setHoverAction(sheet?MinerProfilePanel::hit(profileItems(),at):QString{});
        const int row=sheet?-1:indexAt(at).row();if(property("leaderboardHoverRow").toInt()!=row){setProperty("leaderboardHoverRow",row);viewport()->update();}QTableWidget::mouseMoveEvent(event);}
    bool viewportEvent(QEvent* event)override{if(event->type()==QEvent::Leave){setProperty("leaderboardHoverRow",-1);setHoverAction({});viewport()->update();}if(event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{layoutColumns();if(expandedRow_>=0)refreshExpandedProfile();});return QTableWidget::viewportEvent(event);}
    void showEvent(QShowEvent* event)override{QTableWidget::showEvent(event);layoutColumns();}
    void resizeEvent(QResizeEvent* event)override{QTableWidget::resizeEvent(event);layoutColumns();QPainterPath p;const auto b=QRectF(rect());p.moveTo(b.topLeft());p.lineTo(b.topRight());p.lineTo(b.right(),b.bottom()-12);p.quadTo(b.bottomRight(),QPointF(b.right()-12,b.bottom()));p.lineTo(b.left()+12,b.bottom());p.quadTo(b.bottomLeft(),QPointF(b.left(),b.bottom()-12));p.closeSubpath();setMask(QRegion(p.toFillPolygon().toPolygon()));}
};
class LeaderboardStack final:public QStackedWidget {
public:
    QSize sizeHint()const override{return currentWidget()?currentWidget()->sizeHint():QSize(1100,160);}
    QSize minimumSizeHint()const override{return {0,100};}
};
}
