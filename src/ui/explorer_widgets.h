#pragma once
// The pieces of the block explorer (Alex, 23 Dec 2026): a table whose links open with one click or Enter, the tiles that
// open the parts of a block, the scale that places a Gold between its difficulty and the best merit known for its length, and the shares.
#include "ui/calm_motion.h"
#include "ui/gap_rosette.h"
#include "ui/horizon_tray.h"
#include "ui/wallet_style.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QStyle>
#include <cmath>
#include <functional>

namespace pgn::ui {
// What a cell opens: "b" block hash, "h" height, "m" miner script, "t" ticket number, "x" transaction, "a" address.
inline constexpr int ExplorerLinkRole=Qt::UserRole+40;
inline constexpr int ExplorerMinerRole=Qt::UserRole+41;   // the script whose name or address the cell shows
inline constexpr int ExplorerShareRole=Qt::UserRole+42;   // 0 to 1, drawn as a bar after its text

inline void explorerLink(QTableWidgetItem* item,const QString& link){
    item->setData(ExplorerLinkRole,link.isEmpty()?QVariant{}:QVariant(link));
    if(link.isEmpty())item->setData(Qt::ForegroundRole,QVariant{});else item->setForeground(QColor("#69efc5"));
}

class ExplorerTable final:public QTableWidget {
public:
    std::function<void(QString)> onLink;
    ExplorerTable(const char* name,const QStringList& columns,int rowHeight=32,QWidget* parent=nullptr):QTableWidget(0,int(columns.size()),parent){
        setObjectName(name);setHorizontalHeaderLabels(columns);horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);horizontalHeader()->setHighlightSections(false);
        verticalHeader()->hide();verticalHeader()->setDefaultSectionSize(rowHeight);setEditTriggers(QAbstractItemView::NoEditTriggers);setSelectionBehavior(QAbstractItemView::SelectRows);setSelectionMode(QAbstractItemView::SingleSelection);
        setAlternatingRowColors(true);setShowGrid(false);setIconSize(QSize(16,19));setWordWrap(false);setTextElideMode(Qt::ElideMiddle);setMouseTracking(true);
        connect(this,&QTableWidget::cellClicked,this,[this](int row,int column){follow(item(row,column));});
    }
    // Shown in the middle while there is no row: what is being read, or why there is nothing.
    void setEmptyText(const QString& text){if(text==empty_)return;empty_=text;viewport()->update();}
    QString emptyText()const{return empty_;}
    std::function<void(QMenu&,QTableWidgetItem*)> onMenu;   // what else this cell can do
    // These rows just arrived at the top: a gold light crosses them once and fades. Nothing moves under the pointer.
    void arrive(int rows){
        if(calmMotion()||rows<=0)return;
        if(!light_){light_=new QVariantAnimation(this);light_->setStartValue(0.);light_->setEndValue(1.);light_->setDuration(1800);connect(light_,&QVariantAnimation::valueChanged,this,[this]{viewport()->update();});}
        lit_=rows;light_->stop();light_->start();
    }
    bool arriving()const{return light_&&light_->state()==QAbstractAnimation::Running;}
    // The cell of this row and column, made on first use, with its text.
    QTableWidgetItem* cell(int row,int column,const QString& text,bool right=false){
        auto* it=item(row,column);if(!it){it=new QTableWidgetItem;setItem(row,column,it);}
        if(it->text()!=text)it->setText(text);if(right)it->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);return it;
    }
    // A date or an hour is never cut: the column grows to its longest value. It never shrinks, so nothing moves twice.
    void fitValues(int column){
        if(isColumnHidden(column))return;int need=horizontalHeader()->sectionSizeHint(column);
        for(int row=0;row<rowCount();++row)need=std::max(need,sizeHintForIndex(model()->index(row,column)).width()+2);
        if(need>columnWidth(column))setColumnWidth(column,need);
    }
    void alignRight(std::initializer_list<int> columns){for(const int c:columns)horizontalHeaderItem(c)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);}
protected:
    void mouseMoveEvent(QMouseEvent* event)override{
        QTableWidget::mouseMoveEvent(event);const auto* it=itemAt(event->position().toPoint());
        viewport()->setCursor(it&&!it->data(ExplorerLinkRole).toString().isEmpty()?Qt::PointingHandCursor:Qt::ArrowCursor);
    }
    void keyPressEvent(QKeyEvent* event)override{
        if((event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter)&&currentRow()>=0){
            if(follow(currentItem()))return;for(int c=0;c<columnCount();++c)if(follow(item(currentRow(),c)))return;}
        if(event->matches(QKeySequence::Copy)&&currentItem()){copy(currentItem());return;}
        QTableWidget::keyPressEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent* event)override{
        // The menu key opens the menu of the cell chosen, as the right button does under the pointer.
        const bool key=event->reason()==QContextMenuEvent::Keyboard;auto* it=key?currentItem():itemAt(viewport()->mapFromGlobal(event->globalPos()));if(!it||it->text().isEmpty())return;
        auto* menu=new QMenu(this);menu->setAttribute(Qt::WA_DeleteOnClose);menu->setObjectName("pgn-explorer-menu");menu->setStyleSheet(HorizonTrayMenuStyle());
        connect(menu->addAction("Copy"),&QAction::triggered,this,[whole=copied(it)]{QApplication::clipboard()->setText(whole);});if(onMenu)onMenu(*menu,it);menu->popup(key?viewport()->mapToGlobal(visualItemRect(it).bottomLeft()):event->globalPos());
    }
    void paintEvent(QPaintEvent* event)override{
        QTableWidget::paintEvent(event);
        if(arriving()&&rowCount()){const double u=light_->currentValue().toDouble();const int last=std::min(lit_,rowCount())-1;const QRect band(0,rowViewportPosition(0),viewport()->width(),rowViewportPosition(last)+rowHeight(last)-rowViewportPosition(0));
            QPainter p(viewport());const double front=band.width()*std::min(1.,u/.35);QColor gold(255,215,0,int(70*(1-std::max(0.,(u-.35)/.65))));p.fillRect(QRectF(band.left(),band.top(),front,band.height()),gold);gold.setAlpha(std::min(255,gold.alpha()*3));p.fillRect(QRectF(0,band.top(),3,band.height()),gold);}
        if(rowCount()||empty_.isEmpty())return;QPainter p(viewport());QFont f(font());f.setPixelSize(14);p.setFont(f);p.setPen(QColor("#9fc4c4"));p.drawText(viewport()->rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);
    }
private:
    bool follow(const QTableWidgetItem* it){const auto link=it?it->data(ExplorerLinkRole).toString():QString{};if(link.isEmpty()||!onLink)return false;
        // After this event: the link may fill this very table again.
        QMetaObject::invokeMethod(this,[this,link]{if(onLink)onLink(link);},Qt::QueuedConnection);return true;}
    // The whole address of a miner, even when the cell shows its name or cuts it.
    static QString copied(const QTableWidgetItem* it){return it->data(ExplorerMinerRole).isValid()?it->toolTip().section('\n',0,0):it->text();}
    static void copy(const QTableWidgetItem* it){QApplication::clipboard()->setText(copied(it));}
    QString empty_;QVariantAnimation* light_{};int lit_{};
};

// Silver, Bronze and Rust: one small coloured rosette and a count each. Returns where the drawing ends.
inline int paintRosetteCounts(QPainter* p,const QRect& rect,const QVariantList& counts){
    const MeritTier tiers[]{MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};int x=rect.left();const int y=rect.center().y();
    for(int i=0;i<3&&i<counts.size();++i){const int n=counts[i].toInt();if(n<=0)continue;
        gapRosetteIcon(tiers[i],false).paint(p,QRect(x,y-9,15,18));x+=17;const auto text=QString::number(n);
        p->setPen(QColor("#e8fffb"));p->drawText(QRect(x,rect.top(),40,rect.height()),Qt::AlignVCenter|Qt::AlignLeft,text);
        x+=QFontMetrics(p->font()).horizontalAdvance(text)+10;}
    return x;
}
class RosetteCountDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        QStyleOptionViewItem plain(option);initStyleOption(&plain,index);plain.text.clear();plain.icon={};
        // The table's own style, so its cell rules (column separator, chosen row) also hold in this column.
        (option.widget?option.widget->style():QApplication::style())->drawControl(QStyle::CE_ItemViewItem,&plain,p,option.widget);
        const auto counts=index.data(Qt::UserRole+1).toList();
        if(counts.size()<3){QStyledItemDelegate::paint(p,option,index);return;}
        p->save();p->setRenderHint(QPainter::Antialiasing);p->setFont(option.font);p->setClipRect(option.rect);const auto area=option.rect.adjusted(8,0,-6,0);
        const int end=paintRosetteCounts(p,area,counts);
        if(end==area.left()){p->setPen(QColor("#6f9296"));p->drawText(area,Qt::AlignVCenter|Qt::AlignLeft,QStringLiteral("—"));}
        // Robert 20 Dec 2026: the coins the rosettes received, after their counts. Whole or not at all: a cut sum is a wrong sum.
        else if(counts.size()>3){const auto coins=counts[3].toString();if(!coins.isEmpty()&&end+QFontMetrics(p->font()).horizontalAdvance(coins)<=area.right()){p->setPen(QColor("#9fc5c8"));p->drawText(area,Qt::AlignVCenter|Qt::AlignRight,coins);}}
        p->restore();
    }
};

// A share of the Golds: its figure, then a bar.
class ExplorerShareDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        QStyledItemDelegate::paint(p,option,index);const auto share=index.data(ExplorerShareRole);if(!share.isValid())return;
        const int left=option.rect.left()+76,width=std::min(220,option.rect.right()-14-left);if(width<30)return;
        p->save();p->setRenderHint(QPainter::Antialiasing);p->setPen(Qt::NoPen);const QRectF bar(left,option.rect.center().y()-2.5,width,6);
        p->setBrush(QColor("#0d323a"));p->drawRoundedRect(bar,3,3);const double part=std::clamp(share.toDouble(),0.,1.);
        if(part>0){p->setBrush(QColor("#69efc5"));p->drawRoundedRect(QRectF(bar.left(),bar.top(),std::max(3.,bar.width()*part),bar.height()),3,3);}p->restore();
    }
};

// One line that never shows a cut word or a cut number: a figure gets smaller, a text gets an ellipsis.
class ExplorerLine final:public QLabel {
public:
    explicit ExplorerLine(const QString& text={},bool figure=false,QWidget* parent=nullptr):QLabel(text,parent),figure_(figure){setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);}
protected:
    void paintEvent(QPaintEvent* event)override{
        const int room=contentsRect().width();if(const auto brief=property("pgn_short").toString();!brief.isEmpty()&&fontMetrics().horizontalAdvance(text())>room){QPainter p(this);p.setFont(font());p.setPen(palette().color(foregroundRole()));p.drawText(contentsRect(),int(alignment())|Qt::TextSingleLine,fontMetrics().elidedText(brief,Qt::ElideRight,room));return;}
        if(textFormat()==Qt::RichText||fontMetrics().horizontalAdvance(text())<=room){QLabel::paintEvent(event);return;}
        QPainter p(this);QFont f(font());if(figure_)while(f.pixelSize()>12&&QFontMetrics(f).horizontalAdvance(text())>room)f.setPixelSize(f.pixelSize()-1);
        p.setFont(f);p.setPen(palette().color(foregroundRole()));p.drawText(contentsRect(),int(alignment())|Qt::TextSingleLine,QFontMetrics(f).elidedText(text(),Qt::ElideRight,room));
    }
private:
    bool figure_;
};

// What a line says, and what it says when the window is small: a shorter sentence, never a cut one.
inline void explorerLine(QLabel* line,const QString& text,const QString& brief){line->setProperty("pgn_short",brief);line->setText(text);line->update();}

// A link in a sentence of the Explorer. Its text is shown as typed, whatever a name holds.
inline QString explorerLink(const QString& to,const QString& text){return QString("<a href='%1' style='color:#69efc5;text-decoration:none'>%2</a>").arg(to,text.toHtmlEscaped());}

// A fact of the chain on a card of the wallet. A card that leads somewhere opens it with one click or Enter.
class ExplorerFact final:public QFrame {
public:
    std::function<void()> onOpen;
    explicit ExplorerFact(QWidget* parent=nullptr):QFrame(parent){setObjectName("pgn-explorer-fact");}
    void lead(std::function<void()> open){onOpen=std::move(open);setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::TabFocus);setProperty("pgn_leads",true);}
    // A new Gold: the border turns gold, then fades back.
    void glow(){if(calmMotion())return;if(!light_){light_=new QVariantAnimation(this);light_->setStartValue(1.);light_->setEndValue(0.);light_->setDuration(2400);connect(light_,&QVariantAnimation::valueChanged,this,[this]{update();});}light_->stop();light_->start();}
protected:
    void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton&&rect().contains(e->position().toPoint())&&onOpen)onOpen();}
    void keyPressEvent(QKeyEvent* e)override{if(onOpen&&(e->key()==Qt::Key_Return||e->key()==Qt::Key_Enter||e->key()==Qt::Key_Space))onOpen();else QFrame::keyPressEvent(e);}
    void paintEvent(QPaintEvent* e)override{QFrame::paintEvent(e);if(!light_||light_->state()!=QAbstractAnimation::Running)return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QColor gold("#ffd700");gold.setAlpha(int(255*light_->currentValue().toDouble()));p.setPen(QPen(gold,2));gold.setAlpha(gold.alpha()/8);p.setBrush(gold);p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),8,8);}
private:
    QVariantAnimation* light_{};
};

// The block being built, above the blocks already found: what the network is doing now, in one line.
class ExplorerNextBlock final:public QPushButton {
public:
    explicit ExplorerNextBlock(QWidget* parent=nullptr):QPushButton(parent){
        setObjectName("pgn-explorer-next");setCheckable(true);setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::TabFocus);setToolTip("The block the network is working on now: tickets, audits and rosettes, live from your node");
        setStyleSheet("QPushButton#pgn-explorer-next{text-align:left;background:#061b22;border:1px dashed #2a737e;border-radius:8px;padding:0;min-height:42px;max-height:42px;}QPushButton#pgn-explorer-next:hover,QPushButton#pgn-explorer-next:focus{border-color:#69efc5;}QPushButton#pgn-explorer-next:checked{border:1px solid #69efc5;background:#0d4948;}");
    }
    void present(const QString& title,const QString& text){if(title==title_&&text==text_)return;title_=title;text_=text;setAccessibleName(title+", being built. "+text);update();}
    QString text()const{return title_+" · "+text_;}
protected:
    void paintEvent(QPaintEvent* e)override{
        QPushButton::paintEvent(e);QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const auto in=rect().adjusted(12,0,-12,0);p.setPen(QPen(QColor("#69efc5"),1.4,Qt::DashLine));p.setBrush(Qt::NoBrush);p.drawRoundedRect(QRectF(in.left(),in.center().y()-7,15,15),4,4);
        QFont f("Segoe UI");f.setPixelSize(13);f.setWeight(QFont::DemiBold);p.setFont(f);p.setPen(QColor("#e8fffb"));const int x=in.left()+25;p.drawText(QRect(x,in.top(),in.width(),in.height()),Qt::AlignLeft|Qt::AlignVCenter,title_);const int used=25+p.fontMetrics().horizontalAdvance(title_)+14;
        f.setWeight(QFont::Normal);f.setPixelSize(12);p.setFont(f);p.setPen(QColor(isChecked()?"#d9f3f4":"#9fc4c4"));const QRect rest(in.left()+used,in.top(),in.width()-used,in.height());p.drawText(rest,Qt::AlignRight|Qt::AlignVCenter,p.fontMetrics().elidedText(text_,Qt::ElideRight,rest.width()));
    }
private:
    QString title_,text_;
};

// A part of a block: what it holds in one figure; a click opens it below. Without a page it only tells its figure.
class ExplorerTile final:public QPushButton {
public:
    explicit ExplorerTile(QWidget* parent=nullptr):QPushButton(parent){
        setObjectName("pgn-explorer-tile");setCheckable(true);setFocusPolicy(Qt::TabFocus);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        setStyleSheet("QPushButton#pgn-explorer-tile{text-align:left;background:#061b22;border:1px solid #17434d;border-radius:8px;padding:0;min-height:66px;max-height:66px;}"
            "QPushButton#pgn-explorer-tile:hover:enabled{border-color:#256573;background:#0a2830;}QPushButton#pgn-explorer-tile:checked{border-color:#69efc5;background:#0a2830;}"
            "QPushButton#pgn-explorer-tile:focus{border-color:#69efc5;}QPushButton#pgn-explorer-tile:disabled{border-color:#17434d;}");
        auto* box=new QVBoxLayout(this);box->setContentsMargins(10,7,5,7);box->setSpacing(0);caption_=new ExplorerLine;value_=new ExplorerLine({},true);sub_=new ExplorerLine;
        caption_->setStyleSheet(WalletCaptionStyle());value_->setStyleSheet("font:600 14px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;");sub_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");
        for(auto* line:{caption_,value_,sub_}){line->setAttribute(Qt::WA_TransparentForMouseEvents);box->addWidget(line);}
    }
    void present(int page,const QString& caption,const QString& value,const QString& sub,const QString& tip={},const QVariantList& counts={},const QString& brief={}){
        page_=page;caption_->setText(caption);value_->setText(value);explorerLine(sub_,sub,brief);counts_=counts;setToolTip(tip);value_->setToolTip(tip);
        setEnabled(page>=0);setCursor(page>=0?Qt::PointingHandCursor:Qt::ArrowCursor);setAccessibleName(caption+": "+value+", "+sub);show();update();
    }
    int page()const{return page_;}
protected:
    void paintEvent(QPaintEvent* event)override{
        QPushButton::paintEvent(event);if(counts_.isEmpty())return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QFont f(font());f.setPixelSize(13);f.setBold(false);p.setFont(f);paintRosetteCounts(&p,value_->geometry(),counts_);
    }
private:
    ExplorerLine *caption_,*value_,*sub_;QVariantList counts_;int page_{-1};
};

// Where the merit of a Gold stands between what its block asked and the best merit known in the world for the same gap.
class MeritScale final:public QWidget {
public:
    explicit MeritScale(QWidget* parent=nullptr):QWidget(parent){setObjectName("pgn-explorer-merit-scale");setStyleSheet("QWidget#pgn-explorer-merit-scale{background:transparent;}");setMinimumWidth(200);setFixedHeight(74);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);}
    void present(double target,double merit,double record){
        target_=target;merit_=merit;record_=record;QString text=QString("Difficulty %1, this Gold %2").arg(target,0,'f',2).arg(merit,0,'f',3);
        if(std::isfinite(record))text+=(merit>record?QString(", above the best merit known for a gap of the same length, %1"):QString(", best merit known for a gap of the same length %1")).arg(record,0,'f',2);setAccessibleName(text);
        setToolTip(std::isfinite(record)&&merit>record?"This Gold has a higher merit than every gap of the same length in the Prime Gap List":std::isfinite(record)?"Best for this gap length: the highest merit anyone has found for a gap of exactly the same length, from the public Prime Gap List. It is not the world record of all gaps.":"The best merit known for this gap length appears once the public Prime Gap List has been read");update();
    }
    double target()const{return target_;}double merit()const{return merit_;}double record()const{return record_;}
protected:
    void paintEvent(QPaintEvent*)override{
        if(!std::isfinite(merit_)||!std::isfinite(target_))return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QFont f(font());f.setPixelSize(12);p.setFont(f);const QFontMetrics m(f);
        const bool known=std::isfinite(record_);const double low=std::min(target_,merit_)-.8,high=std::max(known?record_:merit_+1.5,merit_)+.8;const double left=8,right=width()-8,y=height()/2.;
        const auto at=[&](double v){return left+(v-low)/(high-low)*(right-left);};
        const auto label=[&](double x,double top,const QString& text,const QColor& ink,double from){const double w=m.horizontalAdvance(text);const double lx=std::clamp(x-w/2,from,std::max(from,right-w));p.setPen(ink);p.drawText(QRectF(lx,top,w+2,16),Qt::AlignLeft|Qt::AlignVCenter,text);return lx+w;};
        p.setPen(QPen(QColor("#256573"),4,Qt::SolidLine,Qt::RoundCap));p.drawLine(QPointF(left,y),QPointF(right,y));
        p.setPen(QPen(QColor("#ffd700"),4,Qt::SolidLine,Qt::FlatCap));p.drawLine(QPointF(at(target_),y),QPointF(at(merit_),y));
        const auto mark=[&](double v,const QColor& ink){p.setPen(QPen(ink,2));p.drawLine(QPointF(at(v),y-9),QPointF(at(v),y+9));};
        mark(target_,QColor("#e8fffb"));const double end=label(at(target_),y+15,QString("Difficulty %1").arg(target_,0,'f',2),QColor("#9fc4c4"),left);
        if(known){mark(record_,QColor("#69efc5"));label(at(record_),y+15,QString("Best for this gap length %1").arg(record_,0,'f',2),QColor("#69efc5"),end+14);}
        p.setPen(QPen(QColor("#061b22"),2));p.setBrush(QColor("#ffd700"));p.drawEllipse(QPointF(at(merit_),y),7,7);
        label(at(merit_),y-31,QString("This Gold %1").arg(merit_,0,'f',2),QColor("#ffd700"),left);
    }
private:
    double target_{std::nan("")},merit_{std::nan("")},record_{std::nan("")};
};
} // namespace pgn::ui
