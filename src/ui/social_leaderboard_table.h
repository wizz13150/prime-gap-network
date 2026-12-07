#pragma once
#include "ui/social_presentation.h"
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
// Presentation roles only. The existing model's exact values, provenance and
// canonical ID remain authoritative; no rank, presence or award is fabricated.
enum LeaderboardRole { LeaderboardOwnRole=Qt::UserRole+180, LeaderboardRankRole, LeaderboardMeritRole,
                       LeaderboardMeritAbove40Role, LeaderboardProfileRole };
constexpr int LeaderboardRowHeight=36;
constexpr int LeaderboardProfileSummaryHeight=56;
constexpr quint64 LeaderboardMeritColorStart=3000;
inline bool leaderboardAwardColumn(int col){return col>=6&&col<=10;}
inline QColor leaderboardMeritColor(quint64 hundredths,bool above40){
    if(hundredths<LeaderboardMeritColorStart)return QColor("#294950");
    if(above40)return QColor("#5c21aa");
    const auto value=qMin<quint64>(hundredths,4000);
    struct Stop { quint64 merit; QColor color; };
    const Stop stops[]{{LeaderboardMeritColorStart,QColor("#43239f")},
                       {3080,QColor("#0046ad")},{3140,QColor("#005d69")},
                       {3210,QColor("#216322")},{3280,QColor("#775500")},
                       {3370,QColor("#a23404")},{3450,QColor("#bf0021")},
                       {4000,QColor("#792029")}};
    for(size_t i=1;i<std::size(stops);++i){
        const auto& lower=stops[i-1];const auto& upper=stops[i];
        if(value>upper.merit)continue;
        const double part=double(value-lower.merit)/double(upper.merit-lower.merit);
        const auto blend=[part](int a,int b){return qRound(a+(b-a)*part);};
        return QColor(blend(lower.color.red(),upper.color.red()),blend(lower.color.green(),upper.color.green()),
                      blend(lower.color.blue(),upper.color.blue()));
    }
    return stops[std::size(stops)-1].color;
}
class LeaderboardDelegate final:public QStyledItemDelegate {
public:
    explicit LeaderboardDelegate(QObject* parent):QStyledItemDelegate(parent){}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&)const override{return {80,LeaderboardRowHeight};}
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        p->save();p->setClipRect(option.rect);p->setRenderHint(QPainter::Antialiasing);
        const bool selected=option.state&QStyle::State_Selected,hover=(option.state&QStyle::State_MouseOver)||(parent()&&parent()->property("leaderboardHoverRow").toInt()==index.row()),own=index.data(LeaderboardOwnRole).toBool();
        auto summary=option.rect;summary.setHeight(qMin(summary.height(),LeaderboardRowHeight));
        p->fillRect(summary,selected?QColor("#c3ded3"):hover?QColor("#e0ece7"):own?QColor("#e1eee7"):QColor("#eef4f1"));
        p->setPen(QColor("#dbe5df"));p->drawLine(summary.bottomLeft(),summary.bottomRight());
        QFont body("Segoe UI");body.setPixelSize(13);p->setFont(body);p->setPen(QColor("#203c43"));
        if(index.column()==0){
            const auto id=index.data(Qt::UserRole).toString(),name=index.data().toString();
            const auto rect=summary;const auto rank=index.data(LeaderboardRankRole).toLongLong();
            QFont small("Segoe UI");small.setPixelSize(11);p->setFont(small);p->setPen(QColor("#36575f"));p->drawText(QRect(rect.left()+8,rect.top(),26,36),Qt::AlignCenter,QString::number(rank));
            const QRect avatar(rect.left()+42,rect.top()+6,24,24);p->setPen(Qt::NoPen);p->setBrush(SocialAvatarColor(id));p->drawEllipse(avatar);
            small.setWeight(QFont::DemiBold);p->setFont(small);p->setPen(QColor("#214b50"));p->drawText(avatar,Qt::AlignCenter,SocialAvatarInitials(id,name));
            const int x=avatar.right()+10,w=rect.right()-x-10;body.setPixelSize(14);body.setWeight(QFont::DemiBold);p->setFont(body);p->setPen(QColor("#193d38"));
            // Your own row carries a "You" badge after the name (Robert, 7 December).
            const int badgeWidth=own?28:0,badgeGap=own?6:0;
            const auto shown=p->fontMetrics().elidedText(name,Qt::ElideRight,qMax(0,w-badgeWidth-badgeGap));
            p->drawText(QRect(x,rect.top()+2,w,17),Qt::AlignVCenter,shown);
            if(own){
                const QRect badge(x+qMin(p->fontMetrics().horizontalAdvance(shown),qMax(0,w-badgeWidth-badgeGap))+badgeGap,rect.top()+3,badgeWidth,15);
                p->setPen(Qt::NoPen);p->setBrush(QColor("#397d70"));p->drawRoundedRect(badge,7,7);
                QFont tag("Segoe UI");tag.setPixelSize(10);tag.setWeight(QFont::DemiBold);p->setFont(tag);p->setPen(QColor("#f4fbf8"));
                p->drawText(badge,Qt::AlignCenter,QStringLiteral("You"));
            }
            small.setWeight(QFont::Normal);small.setPixelSize(11);p->setFont(small);p->setPen(QColor("#36575f"));
            p->drawText(QRect(x,rect.top()+19,w,14),Qt::AlignVCenter,p->fontMetrics().elidedText(id,Qt::ElideMiddle,w));
            if(own){p->setPen(Qt::NoPen);p->setBrush(QColor("#397d70"));p->drawRoundedRect(QRect(rect.left()+1,rect.top()+7,3,22),1,1);}
        }else{
            // The profile and accessible description retain the exact values.
            const bool award=leaderboardAwardColumn(index.column());p->setPen(award?QColor("#36575f"):QColor("#294950"));
            const auto merit=index.data(LeaderboardMeritRole);
            if(index.column()==11&&merit.isValid())
                p->setPen(leaderboardMeritColor(merit.toULongLong(),index.data(LeaderboardMeritAbove40Role).toBool()));
            const QRect textRect=award?summary.adjusted(2,0,-2,0):summary.adjusted(10,0,-14,0);
            const QString text=award?p->fontMetrics().elidedText(index.data().toString(),Qt::ElideRight,textRect.width()):index.data().toString();
            p->drawText(textRect,award?Qt::AlignCenter:Qt::AlignRight|Qt::AlignVCenter,text);
        }
        if(option.rect.height()>summary.height()){
            auto profile=option.rect;profile.setTop(summary.bottom()+1);
            p->fillRect(profile,QColor("#e3eee8"));
            p->setPen(QColor("#c5d8ce"));p->drawLine(profile.bottomLeft(),profile.bottomRight());
        }
        if(option.state&QStyle::State_HasFocus){p->setBrush(Qt::NoBrush);p->setPen(QPen(QColor("#397e79"),1));p->drawRoundedRect(summary.adjusted(2,2,-2,-3),4,4);}
        p->restore();
    }
};
class LeaderboardHeader final:public QHeaderView {
    int focused_{1},hovered_{-1};
public:
    std::function<void(int)> onSort;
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
        if(!r.isValid())return;p->save();p->fillRect(r,col==hovered_&&!leaderboardAwardColumn(col)?QColor("#d6e6df"):QColor("#e2ece6"));
        p->setPen(QColor("#bfd2c8"));p->drawLine(r.bottomLeft(),r.bottomRight());
        QFont font("Segoe UI");font.setPixelSize(11);font.setWeight(QFont::DemiBold);p->setFont(font);p->setPen(QColor("#46666e"));
        if(leaderboardAwardColumn(col)){const auto icon=qvariant_cast<QIcon>(model()->headerData(col,orientation(),Qt::DecorationRole));const int x=r.center().x()-19;icon.paint(p,QRect(x,r.top()+25,24,28));font.setPixelSize(12);font.setWeight(QFont::Bold);p->setFont(font);p->setPen(QColor("#244951"));p->drawText(QRect(x+25,r.top()+27,13,23),Qt::AlignCenter,QString("QGSBR").mid(col-6,1));}
        else{
            const QStringList captions{"Miner","Positions","Reported","Validated","Audits","Last activity"};
            const QStringList groups{"","VALIDATED","","","VALIDATED","BLOCK HEIGHT"};
            const QRect textRect(r.left()+(col?8:16),r.top()+27,r.width()-(col?26:30),23);
            p->setPen(QColor("#244951"));font.setPixelSize(12);p->setFont(font);p->drawText(textRect,col?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignLeft|Qt::AlignVCenter,col==11?QString("Largest gap"):captions[col]);
            font.setPixelSize(11);p->setFont(font);p->setPen(QColor("#46666e"));p->drawText(r.adjusted(12,4,-14,-30),col?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignLeft|Qt::AlignVCenter,col==11?QString("RECORDED"):groups[col]);
            if(sortIndicatorSection()==col){p->setPen(Qt::NoPen);p->setBrush(QColor("#337c73"));const int x=r.right()-8,y=r.top()+39;QPolygon triangle;const int d=sortIndicatorOrder()==Qt::AscendingOrder?-1:1;triangle<<QPoint(x-3,y-2*d)<<QPoint(x+3,y-2*d)<<QPoint(x,y+2*d);p->drawPolygon(triangle);}
        }
        if(hasFocus()&&focused_==col){p->setBrush(Qt::NoBrush);p->setPen(QPen(QColor("#39827b"),2));p->drawRoundedRect(r.adjusted(3,3,-3,-3),5,5);}
        p->restore();
    }
    void paintEvent(QPaintEvent* event)override{
        QHeaderView::paintEvent(event);QPainter p(viewport());QFont f("Segoe UI");f.setPixelSize(11);f.setWeight(QFont::DemiBold);p.setFont(f);p.setPen(QColor("#46666e"));
        for(const auto& group:QList<QPair<QPair<int,int>,QString>>{{{6,10},"ROSETTES"},{{2,3},"TICKETS"}}){const int a=group.first.first,b=group.first.second;const QRect r(sectionViewportPosition(a),4,sectionViewportPosition(b)+sectionSize(b)-sectionViewportPosition(a),20);p.drawText(r,Qt::AlignCenter,group.second);}
    }
};
class LeaderboardTable final:public QTableWidget {
    QString expandedOperator_;
    int expandedRow_{-1};
    QFont identifierFont()const{
        QFont font("Consolas");font.setPixelSize(12);return font;
    }
    QRect identifierRect(const QString& text,int width)const{
        return QFontMetrics(identifierFont()).boundingRect(QRect(0,0,qMax(1,width),0),Qt::TextWrapAnywhere,text);
    }
    int profileHeight(const QStringList& text)const{
        const auto width=viewport()->width()-32;
        return text.size()==11?LeaderboardProfileSummaryHeight+identifierRect(text[9],width).height()
            +identifierRect(text[10],width).height()+8:LeaderboardProfileSummaryHeight;
    }
    void toggleProfile(int row){
        const auto* identity=item(row,0);
        if(!identity)return;
        const auto id=identity->data(Qt::UserRole).toString();
        if(id.isEmpty())return;
        expandedOperator_=expandedOperator_==id?QString{}:id;
        refreshExpandedProfile();
    }
    void layoutColumns(){
        if(columnCount()!=12)return;const int available=viewport()->width(),minimum[]{264,148,110,110,100,146},weights[]{4,2,1,1,1,1};
        constexpr int gapWidth=156;
        const int gap=isColumnHidden(11)?0:gapWidth;const int extra=qMax(0,available-1098-gap);int used=220+gap;auto* header=horizontalHeader();header->setStretchLastSection(false);header->setSectionResizeMode(11,QHeaderView::Fixed);header->resizeSection(11,gapWidth);
        for(int col=0;col<6;++col){header->setSectionResizeMode(col,QHeaderView::Fixed);const int size=minimum[col]+extra*weights[col]/10;header->resizeSection(col,size);used+=size;}
        // Integer remainder belongs to the identity, never a surprise scroll.
        if(available>=1098+gap)header->resizeSection(0,header->sectionSize(0)+available-used);
    }
public:
    explicit LeaderboardTable(QWidget* parent=nullptr):QTableWidget(0,12,parent){setColumnHidden(11,true);setProperty("leaderboardHoverRow",-1);setItemDelegate(new LeaderboardDelegate(this));setShowGrid(false);setMouseTracking(true);setFrameShape(QFrame::NoFrame);setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);setMinimumHeight(100);
        verticalHeader()->setMinimumSectionSize(LeaderboardRowHeight);verticalHeader()->setDefaultSectionSize(LeaderboardRowHeight);
        connect(this,&QTableWidget::cellClicked,this,[this](int row,int){toggleProfile(row);});
    }
    void showLargestGap(bool show){setColumnHidden(11,!show);layoutColumns();updateGeometry();}
    void resetExpandedProfile(){expandedOperator_.clear();refreshExpandedProfile();}
    void refreshExpandedProfile(){
        expandedRow_=-1;
        for(int row=0;row<rowCount();++row){
            const auto* identity=item(row,0);
            const bool expanded=identity&&!expandedOperator_.isEmpty()&&identity->data(Qt::UserRole).toString()==expandedOperator_;
            if(expanded)expandedRow_=row;
            setRowHeight(row,LeaderboardRowHeight+(expanded?profileHeight(identity->data(LeaderboardProfileRole).toStringList()):0));
        }
        updateGeometry();if(parentWidget())parentWidget()->updateGeometry();viewport()->update();
    }
    QSize sizeHint()const override{int height=0;for(int i=0;i<rowCount();++i)if(!isRowHidden(i))height+=rowHeight(i);return {1100,58+qMax(LeaderboardRowHeight,height)+2};}
    QSize minimumSizeHint()const override{return {0,100};}
protected:
    void paintEvent(QPaintEvent* event)override{
        QTableWidget::paintEvent(event);
        if(expandedRow_<0||isRowHidden(expandedRow_))return;
        const auto* identity=item(expandedRow_,0);
        if(!identity)return;
        const auto text=identity->data(LeaderboardProfileRole).toStringList();
        if(text.size()!=11)return;
        const QRect panel(0,rowViewportPosition(expandedRow_)+LeaderboardRowHeight,viewport()->width(),rowHeight(expandedRow_)-LeaderboardRowHeight);
        if(!panel.intersects(viewport()->rect()))return;
        QPainter painter(viewport());
        painter.setClipRect(panel);
        const int left=panel.left()+16, width=(panel.width()-32)/3;
        QFont label("Segoe UI");label.setPixelSize(11);label.setWeight(QFont::DemiBold);
        QFont body("Segoe UI");body.setPixelSize(13);
        for(int column=0;column<3;++column){
            const int x=left+column*width;
            if(column){painter.setPen(QColor("#c5d8ce"));painter.drawLine(x-8,panel.top()+7,x-8,panel.top()+49);}
            painter.setFont(label);painter.setPen(QColor("#36575f"));
            painter.drawText(QRect(x,panel.top()+4,width-14,15),Qt::AlignVCenter,text[column*3]);
            painter.setFont(body);painter.setPen(QColor("#193d38"));
            painter.drawText(QRect(x,panel.top()+19,width-14,17),Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(text[column*3+1],Qt::ElideMiddle,width-14));
            painter.setFont(label);painter.setPen(QColor("#46666e"));
            painter.drawText(QRect(x,panel.top()+35,width-14,14),Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(text[column*3+2],Qt::ElideRight,width-14));
        }
        painter.setPen(QColor("#c5d8ce"));
        painter.drawLine(left,panel.top()+54,panel.right()-16,panel.top()+54);
        painter.setFont(identifierFont());painter.setPen(QColor("#36575f"));
        int top=panel.top()+LeaderboardProfileSummaryHeight;
        for(int line=0;line<2;++line){
            const int height=identifierRect(text[9+line],panel.width()-32).height();
            painter.drawText(QRect(left,top,panel.width()-32,height),Qt::TextWrapAnywhere,text[9+line]);
            top+=height;
        }
    }
    void keyPressEvent(QKeyEvent* event)override{
        const int key=event->key();
        if((key==Qt::Key_Space||key==Qt::Key_Return||key==Qt::Key_Enter)&&currentRow()>=0){
            if(!event->isAutoRepeat())toggleProfile(currentRow());
            event->accept();return;
        }
        QTableWidget::keyPressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event)override{const int row=indexAt(event->position().toPoint()).row();if(property("leaderboardHoverRow").toInt()!=row){setProperty("leaderboardHoverRow",row);viewport()->update();}QTableWidget::mouseMoveEvent(event);}
    bool viewportEvent(QEvent* event)override{if(event->type()==QEvent::Leave){setProperty("leaderboardHoverRow",-1);viewport()->update();}if(event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{layoutColumns();if(expandedRow_>=0)refreshExpandedProfile();});return QTableWidget::viewportEvent(event);}
    void resizeEvent(QResizeEvent* event)override{QTableWidget::resizeEvent(event);layoutColumns();QPainterPath p;const auto b=QRectF(rect());p.moveTo(b.topLeft());p.lineTo(b.topRight());p.lineTo(b.right(),b.bottom()-12);p.quadTo(b.bottomRight(),QPointF(b.right()-12,b.bottom()));p.lineTo(b.left()+12,b.bottom());p.quadTo(b.bottomLeft(),QPointF(b.left(),b.bottom()-12));p.closeSubpath();setMask(QRegion(p.toFillPolygon().toPolygon()));}
};
class LeaderboardStack final:public QStackedWidget {
public:
    QSize sizeHint()const override{return currentWidget()?currentWidget()->sizeHint():QSize(1100,160);}
    QSize minimumSizeHint()const override{return {0,100};}
};
}
