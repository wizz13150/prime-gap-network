#pragma once
// The pieces of the block explorer (Alex, 23 Dec 2026): a table whose links open with one click or Enter, the tiles that
// open the parts of a block, the scale that places a Gold between its difficulty and the world record, and the shares.
#include "ui/gap_rosette.h"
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
    // The cell of this row and column, made on first use, with its text.
    QTableWidgetItem* cell(int row,int column,const QString& text,bool right=false){
        auto* it=item(row,column);if(!it){it=new QTableWidgetItem;setItem(row,column,it);}
        if(it->text()!=text)it->setText(text);if(right)it->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);return it;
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
        auto* it=itemAt(viewport()->mapFrom(this,event->pos()));if(!it||it->text().isEmpty())return;
        QMenu menu(this);const auto* chosen=menu.addAction("Copy");if(menu.exec(event->globalPos())==chosen)copy(it);
    }
    void paintEvent(QPaintEvent* event)override{
        QTableWidget::paintEvent(event);if(rowCount()||empty_.isEmpty())return;
        QPainter p(viewport());QFont f(font());f.setPixelSize(14);p.setFont(f);p.setPen(QColor("#9fc4c4"));p.drawText(viewport()->rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);
    }
private:
    bool follow(const QTableWidgetItem* it){const auto link=it?it->data(ExplorerLinkRole).toString():QString{};if(link.isEmpty()||!onLink)return false;
        // After this event: the link may fill this very table again.
        QMetaObject::invokeMethod(this,[this,link]{if(onLink)onLink(link);},Qt::QueuedConnection);return true;}
    // The whole address of a miner, even when the cell shows its name or cuts it.
    static void copy(const QTableWidgetItem* it){const auto whole=it->data(ExplorerMinerRole).isValid()?it->toolTip().section('\n',0,0):it->text();QApplication::clipboard()->setText(whole);}
    QString empty_;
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
        const int room=contentsRect().width();if(textFormat()==Qt::RichText||fontMetrics().horizontalAdvance(text())<=room){QLabel::paintEvent(event);return;}
        QPainter p(this);QFont f(font());if(figure_)while(f.pixelSize()>12&&QFontMetrics(f).horizontalAdvance(text())>room)f.setPixelSize(f.pixelSize()-1);
        p.setFont(f);p.setPen(palette().color(foregroundRole()));p.drawText(contentsRect(),int(alignment())|Qt::TextSingleLine,QFontMetrics(f).elidedText(text(),Qt::ElideRight,room));
    }
private:
    bool figure_;
};

// A part of a block: what it holds in one figure; a click opens it below. Without a page it only tells its figure.
class ExplorerTile final:public QPushButton {
public:
    explicit ExplorerTile(QWidget* parent=nullptr):QPushButton(parent){
        setObjectName("pgn-explorer-tile");setCheckable(true);setFocusPolicy(Qt::TabFocus);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        setStyleSheet("QPushButton#pgn-explorer-tile{text-align:left;background:#061b22;border:1px solid #17434d;border-radius:8px;padding:0;min-height:66px;max-height:66px;}"
            "QPushButton#pgn-explorer-tile:hover:enabled{border-color:#256573;background:#0a2830;}QPushButton#pgn-explorer-tile:checked{border-color:#69efc5;background:#0a2830;}"
            "QPushButton#pgn-explorer-tile:focus{border-color:#69efc5;}QPushButton#pgn-explorer-tile:disabled{border-color:#17434d;}");
        auto* box=new QVBoxLayout(this);box->setContentsMargins(11,7,8,7);box->setSpacing(0);caption_=new ExplorerLine;value_=new ExplorerLine({},true);sub_=new ExplorerLine;
        caption_->setStyleSheet(WalletCaptionStyle());value_->setStyleSheet("font:600 14px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;");sub_->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");
        for(auto* line:{caption_,value_,sub_}){line->setAttribute(Qt::WA_TransparentForMouseEvents);box->addWidget(line);}
    }
    void present(int page,const QString& caption,const QString& value,const QString& sub,const QString& tip={},const QVariantList& counts={}){
        page_=page;caption_->setText(caption);value_->setText(value);sub_->setText(sub);counts_=counts;setToolTip(tip);value_->setToolTip(tip);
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
    explicit MeritScale(QWidget* parent=nullptr):QWidget(parent){setObjectName("pgn-explorer-merit-scale");setMinimumWidth(200);setFixedHeight(74);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);}
    void present(double target,double merit,double record){
        target_=target;merit_=merit;record_=record;QString text=QString("Difficulty %1, this Gold %2").arg(target,0,'f',2).arg(merit,0,'f',3);
        if(std::isfinite(record))text+=QString(", world record for this gap %1").arg(record,0,'f',2);setAccessibleName(text);
        setToolTip(std::isfinite(record)?"From the merit this block asked to the best merit known in the world for a gap of the same length":"The world record of this gap length appears once the public list has been read");update();
    }
protected:
    void paintEvent(QPaintEvent*)override{
        if(!std::isfinite(merit_)||!std::isfinite(target_))return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QFont f(font());f.setPixelSize(12);p.setFont(f);const QFontMetrics m(f);
        const bool known=std::isfinite(record_);const double low=std::min(target_,merit_)-.8,high=std::max(known?record_:merit_+1.5,merit_)+.8;const double left=8,right=width()-8,y=height()/2.;
        const auto at=[&](double v){return left+(v-low)/(high-low)*(right-left);};
        const auto label=[&](double x,double top,const QString& text,const QColor& ink,double from){const double w=m.horizontalAdvance(text);const double lx=std::clamp(x-w/2,from,std::max(from,right-w));p.setPen(ink);p.drawText(QRectF(lx,top,w+2,16),Qt::AlignLeft|Qt::AlignVCenter,text);return lx+w;};
        p.setPen(QPen(QColor("#256573"),4,Qt::SolidLine,Qt::RoundCap));p.drawLine(QPointF(left,y),QPointF(right,y));
        p.setPen(QPen(QColor("#ffd700"),4,Qt::SolidLine,Qt::FlatCap));p.drawLine(QPointF(at(target_),y),QPointF(at(merit_),y));
        const auto mark=[&](double v,const QColor& ink){p.setPen(QPen(ink,2));p.drawLine(QPointF(at(v),y-9),QPointF(at(v),y+9));};
        mark(target_,QColor("#e8fffb"));const double end=label(at(target_),y+15,QString("Difficulty %1").arg(target_,0,'f',1),QColor("#9fc4c4"),left);
        if(known){mark(record_,QColor("#69efc5"));label(at(record_),y+15,QString("World record %1").arg(record_,0,'f',2),QColor("#69efc5"),end+14);}
        p.setPen(QPen(QColor("#061b22"),2));p.setBrush(QColor("#ffd700"));p.drawEllipse(QPointF(at(merit_),y),7,7);
        label(at(merit_),y-31,QString("This Gold %1").arg(merit_,0,'f',2),QColor("#ffd700"),left);
    }
private:
    double target_{std::nan("")},merit_{std::nan("")},record_{std::nan("")};
};
} // namespace pgn::ui
