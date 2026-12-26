#pragma once
#include "ui/merit_palette.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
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
#include <QHelpEvent>
#include <QToolTip>
#include <functional>

namespace pgn::ui {
namespace D=SocialDark;
// Presentation roles only. The existing model's exact values, provenance and
// canonical ID remain authoritative; no rank, presence or award is fabricated.
enum LeaderboardRole { LeaderboardOwnRole=Qt::UserRole+180, LeaderboardRankRole, LeaderboardMeritRole,
                       LeaderboardMeritAbove40Role, LeaderboardInkRole, LeaderboardFaceRole };
constexpr int LeaderboardRowHeight=39,LeaderboardHeaderHeight=39;
constexpr quint64 LeaderboardMeritColorStart=3000;
inline bool leaderboardAwardColumn(int col){return col>=6&&col<=10;}
// The widths of the six text columns of the miners (Miner, Positions, Reported, Validated, Audits, Last activity) for
// a table of that inner width, with or without its Largest gap column. The Top 100 takes its Miner and Positions widths
// from here, so the columns both tables share never move from one to the other (Alex 20 Dec 2026, 23:55).
constexpr int LeaderboardAwardWidth=50,LeaderboardGapWidth=140;
// The colour of a rosette count, Q G S B R, in both tables; a zero stays quiet (Alex 20 Dec 2026, 23:55).
inline QColor leaderboardRosetteInk(int rosette){
    const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
    return rosette<=0?QColor("#b7dbd6"):meritColor(tiers[qMin(rosette,4)-1]);
}
inline std::array<int,6> leaderboardTextWidths(int available,bool gap){
    // As the page is wide, close to the mockup's columns; on a small window each gives a little, so nothing has to be scrolled.
    const int close[]{206,104,84,84,80,100},ease[]{264,148,116,116,110,130},weights[]{4,2,1,1,1,1};
    const int g=(gap?LeaderboardGapWidth:0)+5*LeaderboardAwardWidth,tight=658+g,roomy=884+g;const int extra=qMax(0,available-roomy);int used=g;std::array<int,6> widths{};
    for(int col=0;col<6;++col){widths[col]=available>=roomy?ease[col]+extra*weights[col]/10:close[col]+(ease[col]-close[col])*qMax(0,available-tight)/(roomy-tight);used+=widths[col];}
    // Integer remainder belongs to the identity, never a surprise scroll.
    if(available>=tight)widths[0]+=available-used;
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
    std::function<QPair<int,double>(const QString&)> climbed;   // places a miner just gained, and how visible its arrow is
    std::function<QPair<QString,double>(const QString&,int)> rolled;   // what a cell said before the last reading, and how far its figures have rolled
    bool opens{};   // a row opens a sheet: its last column keeps room for an arrow
    static constexpr int ArrowRoom=34;
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&)const override{return {80,LeaderboardRowHeight};}
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        p->save();p->setClipRect(option.rect);p->setRenderHint(QPainter::Antialiasing);
        const bool selected=option.state&QStyle::State_Selected,hover=(option.state&QStyle::State_MouseOver)||(parent()&&parent()->property("leaderboardHoverRow").toInt()==index.row()),own=index.data(LeaderboardOwnRole).toBool();
        const bool open=opens&&option.rect.height()>LeaderboardRowHeight;   // its sheet is under it
        auto summary=option.rect;summary.setHeight(qMin(summary.height(),LeaderboardRowHeight));
        p->fillRect(summary,D::color(open||(selected&&!opens)?D::Selected:hover||selected?D::Hover:own?D::Surface:D::Base));
        p->setPen(D::color(open?D::BorderStrong:D::Border));p->drawLine(summary.bottomLeft(),summary.bottomRight());
        QFont body("Segoe UI");body.setPixelSize(13);p->setFont(body);p->setPen(D::color(D::TextSoft));
        const auto id=index.siblingAtColumn(0).data(Qt::UserRole).toString();
        if(index.column()==0){
            const auto name=index.data().toString();
            const auto rect=summary;const auto rank=index.data(LeaderboardRankRole).toLongLong();
            QFont small("Segoe UI");small.setPixelSize(12);p->setFont(small);p->setPen(D::color(D::TextMuted));p->drawText(QRect(rect.left()+4,rect.top(),30,38),Qt::AlignCenter,QString::number(rank));
            small.setPixelSize(11);const QRect avatar(rect.left()+42,rect.top()+7,24,24);
            if(!SocialDrawFace(p,avatar,index.data(LeaderboardFaceRole).toString())&&!SocialDrawFace(p,avatar,id)){
                p->setPen(Qt::NoPen);p->setBrush(SocialAvatarColor(id));p->drawEllipse(avatar);
            small.setWeight(QFont::DemiBold);p->setFont(small);p->setPen(D::color(D::Text));p->drawText(avatar,Qt::AlignCenter,SocialAvatarInitials(id,name));}
            const int x=avatar.right()+9,all=rect.right()-x-8;const auto gained=climbed?climbed(id):QPair<int,double>{};
            const int w=gained.first?all-34:all;   // the arrow stands at the end of the line of the name
            if(gained.first){
                p->setOpacity(gained.second);p->setPen(Qt::NoPen);p->setBrush(D::color(D::Accent));const double ax=x+all-22,ay=rect.top()+12;
                p->drawPolygon(QPolygonF{{ax-5,ay+4},{ax,ay-4},{ax+5,ay+4}});
                QFont places("Consolas");places.setPixelSize(12);p->setFont(places);p->setPen(D::color(D::Accent));p->drawText(QRectF(ax+8,ay-8,18,16),Qt::AlignLeft|Qt::AlignVCenter,QString::number(gained.first));p->setOpacity(1);}
            body.setPixelSize(14);body.setWeight(QFont::DemiBold);p->setFont(body);p->setPen(D::color(D::Text));
            // Your own row carries a "You" badge after the name (Robert, 7 December).
            const int badgeWidth=own?28:0,badgeGap=own?6:0;
            const auto shown=SocialNameInRoom(p->fontMetrics(),name,qMax(0,w-badgeWidth-badgeGap),true);   // its key is written just under it
            p->drawText(QRect(x,rect.top()+2,w,19),Qt::AlignVCenter,shown);
            if(own){
                const QRect badge(x+qMin(p->fontMetrics().horizontalAdvance(shown),qMax(0,w-badgeWidth-badgeGap))+badgeGap,rect.top()+4,badgeWidth,15);
                p->setPen(Qt::NoPen);p->setBrush(D::color(D::AccentDeep));p->drawRoundedRect(badge,7,7);
                QFont tag("Segoe UI");tag.setPixelSize(10);tag.setWeight(QFont::DemiBold);p->setFont(tag);p->setPen(D::color(D::Accent));
                p->drawText(badge,Qt::AlignCenter,QStringLiteral("You"));
            }
            p->setPen(D::color(D::TextMuted));QRect under(x,rect.top()+21,all,14);QFont mono("Consolas");mono.setPixelSize(11);p->setFont(mono);
            const auto key=p->fontMetrics().elidedText(id.size()>30?id.left(14)+QChar(0x2026)+id.right(12):id,Qt::ElideMiddle,all);
            p->drawText(under,Qt::AlignVCenter,key);under.setLeft(x+p->fontMetrics().horizontalAdvance(key));
            // A miner shown by its key only read as anonymous with no reason (Alex, 9 Dec): say why.
            if(name.startsWith(QStringLiteral("Miner "))&&!id.isEmpty()&&(name.contains(id.left(8))||name.contains(id.left(4)+QChar(0x2026)))){
                small.setWeight(QFont::Normal);p->setFont(small);
                for(const auto& why:{QStringLiteral(" · No public name linked yet"),QStringLiteral(" · no name")})if(p->fontMetrics().horizontalAdvance(why)<=under.width()){p->drawText(under,Qt::AlignVCenter,why);break;}}
            if(own||open){p->setPen(Qt::NoPen);p->setBrush(D::color(D::Accent));if(open)p->drawRect(QRect(rect.left(),rect.top(),3,rect.height()));else p->drawRoundedRect(QRect(rect.left()+1,rect.top()+8,3,22),1,1);}
        }else{
            // The profile and accessible description retain the exact values.
            const bool award=leaderboardAwardColumn(index.column()),last=opens&&index.column()==5;p->setPen(D::color(award?D::TextMuted:D::TextSoft));
            const auto merit=index.data(LeaderboardMeritRole);
            const QColor meritTone=merit.isValid()?leaderboardMeritColor(merit.toULongLong(),index.data(LeaderboardMeritAbove40Role).toBool()):QColor{};
            const auto text=index.data().toString();const int parted=merit.isValid()?text.indexOf(QStringLiteral(" · M")):-1;   // a gap and its merit
            if(merit.isValid()&&parted<0)p->setPen(meritTone);   // the merit's column differs from Miners to Top 100
            if(const auto ink=index.data(LeaderboardInkRole);ink.isValid())p->setPen(ink.value<QColor>());
            const QRect textRect=award?summary.adjusted(2,0,-2,0):last?summary.adjusted(6,0,-ArrowRoom,0):summary.adjusted(6,0,-6,0);
            // Ten thousand rosettes in a narrow column: smaller figures, never a number cut in the middle.
            if(award)while(body.pixelSize()>9&&p->fontMetrics().horizontalAdvance(text)>textRect.width()){body.setPixelSize(body.pixelSize()-1);p->setFont(body);}
            const auto before=rolled?rolled(id,index.column()):QPair<QString,double>{};
            if(!before.first.isEmpty()&&before.second<1&&parted<0){
                const int wide=std::max(p->fontMetrics().horizontalAdvance(text),p->fontMetrics().horizontalAdvance(before.first));
                motion::rollText(*p,last?QRectF(textRect):QRectF(textRect.center().x()-wide/2.,textRect.top(),wide,textRect.height()),before.first,text,before.second,p->pen().color(),last);
            }else if(parted>=0){
                const auto gap=text.left(parted+3),tail=text.mid(parted+3);auto strong=body;strong.setWeight(QFont::DemiBold);
                const int a=p->fontMetrics().horizontalAdvance(gap),b=QFontMetrics(strong).horizontalAdvance(tail),x=textRect.center().x()-(a+b)/2;
                p->drawText(QRect(x,textRect.top(),a+2,textRect.height()),Qt::AlignVCenter,gap);p->setFont(strong);p->setPen(meritTone);p->drawText(QRect(x+a,textRect.top(),b+4,textRect.height()),Qt::AlignVCenter,tail);
            }else p->drawText(textRect,last?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignCenter,award?p->fontMetrics().elidedText(text,Qt::ElideRight,textRect.width()):text);
            if(last)MinerProfilePanel::drawIcon(*p,QRectF(summary.right()-23,summary.center().y()-6,13,13),open?"up":"down",D::color(open||hover?D::Accent:D::TextMuted));
        }
        if((option.state&QStyle::State_HasFocus)&&!open){p->setBrush(Qt::NoBrush);p->setPen(QPen(D::color(D::AccentDim),1));p->drawRoundedRect(summary.adjusted(2,2,-2,-3),4,4);}
        p->restore();
    }
};
class LeaderboardHeader final:public QHeaderView {
    int focused_{1},hovered_{-1};
public:
    std::function<void(int)> onSort;
    // The words of the seven text columns (the last one is column 11), and what each counts: written before them on the
    // same line where there is room. The miners and the Top 100 alike (Alex 20 Dec 2026, 23:35: one look).
    QStringList captions{"Miner","Positions","Reported","Validated","Audits","Last block","Largest gap"},groups{"","VALIDATED","TICKETS","TICKETS","VALIDATED","",""};
    explicit LeaderboardHeader(QWidget* parent):QHeaderView(Qt::Horizontal,parent){
        setFocusPolicy(Qt::StrongFocus);setSectionsClickable(true);setSortIndicatorShown(true);setHighlightSections(false);setMouseTracking(true);setFixedHeight(LeaderboardHeaderHeight);setDefaultAlignment(Qt::AlignRight|Qt::AlignVCenter);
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
        if(!r.isValid())return;const bool award=leaderboardAwardColumn(col),sorted=sortIndicatorSection()==col&&!award;
        p->save();p->setRenderHint(QPainter::Antialiasing);p->fillRect(r,D::color(col==hovered_&&!award?D::Raised:D::Hover));
        p->setPen(D::color(D::BorderStrong));p->drawLine(r.bottomLeft(),r.bottomRight());
        QFont font("Segoe UI");font.setPixelSize(11);font.setWeight(QFont::DemiBold);p->setFont(font);p->setPen(D::color(sorted?D::Accent:D::TextMuted));
        if(award){
            const auto icon=qvariant_cast<QIcon>(model()->headerData(col,orientation(),Qt::DecorationRole));const int x=r.center().x()-13;
            icon.paint(p,QRect(x,r.top()+10,16,19));p->drawText(QRect(x+20,r.top(),12,r.height()-1),Qt::AlignLeft|Qt::AlignVCenter,QString("QGSBR").mid(col-6,1));
        }else{
            const bool last=col==5&&visualIndex(col)==count()-1;const int arrow=sorted?14:0;
            const QRect room=(col==0?r.adjusted(42,0,-8,0):last?r.adjusted(6,0,-LeaderboardDelegate::ArrowRoom,0):r.adjusted(6,0,-6,0)).adjusted(0,0,0,-1);
            const auto wide=[&](const QString& words){return p->fontMetrics().horizontalAdvance(words)+arrow;};
            const auto word=captions.value(qMin(col,6)),group=groups.value(qMin(col,6));
            const auto full=group.isEmpty()?word:group.left(1)+group.mid(1).toLower()+" "+word.toLower();
            const auto shown=wide(full)<=room.width()?full:word;const int w=wide(shown),x=col==0?room.left():last?room.right()-w+1:room.center().x()-w/2;
            if(col==0)p->drawText(QRect(r.left()+4,r.top(),30,r.height()-1),Qt::AlignCenter,"#");
            p->drawText(QRect(x,room.top(),room.right()-x+2,room.height()),Qt::AlignLeft|Qt::AlignVCenter,shown);
            if(sorted)MinerProfilePanel::drawIcon(*p,QRectF(x+w-11,r.center().y()-5,11,11),sortIndicatorOrder()==Qt::AscendingOrder?"up":"down",D::color(D::Accent));
        }
        if(hasFocus()&&focused_==col){p->setBrush(Qt::NoBrush);p->setPen(QPen(D::color(D::AccentDim),2));p->drawRoundedRect(r.adjusted(3,3,-3,-3),5,5);}
        p->restore();
    }
};
class LeaderboardTable final:public QTableWidget {
    QString expandedOperator_,hoverAction_;
    int expandedRow_{-1};
    QHash<QString,social::MinerProfile> profiles_;
    bool canLink_{};
    // The page of the mockup stands over the sheet; what is painted here is then only the ground behind it.
    bool paged_{};int pageHeight_{521};
    void moved(){if(paged_&&onSheetMoved)onSheetMoved();}
public:
    void toggleProfile(int row){
        const auto* identity=item(row,0);
        if(!identity)return;
        const auto id=identity->data(Qt::UserRole).toString();
        if(id.isEmpty())return;
        const bool change=!expandedOperator_.isEmpty();expandedOperator_=expandedOperator_==id?QString{}:id;
        if(found_)found_->finish();
        refreshExpandedProfile();if(!expandedOperator_.isEmpty()&&hasCareer(profiles_[id]))reveal(change?motion::Change:motion::Reveal);
        if(onExpanded)onExpanded(expandedOperator_);
    }
private:
    motion::Motion* found_{};    // a Gold of the open miner has just come: its bar grows and its line is lit
    motion::Motion* counted_{};  // a new reading of the ranking: the figures that changed roll
    motion::Motion* opened_{};   // the bars of the graph rise
    static constexpr int FoundMs=1800,CountMs=620;
    void reveal(int ms){if(!opened_)opened_=new motion::Motion(viewport(),[this]{return profilePanelRect();});opened_->play(ms,QEasingCurve::Linear);}
    mutable QVector<MinerProfileItem> sheet_;mutable QRect sheetFor_;   // laid out once for each change, not at each picture
    QHash<QString,QHash<int,QString>> cells_,changed_;                  // what the cells said, and which of them changed
    QHash<QString,QHash<int,QString>> words()const{QHash<QString,QHash<int,QString>> out;
        for(int row=0;row<rowCount();++row)if(const auto* identity=item(row,0)){auto& line=out[identity->data(Qt::UserRole).toString()];for(int col=1;col<columnCount();++col)if(const auto* cell=item(row,col))line.insert(col,cell->text());}
        return out;}
    QRect countedArea()const{
        QRect area=profilePanelRect();for(int row=0;row<rowCount();++row)if(!isRowHidden(row)&&item(row,0)&&changed_.contains(item(row,0)->data(Qt::UserRole).toString()))area|=QRect(0,rowViewportPosition(row),viewport()->width(),LeaderboardRowHeight);
        return area&viewport()->rect();}
    void pointDay(qint64 day){
        const auto it=profiles_.find(expandedOperator_);if(it==profiles_.end()||it->careerDay==day)return;
        it->careerDay=day;sheetFor_={};viewport()->update(profilePanelRect());}
    bool moveDay(int key){
        const auto it=profiles_.constFind(expandedOperator_);if(expandedRow_<0||currentRow()!=expandedRow_||it==profiles_.cend()||!hasCareer(*it))return false;
        QVector<qint64> days;for(const auto& part:profileItems())if(part.kind==MinerProfileItem::Day)days.append(part.action.section(':',1,1).toLongLong());
        if(days.isEmpty())return false;
        int at=int(days.indexOf(it->careerDay));if(at<0)at=int(days.size())-1;
        at=key==Qt::Key_Home?0:key==Qt::Key_End?int(days.size())-1:std::clamp(at+(key==Qt::Key_Right?1:-1),0,int(days.size())-1);
        pointDay(days[at]);return true;}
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
    // ---- One miner passes another (Alex, 24 Dec 2026, choice 45A). The new order is in the table at once; its rows,
    // drawn once in it, glide from their old places. The row that climbs goes over the others, its number
    // rolls, and an arrow tells the places gained for ten seconds. Another period, another sort, a search or the first
    // ranking read are no overtaking. With the pointer on the table no row moves: only the light and the arrow show.
    static constexpr int GlideMs=620,RollMs=400,LightMs=1600,ArrowMs=10000;
    struct Place{int top{},height{};qint64 rank{};QString value;};
    QString reading_;QHash<QString,Place> was_;QHash<QString,int> climbed_;
    QPixmap after_;bool glides_{},photo_{},leaving_{},glided_{};
    motion::Motion* overtake_{};motion::Motion* arrowOut_{};QTimer arrowTime_;
    QHash<QString,Place> places(int valueColumn)const{QHash<QString,Place> out;
        for(int row=0;row<rowCount();++row){const auto* identity=item(row,0);if(!identity||isRowHidden(row))continue;
            const auto* value=item(row,valueColumn);out.insert(identity->data(Qt::UserRole).toString(),{rowViewportPosition(row),rowHeight(row),identity->data(LeaderboardRankRole).toLongLong(),value?value->text():QString{}});}
        return out;}
    QPixmap picture(){photo_=true;const auto shot=viewport()->grab();photo_=false;return shot;}
    double sinceStart()const{return overtake_&&overtake_->moving()?overtake_->at()*LightMs:LightMs;}
    bool gliding()const{return glides_&&sinceStart()<GlideMs;}
    // Once the rows are at their place, only those that climbed are painted again.
    QRect movingArea()const{
        if(gliding())return viewport()->rect();
        QRect area;for(int row=0;row<rowCount();++row)if(!isRowHidden(row)&&item(row,0)&&climbed_.contains(item(row,0)->data(Qt::UserRole).toString()))area|=QRect(0,rowViewportPosition(row),viewport()->width(),LeaderboardRowHeight);
        return area&viewport()->rect();}
    void forgetArrows(){arrowTime_.stop();climbed_.clear();leaving_=false;}
    void paintOvertaking(QPaintEvent* event){
        QPainter p(viewport());p.setClipRegion(event->region());const double ms=sinceStart();
        if(gliding()){
            const double at=motion::standard().valueForProgress(ms/GlideMs),scale=after_.devicePixelRatio();const int wide=viewport()->width();
            p.fillRect(viewport()->rect(),D::color(D::Base));
            const auto draw=[&](int row){const auto id=item(row,0)->data(Qt::UserRole).toString();const auto from=was_.constFind(id);const int now=rowViewportPosition(row),high=rowHeight(row);
                const double y=from==was_.cend()?now:motion::between(from->top,now,at);if(y>viewport()->height()||y+high<0)return;
                // A row that comes from outside the view has no picture there: it is drawn where it can be, whole.
                if(climbed_.contains(id))material::shadow(p,QRectF(6,y+2,wide-12,high-4),6,14*motion::bump(ms,0,GlideMs),1.4);
                p.drawPixmap(QRectF(0,y,wide,high),after_,QRectF(0,now*scale,wide*scale,high*scale));
                if(now<0||now+high>viewport()->height())return;
                if(climbed_.contains(id)&&from!=was_.cend()){p.save();p.translate(0,y-now);rollValue(p,row,from->value,ms);p.restore();lightRow(p,QRectF(0,y,wide,LeaderboardRowHeight),ms);}};
            for(int row=0;row<rowCount();++row)if(!isRowHidden(row)&&!climbed_.contains(item(row,0)->data(Qt::UserRole).toString()))draw(row);
            for(int row=rowCount()-1;row>=0;--row)if(!isRowHidden(row)&&climbed_.contains(item(row,0)->data(Qt::UserRole).toString()))draw(row);
            return;}
        for(int row=0;row<rowCount();++row)if(!isRowHidden(row)&&climbed_.contains(item(row,0)->data(Qt::UserRole).toString()))lightRow(p,QRectF(0,rowViewportPosition(row),viewport()->width(),LeaderboardRowHeight),ms);}
    void lightRow(QPainter& p,const QRectF& row,double ms)const{
        // Lifted while it passes the others, then its new place is lit by one light that crosses it.
        const double lifted=motion::bump(ms,0,GlideMs*1.25);p.save();p.setRenderHint(QPainter::Antialiasing);
        if(lifted>0){QLinearGradient edge(row.topLeft(),row.topRight());edge.setColorAt(0,D::color(D::Accent,qRound(210*lifted)));edge.setColorAt(1,D::color(D::Accent,qRound(50*lifted)));
            p.setPen(QPen(QBrush(edge),1.2));p.setBrush(D::color(D::Accent,qRound(16*lifted)));p.drawRoundedRect(row.adjusted(2.5,1.5,-2.5,-2.5),6,6);}
        motion::sweep(p,row.adjusted(0,0,0,-1),D::color(D::Accent),motion::part(ms,GlideMs*.6,LightMs));p.restore();}
    int valueColumn_{};
    void rollValue(QPainter& p,int row,const QString& before,double ms)const{
        const auto* cell=item(row,valueColumn_);if(!valueColumn_||!cell||cell->text()==before||ms>=RollMs)return;
        const QRect area=visualItemRect(cell);const QRect summary(area.left(),area.top(),area.width(),LeaderboardRowHeight);
        p.fillRect(summary.adjusted(1,0,0,-1),D::color(cell->data(LeaderboardOwnRole).toBool()?D::Surface:D::Base));
        QFont body("Segoe UI");body.setPixelSize(13);p.setFont(body);motion::rollText(p,summary.adjusted(10,0,-14,0),before,cell->text(),ms/RollMs,D::color(D::TextSoft),true);}
public:
    // Around a new filling of the table. `reading` names what is shown (period, sort, search, first or saved ranking):
    // only two fillings of the same reading are compared.
    void beginReading(){if(overtake_)overtake_->finish();glides_=false;after_={};was_=places(valueColumn_);cells_=words();}
    void endReading(const QString& reading,int valueColumn,bool ranked){
        const bool again=reading==reading_&&!cells_.isEmpty(),same=again&&!was_.isEmpty()&&ranked;reading_=reading;valueColumn_=valueColumn;
        countAgain(again);
        if(!same){was_.clear();forgetArrows();return;}
        QHash<QString,int> gained;const auto now=places(valueColumn);
        for(auto it=now.cbegin();it!=now.cend();++it)if(const auto old=was_.constFind(it.key());old!=was_.cend()&&old->rank>it->rank)gained.insert(it.key(),int(old->rank-it->rank));
        if(gained.isEmpty()||!motion::Motion::possible(viewport())){was_.clear();if(!gained.isEmpty())forgetArrows();return;}
        forgetArrows();climbed_=gained;glides_=!viewport()->rect().contains(viewport()->mapFromGlobal(QCursor::pos()));if(glides_)after_=picture();
        if(!overtake_){overtake_=new motion::Motion(viewport(),[this]{return movingArea();});overtake_->onDone=[this]{glides_=false;after_={};was_.clear();viewport()->update();};
            arrowTime_.setSingleShot(true);connect(&arrowTime_,&QTimer::timeout,this,[this]{leaving_=true;arrowOut_->play(motion::Change);});
            arrowOut_=new motion::Motion(viewport(),[this]{return movingArea();});arrowOut_->onDone=[this]{if(!leaving_)return;forgetArrows();viewport()->update();};
            static_cast<LeaderboardDelegate*>(itemDelegate())->climbed=[this](const QString& id)->QPair<int,double>{
                const int places=photo_?0:climbed_.value(id);return {places,!places?0.:leaving_?1-arrowOut_->at():motion::part(sinceStart(),GlideMs,GlideMs+motion::Change)};};}
        overtake_->play(LightMs,QEasingCurve::Linear);arrowTime_.start(ArrowMs);}
    // The figures of a reading that differ from the one before roll, in their row and in the open sheet.
    void countAgain(bool same){
        QHash<QString,QHash<int,QString>> changed;
        if(same){const auto now=words();for(auto it=now.cbegin();it!=now.cend();++it)if(const auto old=cells_.constFind(it.key());old!=cells_.cend())
            for(auto cell=it->cbegin();cell!=it->cend();++cell)if(const auto from=old->value(cell.key());!from.isEmpty()&&from!=cell.value())changed[it.key()].insert(cell.key(),from);}
        cells_.clear();if(same&&changed.isEmpty())return;   // read again unchanged: what is rolling goes on
        const auto sheet=profiles_.find(expandedOperator_);
        if(!same){changed_.clear();if(counted_)counted_->finish();if(sheet!=profiles_.end()&&sheet->before){sheet->before.reset();sheetFor_={};}return;}
        changed_=changed;
        if(!counted_){counted_=new motion::Motion(viewport(),[this]{return countedArea();});counted_->onDone=[this]{changed_.clear();};
            static_cast<LeaderboardDelegate*>(itemDelegate())->rolled=[this](const QString& id,int col)->QPair<QString,double>{
                if(photo_||gliding()||!counted_->moving())return {};return {changed_.value(id).value(col),counted_->at()*FoundMs/CountMs};};}
        counted_->play(FoundMs,QEasingCurve::Linear);}
    motion::Motion* overtaking()const{return overtake_;}int placesGained(const QString& id)const{return climbed_.value(id);}
    motion::Motion* finding()const{return found_;}motion::Motion* counting()const{return counted_;}motion::Motion* opening()const{return opened_;}
    // (action, operator id): "mention", "messages", "link", "copy-id", "block:<hash>", "span:<days>", "day:<Julian day>[:<first day>]",
    // "compare", "alone", "golds", "recent", "streak", "work", "identity", "award:<rosette>".
    std::function<void(QString,QString)> onProfileAction;
    explicit LeaderboardTable(QWidget* parent=nullptr):QTableWidget(0,12,parent){setColumnHidden(11,true);setProperty("leaderboardHoverRow",-1);{auto* rows=new LeaderboardDelegate(this);rows->opens=true;setItemDelegate(rows);}setShowGrid(false);setMouseTracking(true);setFrameShape(QFrame::NoFrame);setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);setMinimumHeight(100);
        verticalHeader()->setMinimumSectionSize(LeaderboardRowHeight);verticalHeader()->setDefaultSectionSize(LeaderboardRowHeight);
        // A click leaves neither a frame nor a lit row behind it; the keyboard still moves through the rows after Tab.
        setFocusPolicy(Qt::TabFocus);
        connect(this,&QTableWidget::cellClicked,this,[this](int row,int){toggleProfile(row);clearSelection();});
        connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{moved();});
    }
    void showLargestGap(bool show){setColumnHidden(11,!show);layoutColumns();updateGeometry();}
    // Widths from the shared formula, also after the view set its columns up and each time the table is shown again.
    void relayout(){layoutColumns();}
    void resetExpandedProfile(){expandedOperator_.clear();refreshExpandedProfile();}
    // The day pointed at, the miner beside and what is still moving belong to the open sheet, not to a reading.
    void setProfiles(QHash<QString,social::MinerProfile> profiles,bool canLink){
        const auto old=profiles_.constFind(expandedOperator_);const auto now=profiles.find(expandedOperator_);
        if(old!=profiles_.cend()&&now!=profiles.end()){
            now->careerDay=old->careerDay;if(!now->other)now->other=old->other;if(found_&&found_->moving())now->careerBefore=old->careerBefore;
            const bool same=now->positions==old->positions&&now->rosettes==old->rosettes&&now->validated==old->validated&&now->reported==old->reported&&now->audits==old->audits&&now->lastBlock==old->lastBlock;
            if(same)now->before=old->before;else{auto was=std::make_shared<social::MinerProfile>(*old);was->before.reset();was->other.reset();now->before=std::move(was);}}
        profiles_=std::move(profiles);canLink_=canLink;sheetFor_={};}
    // Another miner beside the one whose sheet is open; nothing: alone again.
    void setCompared(const QString& id,std::shared_ptr<const social::MinerProfile> other){
        const auto it=profiles_.find(id);if(it==profiles_.end()||it->other==other)return;
        const bool change=bool(it->other)!=bool(other)||(other&&it->other->id!=other->id);it->other=std::move(other);sheetFor_={};
        if(id==expandedOperator_){viewport()->update();if(change)reveal(motion::Change);}}
    // Where an action of the sheet stands, in viewport coordinates.
    QRect placeOf(const QString& action)const{return MinerProfilePanel::placeOf(profileItems(),action);}
    QString expandedOperator()const{return expandedOperator_;}
    std::function<void()> onSheetMoved;        // the page over the sheet has to follow it
    void setPaged(bool paged){if(paged_==paged)return;paged_=paged;refreshExpandedProfile();}
    void setPageHeight(int height){if(height<=0||height==pageHeight_)return;pageHeight_=height;if(paged_&&expandedRow_>=0)refreshExpandedProfile();}
    int expandedRow()const{return expandedRow_;}
    // The place of the page, in viewport coordinates: with its row, also while that row glides to a new place.
    QRect pageRect()const{
        auto rect=profilePanelRect();if(rect.isEmpty()||!gliding())return rect;const auto from=was_.constFind(expandedOperator_);
        if(from!=was_.cend())rect.moveTop(qRound(motion::between(from->top,rowViewportPosition(expandedRow_),motion::standard().valueForProgress(sinceStart()/GlideMs)))+LeaderboardRowHeight);
        return rect;}
    std::function<void(QString)> onExpanded;   // the miner whose sheet has just opened, or nothing
    // What the chain says of the open miner. before: the same miner before a Gold that has just come, if one did.
    void setCareer(const QString& id,std::shared_ptr<const social::MinerCareer> now,std::shared_ptr<const social::MinerCareer> before,int span){
        const auto it=profiles_.find(id);if(it==profiles_.end())return;
        const bool first=!it->career,wider=it->careerSpan!=span,moving=found_&&found_->moving()&&it->career&&now&&it->career->tip==now->tip;
        it->career=std::move(now);if(!moving||before)it->careerBefore=std::move(before);it->careerSpan=span;
        if(id!=expandedOperator_)return;
        refreshExpandedProfile();if((first||wider)&&hasCareer(*it))reveal(first?motion::Reveal:motion::Change);
        if(!it->careerBefore||moving)return;
        if(!found_)found_=new motion::Motion(viewport(),[this]{return profilePanelRect();});
        found_->play(FoundMs,QEasingCurve::Linear);
    }
    // The sheet under the expanded row, in viewport coordinates; empty when closed.
    QRect profilePanelRect()const{
        if(expandedRow_<0||isRowHidden(expandedRow_))return {};
        return QRect(0,rowViewportPosition(expandedRow_)+LeaderboardRowHeight,viewport()->width(),rowHeight(expandedRow_)-LeaderboardRowHeight);
    }
    QVector<MinerProfileItem> profileItems()const{
        const auto panel=profilePanelRect();const auto found=profiles_.constFind(expandedOperator_);
        if(paged_||panel.isEmpty()||found==profiles_.cend())return {};
        if(sheetFor_!=panel){sheet_=MinerProfilePanel::layout(*found,panel,canLink_);sheetFor_=panel;}
        return sheet_;
    }
    void refreshExpandedProfile(){
        expandedRow_=-1;sheetFor_={};
        for(int row=0;row<rowCount();++row){
            const auto* identity=item(row,0);
            const bool expanded=identity&&!expandedOperator_.isEmpty()&&identity->data(Qt::UserRole).toString()==expandedOperator_
                &&profiles_.contains(expandedOperator_);
            if(expanded)expandedRow_=row;
            setRowHeight(row,LeaderboardRowHeight+(!expanded?0:paged_?pageHeight_:minerProfilePanelHeight(profiles_[expandedOperator_])));
        }
        setHoverAction({});
        updateGeometry();if(parentWidget())parentWidget()->updateGeometry();viewport()->update();moved();
    }
    QSize sizeHint()const override{int height=0;for(int i=0;i<rowCount();++i)if(!isRowHidden(i))height+=rowHeight(i);return {1100,LeaderboardHeaderHeight+qMax(LeaderboardRowHeight,height)+2};}
    QSize minimumSizeHint()const override{return {0,100};}
protected:
    void paintEvent(QPaintEvent* event)override{
        if(paged_&&!photo_&&(gliding()||glided_)){glided_=gliding();QMetaObject::invokeMethod(this,[this]{moved();},Qt::QueuedConnection);}
        if(!photo_&&gliding()){paintOvertaking(event);return;}
        QTableWidget::paintEvent(event);
        if(!photo_&&sinceStart()<LightMs)paintOvertaking(event);
        const auto panel=profilePanelRect();
        if(panel.isEmpty()||!panel.intersects(viewport()->rect()))return;
        QPainter painter(viewport());
        if(paged_){painter.fillRect(panel,QColor("#071e27"));painter.fillRect(QRect(panel.left(),panel.bottom(),panel.width(),1),QColor("#245e69"));return;}
        MinerProfilePanel::paint(painter,profileItems(),panel,hoverAction_,{found_?found_->at():1,counted_?counted_->at():1,opened_?opened_->at():1});
    }
    void keyPressEvent(QKeyEvent* event)override{
        const int key=event->key();
        if((key==Qt::Key_Space||key==Qt::Key_Return||key==Qt::Key_Enter)&&currentRow()>=0){
            if(!event->isAutoRepeat())toggleProfile(currentRow());
            event->accept();return;
        }
        if((key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Home||key==Qt::Key_End)&&moveDay(key)){event->accept();return;}
        if(key==Qt::Key_Escape&&expandedRow_>=0){toggleProfile(expandedRow_);event->accept();return;}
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
        if(gliding())overtake_->finish();   // nothing moves under the pointer
        const auto at=event->position().toPoint();const bool sheet=profilePanelRect().contains(at);
        const auto under=sheet?MinerProfilePanel::hit(profileItems(),at):QString{};
        if(under.startsWith("day:"))for(const auto& part:profileItems())if(part.kind==MinerProfileItem::Day&&part.rect.contains(at)){pointDay(under.section(':',1,1).toLongLong());break;}
        setHoverAction(under);
        const int row=sheet?-1:indexAt(at).row();if(property("leaderboardHoverRow").toInt()!=row){setProperty("leaderboardHoverRow",row);viewport()->update();}QTableWidget::mouseMoveEvent(event);}
    bool viewportEvent(QEvent* event)override{
        if(event->type()==QEvent::ToolTip){const auto* help=static_cast<QHelpEvent*>(event);
            if(profilePanelRect().contains(help->pos())){const auto tip=MinerProfilePanel::tip(profileItems(),help->pos());
                if(tip.isEmpty())QToolTip::hideText();else QToolTip::showText(help->globalPos(),tip,viewport());return true;}}
        if(event->type()==QEvent::Leave){setProperty("leaderboardHoverRow",-1);setHoverAction({});viewport()->update();}if(event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{layoutColumns();if(expandedRow_>=0)refreshExpandedProfile();});return QTableWidget::viewportEvent(event);}
    void showEvent(QShowEvent* event)override{QTableWidget::showEvent(event);layoutColumns();moved();}
    void hideEvent(QHideEvent* event)override{QTableWidget::hideEvent(event);moved();}
    void moveEvent(QMoveEvent* event)override{QTableWidget::moveEvent(event);moved();}
    void resizeEvent(QResizeEvent* event)override{QTableWidget::resizeEvent(event);layoutColumns();QPainterPath p;const auto b=QRectF(rect());p.moveTo(b.topLeft());p.lineTo(b.topRight());p.lineTo(b.right(),b.bottom()-12);p.quadTo(b.bottomRight(),QPointF(b.right()-12,b.bottom()));p.lineTo(b.left()+12,b.bottom());p.quadTo(b.bottomLeft(),QPointF(b.left(),b.bottom()-12));p.closeSubpath();setMask(QRegion(p.toFillPolygon().toPolygon()));}
};
class LeaderboardStack final:public QStackedWidget {
public:
    QSize sizeHint()const override{return currentWidget()?currentWidget()->sizeHint():QSize(1100,160);}
    QSize minimumSizeHint()const override{return {0,100};}
};
}
