#pragma once
// The pieces of the block explorer (Alex, 23 Dec 2026): a table whose links open with one click or Enter, the tiles that
// open the parts of a block, the scale that places a Gold between its difficulty and the best merit known for its length, and the shares.
#include "ui/calm_motion.h"
#include "ui/gap_rosette.h"
#include "ui/horizon_tray.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/wallet_style.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QStyle>
#include <cmath>
#include <algorithm>
#include <functional>

namespace pgn::ui {
// What a cell opens: "b" block hash, "h" height, "m" miner script, "t" ticket number, "x" transaction, "a" address.
inline constexpr int ExplorerLinkRole=Qt::UserRole+40;
inline constexpr int ExplorerRosettesRole=Qt::UserRole+1; // the counts of the three rosettes, then the coins they received
inline constexpr int ExplorerMinerRole=Qt::UserRole+41;   // the script whose name or address the cell shows
inline constexpr int ExplorerShareRole=Qt::UserRole+42;   // 0 to 1, drawn as a bar after its text

inline void explorerLink(QTableWidgetItem* item,const QString& link){
    item->setData(ExplorerLinkRole,link.isEmpty()?QVariant{}:QVariant(link));
    if(link.isEmpty())item->setData(Qt::ForegroundRole,QVariant{});else item->setForeground(QColor("#69efc5"));
}

// Beside the address, the piece of key that a shared name carries says nothing more: "Rob 10df31f4…c46dbf" is "Rob" there.
// That piece starts with eight characters: "Le cafe..." is a name, whole.
inline QString explorerOwnName(const QString& name){
    const auto space=name.lastIndexOf(QLatin1Char(' '));const auto key=name.mid(space+1);const auto dots=std::max(key.indexOf(QStringLiteral("…")),key.indexOf(QStringLiteral("...")));
    const auto hex=[](QStringView part){return std::all_of(part.begin(),part.end(),[](QChar c){return QStringLiteral("0123456789abcdef").contains(c);});};
    if(space<=0||dots<8||!hex(QStringView(key).left(dots))||!hex(QStringView(key).mid(dots+(key.at(dots)==QLatin1Char('.')?3:1))))return name;auto own=name.left(space);while(own.endsWith(QLatin1Char(' '))||own.endsWith(QStringLiteral("·")))own.chop(1);return own.isEmpty()?name:own;
}
inline constexpr int ExplorerNameRole=Qt::UserRole+46;    // the name in that text, when the address follows it
// A miner in a column too narrow: the name whole, then the address cut once in its middle; without room for a piece of it that
// is worth reading, the name alone. Never two cuts side by side.
inline QString explorerMinerLine(const QFontMetrics& font,const QString& text,const QString& name,int room){
    if(font.horizontalAdvance(text)<=room)return text;const auto at=name.isEmpty()?-1:text.indexOf(name);if(at<0)return font.elidedText(text,Qt::ElideMiddle,room);
    const auto end=at+name.size(),you=text.indexOf(QStringLiteral("  · "),end);const auto head=text.left(end),tail=you<0?QString():text.mid(you),dot=QStringLiteral(" · ");
    auto address=text.mid(end,you<0?-1:you-end);if(address.startsWith(dot))address.remove(0,dot.size());
    const int left=room-font.horizontalAdvance(head+dot+tail);const bool cut=name.contains(QStringLiteral("…"))||name.contains(QStringLiteral("..."));
    if(!cut&&!address.isEmpty()&&!address.contains(QStringLiteral("…"))&&left>=font.horizontalAdvance(QStringLiteral("0000…0000")))return head+dot+font.elidedText(address,Qt::ElideMiddle,left)+tail;
    if(font.horizontalAdvance(head+tail)<=room)return head+tail;
    // Two miners with one name carry a piece of their address in it: the name stays whole, that piece keeps its end, or goes.
    const auto dots=std::max(name.lastIndexOf(QStringLiteral("…")),name.lastIndexOf(QStringLiteral("...")));const auto space=dots<0?-1:name.lastIndexOf(QLatin1Char(' '),dots);
    if(space>0){const auto own=text.left(at+space);const auto last=own+QStringLiteral(" …")+name.right(4);
        for(const auto& line:{last+tail,last,own+tail,own})if(font.horizontalAdvance(line)<=room)return line;return font.elidedText(own,Qt::ElideRight,room);}
    return font.elidedText(head,cut?Qt::ElideNone:Qt::ElideRight,room);
}
class ExplorerMinerDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
protected:
    void initStyleOption(QStyleOptionViewItem* o,const QModelIndex& index)const override{QStyledItemDelegate::initStyleOption(o,index);
        if(o->rect.width()<=0||!index.data(ExplorerMinerRole).isValid())return;const auto* style=o->widget?o->widget->style():QApplication::style();const int margin=2*(style->pixelMetric(QStyle::PM_FocusFrameHMargin,nullptr,o->widget)+1);
        o->text=explorerMinerLine(o->fontMetrics,o->text,index.data(ExplorerNameRole).toString(),std::min(o->rect.width(),style->subElementRect(QStyle::SE_ItemViewItemText,o,o->widget).width())-margin);}
};
class ExplorerTable final:public QTableWidget {
public:
    std::function<void(QString)> onLink;
    ExplorerTable(const char* name,const QStringList& columns,int rowHeight=32,QWidget* parent=nullptr):QTableWidget(0,int(columns.size()),parent){
        light_.onStep=[this]{step();};light_.onDone=[this]{endSlide();};
        setObjectName(name);setHorizontalHeaderLabels(columns);horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);horizontalHeader()->setHighlightSections(false);
        verticalHeader()->hide();verticalHeader()->setDefaultSectionSize(rowHeight);setEditTriggers(QAbstractItemView::NoEditTriggers);setSelectionBehavior(QAbstractItemView::SelectRows);setSelectionMode(QAbstractItemView::SingleSelection);
        setAlternatingRowColors(true);setShowGrid(false);setIconSize(QSize(16,19));setWordWrap(false);setTextElideMode(Qt::ElideMiddle);setMouseTracking(true);
        connect(this,&QTableWidget::cellClicked,this,[this](int row,int column){follow(item(row,column));});
        connect(horizontalHeader(),&QHeaderView::sectionResized,this,[this](int column){if(!placing_&&!stretches(column)&&QGuiApplication::mouseButtons().testFlag(Qt::LeftButton))drawn_.insert(column);});
    }
    // Shown in the middle while there is no row: what is being read, or why there is nothing.
    void setEmptyText(const QString& text){if(text==empty_)return;empty_=text;viewport()->update();}
    QString emptyText()const{return empty_;}
    std::function<void(QMenu&,QTableWidgetItem*)> onMenu;   // what else this cell can do
    // Rows are about to be put at the top: the picture of the list as it is, to let it go down. Not under the pointer, nor
    // for a reader further down: then only the light says it.
    void beforeArrival(){endSlide();if(motion::Motion::possible(viewport())&&rowCount()&&!verticalScrollBar()->value()&&!viewport()->rect().contains(viewport()->mapFromGlobal(QCursor::pos())))before_=viewport()->grab();}
    // These rows just arrived at the top: the others make room for them, a gold light crosses them once and fades.
    void arrive(int rows,bool gold=true){
        lit_=std::min(rows,rowCount());gold_=gold;if(lit_<=0||!motion::Motion::possible(viewport())){light_.finish();endSlide();return;}
        if(!before_.isNull()&&before_.size()==viewport()->size()*before_.devicePixelRatio()){after_=viewport()->grab();slide_=std::min(viewport()->height(),band().bottom()+1);}else endSlide();
        light_.play(gold_?LightMs:SlideMs,QEasingCurve::Linear);
    }
    bool arriving()const{return light_.moving();}
    bool sliding()const{return light_.moving()&&slide_>0&&at()<SlideMs;}
    void hold(int ms){light_.hold(ms);}
    static constexpr int SlideMs=620,LightMs=1800;
    // The cell of this row and column, made on first use, with its text.
    QTableWidgetItem* cell(int row,int column,const QString& text,bool right=false){
        auto* it=item(row,column);if(!it){it=new QTableWidgetItem;setItem(row,column,it);}
        if(it->text()!=text)it->setText(text);if(right)it->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);return it;
    }
    // Neither a title nor a value is cut: each column is as wide as the longest of them, and the column that takes the room
    // left (the miner) gives way. On a narrow window the air beside the short values goes first. What a column needed once
    // it keeps, so nothing moves twice; a column that draws more than words keeps its own width; a column the user drew keeps the width they gave it.
    void fitValues(int names=-1){
        for(int c=0;c<columnCount();++c){int& need=needs_[c];need=std::max(need,horizontalHeader()->sectionSizeHint(c));if(c==names||stretches(c))continue;
            for(int row=0;row<rowCount();++row){
                const auto* it=item(row,c);if(!it)continue;auto& known=measured_[c];const auto key=it->text()+QLatin1Char(it->icon().isNull()?'0':'1')+it->data(ExplorerRosettesRole).toStringList().join(' ');if(known.contains(key))continue; // its width is already in need
                if(known.size()>2000)known.clear();known.insert(key);need=std::max(need,sizeHintForIndex(model()->index(row,c)).width()+2);}}
        place();
    }
    void setColumnWidth(int column,int width){wanted_[column]=width;place();}
    void alignRight(std::initializer_list<int> columns){for(const int c:columns)horizontalHeaderItem(c)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);}
protected:
    void resizeEvent(QResizeEvent* event)override{QTableWidget::resizeEvent(event);place();}
    void changeEvent(QEvent* event)override{if(event->type()==QEvent::FontChange||event->type()==QEvent::StyleChange)measured_.clear();QTableWidget::changeEvent(event);}
    bool viewportEvent(QEvent* event)override{
        switch(event->type()){case QEvent::Enter:case QEvent::HoverEnter:case QEvent::MouseMove:case QEvent::MouseButtonPress:case QEvent::Wheel:case QEvent::Resize:endSlide();break;default:break;}return QTableWidget::viewportEvent(event);}
    void scrollContentsBy(int dx,int dy)override{endSlide();QTableWidget::scrollContentsBy(dx,dy);}
    void dataChanged(const QModelIndex& from,const QModelIndex& to,const QList<int>& roles)override{QTableWidget::dataChanged(from,to,roles);if(slide_)fresh_=true;}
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
        // The list is at its place already: what goes down is a picture of it, the new rows come in from above.
        if(sliding()){QPainter p(viewport());const double u=motion::eased(motion::standard(),at()/double(SlideMs)),down=slide_*u;p.drawPixmap(QPointF(0,down),before_);p.setOpacity(u);p.drawPixmap(QPointF(0,down-slide_),after_);p.setOpacity(1);
            p.drawPixmap(QRectF(0,down-slide_,viewport()->width(),slide_),after_,QRectF(0,0,after_.width(),slide_*after_.devicePixelRatio()));if(gold_)sweep(p,band().translated(0,int(down-slide_)));return;}
        QTableWidget::paintEvent(event);
        if(arriving()&&rowCount()&&gold_){QPainter p(viewport());sweep(p,band());}
        if(rowCount()||empty_.isEmpty())return;QPainter p(viewport());QFont f(font());f.setPixelSize(14);p.setFont(f);p.setPen(QColor("#9fc4c4"));p.drawText(viewport()->rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);
    }
private:
    QHash<int,int> needs_,wanted_;QHash<int,QSet<QString>> measured_;QSet<int> drawn_;bool placing_{};
    bool stretches(int column)const{return horizontalHeader()->sectionResizeMode(column)==QHeaderView::Stretch;}
    void place(){
        if(placing_)return;placing_=true;int wide=0;
        for(int c=0;c<columnCount();++c)if(!isColumnHidden(c))wide+=stretches(c)?std::max(needs_.value(c),90):drawn_.contains(c)?columnWidth(c):std::max(needs_.value(c),wanted_.value(c,columnWidth(c)));
        const bool tight=wide>viewport()->width();
        for(int c=0;c<columnCount();++c)if(!isColumnHidden(c)&&!stretches(c)&&!drawn_.contains(c)&&(needs_.contains(c)||wanted_.contains(c))){
            const int need=needs_.value(c),to=tight&&need&&!itemDelegateForColumn(c)?need:std::max(need,wanted_.value(c));if(to!=columnWidth(c))QTableWidget::setColumnWidth(c,to);}
        placing_=false;
    }
    bool follow(const QTableWidgetItem* it){const auto link=it?it->data(ExplorerLinkRole).toString():QString{};if(link.isEmpty()||!onLink)return false;
        // After this event: the link may fill this very table again.
        QMetaObject::invokeMethod(this,[this,link]{if(onLink)onLink(link);},Qt::QueuedConnection);return true;}
    // The whole address of a miner, even when the cell shows its name or cuts it.
    static QString copied(const QTableWidgetItem* it){return it->data(ExplorerMinerRole).isValid()?it->toolTip().section('\n',it->data(ExplorerNameRole).toString().isEmpty()?0:1).section('\n',0,0):it->text();}
    static void copy(const QTableWidgetItem* it){QApplication::clipboard()->setText(copied(it));}
    int at()const{return int(light_.at()*(gold_?LightMs:SlideMs));}
    QRect band()const{const int last=std::min(lit_,rowCount())-1;return last<0?QRect():QRect(0,rowViewportPosition(0),viewport()->width(),rowViewportPosition(last)+rowHeight(last)-rowViewportPosition(0));}
    void sweep(QPainter& p,const QRect& on)const{motion::sweep(p,on,QColor("#ffd700"),light_.at());}
    void endSlide(){if(!before_.isNull()||slide_){before_=after_={};if(std::exchange(slide_,0))viewport()->update();}fresh_=false;}
    // What a new row says can come a moment after it: it is shown at once, even on its way.
    void step(){if(slide_&&!sliding())return endSlide();if(slide_&&std::exchange(fresh_,false)){const int kept=std::exchange(slide_,0);after_=viewport()->grab();slide_=kept;}viewport()->update(sliding()?viewport()->rect():band());}
    QString empty_;int lit_{},slide_{};bool gold_{true},fresh_{};QPixmap before_,after_;motion::Motion light_{viewport()};
};

inline constexpr int RosetteCountIcon=17,RosetteCountGap=10;
// Silver, Bronze and Rust: one small coloured rosette and a count each. Returns where the drawing ends.
inline int paintRosetteCounts(QPainter* p,const QRect& rect,const QVariantList& counts){
    const MeritTier tiers[]{MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};int x=rect.left();const int y=rect.center().y();
    for(int i=0;i<3&&i<counts.size();++i){const int n=counts[i].toInt();if(n<=0)continue;
        gapRosetteIcon(tiers[i],false).paint(p,QRect(x,y-9,RosetteCountIcon-2,18));x+=RosetteCountIcon;const auto text=QString::number(n);
        p->setPen(QColor("#e8fffb"));p->drawText(QRect(x,rect.top(),40,rect.height()),Qt::AlignVCenter|Qt::AlignLeft,text);
        x+=QFontMetrics(p->font()).horizontalAdvance(text)+RosetteCountGap;}
    return x;
}
// The room the same drawing takes, for a column that fits its longest line.
inline int rosetteCountsWidth(const QFontMetrics& font,const QVariantList& counts){
    int width=0;for(int i=0;i<3&&i<counts.size();++i)if(const int n=counts[i].toInt();n>0)width+=RosetteCountIcon+font.horizontalAdvance(QString::number(n))+RosetteCountGap;return width;
}
class RosetteCountDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        QStyleOptionViewItem plain(option);initStyleOption(&plain,index);plain.text.clear();plain.icon={};
        // The table's own style, so its cell rules (column separator, chosen row) also hold in this column.
        (option.widget?option.widget->style():QApplication::style())->drawControl(QStyle::CE_ItemViewItem,&plain,p,option.widget);
        const auto counts=index.data(ExplorerRosettesRole).toList();
        if(counts.size()<3){QStyledItemDelegate::paint(p,option,index);return;}
        p->save();p->setRenderHint(QPainter::Antialiasing);p->setFont(option.font);p->setClipRect(option.rect);const auto area=option.rect.adjusted(Left,0,-Right,0);
        const int end=paintRosetteCounts(p,area,counts);
        if(end==area.left()){p->setPen(QColor("#6f9296"));p->drawText(area,Qt::AlignVCenter|Qt::AlignLeft,QStringLiteral("—"));}
        // Robert 20 Dec 2026: the coins the rosettes received, after their counts. Whole or not at all: a cut sum is a wrong sum.
        else if(counts.size()>3){const auto coins=counts[3].toString();if(!coins.isEmpty()&&end+QFontMetrics(p->font()).horizontalAdvance(coins)<=area.right()){p->setPen(QColor("#9fc5c8"));p->drawText(area,Qt::AlignVCenter|Qt::AlignRight,coins);}}
        p->restore();
    }
    // The column makes room for the coins of its longest line (Alex, 26 Dec 2026: some lines had lost their sum).
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        auto size=QStyledItemDelegate::sizeHint(option,index);const auto counts=index.data(ExplorerRosettesRole).toList();if(counts.size()<3)return size;
        const QFontMetrics font(option.font);const auto coins=counts.size()>3?counts[3].toString():QString{};
        size.setWidth(Left+rosetteCountsWidth(font,counts)+(coins.isEmpty()?0:font.horizontalAdvance(coins)+2)+Right);return size;
    }
private:
    static constexpr int Left=8,Right=6;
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
    // A figure that a fact just changed: its digits roll from the one before, and shine once in this colour.
    void changed(const QString& before,const QColor& light){
        if(before.isEmpty()||before==text()||!motion::Motion::possible(this))return;before_=before;light_=light;
        if(!move_)move_=new motion::Motion(this);move_->play(ShineMs,QEasingCurve::Linear);}
    void hold(int ms){if(move_)move_->hold(ms);}
    bool moving()const{return move_&&move_->moving();}
    static constexpr int ShineMs=1800,RollMs=420;
protected:
    void paintEvent(QPaintEvent* event)override{
        if(moving()){const double ms=move_->at()*ShineMs;QPainter p(this);QFont f(font());while(f.pixelSize()>12&&QFontMetrics(f).horizontalAdvance(text())>contentsRect().width())f.setPixelSize(f.pixelSize()-1);p.setFont(f);
            motion::rollText(p,QRectF(contentsRect()),before_,text(),ms/RollMs,motion::between(light_,palette().color(foregroundRole()),motion::part(ms,ShineMs*.25,ShineMs)));return;}
        const int room=contentsRect().width();if(const auto brief=property("pgn_short").toString();!brief.isEmpty()&&fontMetrics().horizontalAdvance(text())>room){QPainter p(this);p.setFont(font());p.setPen(palette().color(foregroundRole()));p.drawText(contentsRect(),int(alignment())|Qt::TextSingleLine,fontMetrics().elidedText(brief,Qt::ElideRight,room));return;}
        if(textFormat()==Qt::RichText||fontMetrics().horizontalAdvance(text())<=room){QLabel::paintEvent(event);return;}
        QPainter p(this);QFont f(font());if(figure_)while(f.pixelSize()>12&&QFontMetrics(f).horizontalAdvance(text())>room)f.setPixelSize(f.pixelSize()-1);
        p.setFont(f);p.setPen(palette().color(foregroundRole()));p.drawText(contentsRect(),int(alignment())|Qt::TextSingleLine,QFontMetrics(f).elidedText(text(),Qt::ElideRight,room));
    }
private:
    bool figure_;QString before_;QColor light_;motion::Motion* move_{};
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
    void glow(){light_.play(2400,QEasingCurve::Linear);}
    // 41A: what a pot holds, as a level that stays in its card: `share` of the most this computer has seen in it.
    void fill(double share,const QColor& color){if(share!=level_||!pour_.moving())before_=level_;if(share==level_)return;level_=share;color_=color;update();}
    double level()const{return level_;}
    // A pot took coins in, or a block paid from it: its level goes to the new one. How much is the figure, exact at once.
    // At the top of its scale the level itself does not move: what came in then rises from the level it had, `held` of the new one.
    void pour(bool in,const QColor& color,double held=1){in_=in;color_=color;if(in&&before_>=level_)before_=level_*std::clamp(held,0.,.92);pour_.play(in?1100:800,QEasingCurve::Linear);}
    void hold(int ms){pour_.hold(ms);}
    bool moving()const{return light_.moving()||pour_.moving();}
protected:
    void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton&&rect().contains(e->position().toPoint())&&onOpen)onOpen();}
    void keyPressEvent(QKeyEvent* e)override{if(onOpen&&(e->key()==Qt::Key_Return||e->key()==Qt::Key_Enter||e->key()==Qt::Key_Space))onOpen();else QFrame::keyPressEvent(e);}
    void paintEvent(QPaintEvent* e)override{QFrame::paintEvent(e);if(!moving()&&level_<=0)return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        if(!pour_.moving())material::liquid(p,QRectF(rect()).adjusted(1,1,-1,-1),8,color_,level_,.6,0,0,.45);else{const double u=pour_.at(),rise=motion::eased(motion::standard(),in_?u/.55:u),level=motion::between(before_,level_,rise),strong=.6+.4*motion::bump(u,0,1);const QRectF in=QRectF(rect()).adjusted(1,1,-1,-1);
            // The surface moves with what comes in or goes out, and is still again when the level is.
            material::liquid(p,in,8,color_,level,strong,2.4*std::sin(M_PI*std::min(1.,in_?u/.8:u)),u*13,.45);if(in_)material::gleam(p,in,8,motion::warm(color_),motion::part(u,.45,.95),.28);}
        if(light_.moving()){const double u=light_.at(),rest=1-motion::soft(motion::part(u,.25,1));const QRectF in=QRectF(rect()).adjusted(1,1,-1,-1);const QColor gold("#ffd700"),warm=motion::warm(gold);
            QLinearGradient wash(in.topLeft(),in.bottomLeft());wash.setColorAt(0,motion::faded(warm,.2*rest));wash.setColorAt(1,motion::faded(warm,.05*rest));p.setPen(Qt::NoPen);p.setBrush(wash);p.drawRoundedRect(in,8,8);
            motion::drawEdge(p,in,8,0,motion::soft(motion::part(u,0,.2)),motion::faded(gold,rest),2);material::gleam(p,in,8,QColor("#fff3c4"),motion::part(u,.06,.4),.34);}}
private:
    motion::Motion light_{this},pour_{this};bool in_{};QColor color_;double level_{},before_{};
};

// The block being built, above the blocks already found: what the network is doing now, in one line.
class ExplorerNextBlock final:public QPushButton {
public:
    explicit ExplorerNextBlock(QWidget* parent=nullptr):QPushButton(parent){
        setObjectName("pgn-explorer-next");setCheckable(true);setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::TabFocus);setToolTip("The block the network is working on now: tickets, audits and rosettes, live from your node");
        setStyleSheet("QPushButton#pgn-explorer-next{text-align:left;background:#061b22;border:1px dashed #2a737e;border-radius:8px;padding:0;min-height:42px;max-height:42px;}QPushButton#pgn-explorer-next:hover,QPushButton#pgn-explorer-next:focus{border-color:#69efc5;}QPushButton#pgn-explorer-next:checked{border:1px solid #69efc5;background:#0d4948;}");
    }
    void present(const QString& title,const QString& text){if(title==title_&&text==text_)return;if(title!=title_&&!title_.isEmpty()){before_=title_;next_.play(NextMs,QEasingCurve::Linear);}title_=title;text_=text;setAccessibleName(title+", being built. "+text);update();}
    QString text()const{return title_+" · "+text_;}
    void hold(int ms){next_.hold(ms);}
    bool moving()const{return next_.moving();}
    static constexpr int NextMs=1100;
protected:
    void paintEvent(QPaintEvent* e)override{
        QPushButton::paintEvent(e);QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const auto in=rect().adjusted(12,0,-12,0);
        // This block has its Gold: the card shines gold and hands it down to the list, the next one is already named.
        const double ms=next_.moving()?next_.at()*NextMs:NextMs;const QPointF seat(in.left()+7.5,in.center().y()+.5);
        if(ms<NextMs){const QRectF card=QRectF(rect()).adjusted(1,1,-1,-1);const QColor gold("#ffd700"),warm=motion::warm(gold);const double rest=1-motion::soft(motion::part(ms,320,NextMs));
            p.save();p.setOpacity(rest);material::plate(p,card,8,gold,1.7,gold,.9);p.restore();material::gleam(p,card,8,QColor("#fff3c4"),motion::part(ms,40,620),.4);
            motion::drawGlow(p,seat,26,warm,.8*motion::bump(ms,0,560));material::ripple(p,seat,6,30,gold,motion::part(ms,60,560),1.8);
            // The Gold presses on its card, then falls into the list with its light behind it.
            const auto at=[&](int back){return seat+QPointF(0,motion::eased(motion::leave(),motion::part(ms-back*16.,240,640))*40);};const double seen=1-motion::part(ms,560,660);
            if(ms>240)material::comet(p,at,warm,4,.7*seen,7);const double grown=ms<240?1+.28*motion::bump(ms,0,240):1-.25*motion::part(ms,240,640);
            p.save();p.setOpacity(seen);p.translate(at(0));p.scale(grown,grown);p.setRenderHint(QPainter::SmoothPixmapTransform);gapRosetteIcon(MeritTier::Gold,false).paint(&p,QRect(-10,-12,20,23));p.restore();}
        // The place of the next block: hollow, drawn again once the Gold has left.
        if(const double place=motion::soft(motion::part(ms,600,900));place>0){const QRectF box(in.left(),seat.y()-7.5,15,15);material::well(p,box,4,place);p.setPen(QPen(motion::faded(QColor("#69efc5"),place),1.4,Qt::DashLine));p.setBrush(Qt::NoBrush);p.drawRoundedRect(box,4,4);}
        QFont f("Segoe UI");f.setPixelSize(13);f.setWeight(QFont::DemiBold);p.setFont(f);p.setPen(QColor("#e8fffb"));const int x=in.left()+25;motion::rollText(p,QRectF(x,in.top(),in.width(),in.height()),before_,title_,next_.moving()?next_.at()*NextMs/420:1,QColor("#e8fffb"));const int used=25+p.fontMetrics().horizontalAdvance(title_)+14;
        f.setWeight(QFont::Normal);f.setPixelSize(12);p.setFont(f);p.setPen(QColor(isChecked()?"#d9f3f4":"#9fc4c4"));const QRect rest(in.left()+used,in.top(),in.width()-used,in.height());p.drawText(rest,Qt::AlignRight|Qt::AlignVCenter,p.fontMetrics().elidedText(text_,Qt::ElideRight,rest.width()));
    }
private:
    QString title_,text_,before_;motion::Motion next_{this};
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
    QString caption()const{return caption_->text();}QString value()const{return value_->text();}
    // A new block changed this figure: its digits roll from the one before.
    void changed(const QString& before){value_->changed(before,QColor("#ffd700"));}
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
        // Without a target the scale still places this Gold: what its range had to reach is only known once it is audited.
        target_=target;merit_=merit;record_=record;QString text=std::isfinite(target)?QString("Difficulty %1, this Gold %2").arg(target,0,'f',2).arg(merit,0,'f',3):QString("This Gold %1").arg(merit,0,'f',3);
        if(std::isfinite(record))text+=(merit>record?QString(", above the best merit known for a gap of the same length, %1"):QString(", best merit known for a gap of the same length %1")).arg(record,0,'f',2);setAccessibleName(text);
        setToolTip(std::isfinite(record)&&merit>record?"This Gold has a higher merit than every gap of the same length in the Prime Gap List":std::isfinite(record)?"Best for this gap length: the highest merit anyone has found for a gap of exactly the same length, from the public Prime Gap List. It is not the world record of all gaps.":"The best merit known for this gap length appears once the public Prime Gap List has been read");update();
    }
    double target()const{return target_;}double merit()const{return merit_;}double record()const{return record_;}
    // Another Gold is opened: its point starts from what its block asked and climbs to its true merit.
    void climb(){if(std::isfinite(merit_)&&std::isfinite(target_))climb_.play(ClimbMs,QEasingCurve::Linear);}
    void hold(int ms){climb_.hold(ms);}
    bool moving()const{return climb_.moving();}
    static constexpr int ClimbMs=1500;
protected:
    void paintEvent(QPaintEvent*)override{
        if(!std::isfinite(merit_))return;const bool asked=std::isfinite(target_);QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QFont f(font());f.setPixelSize(12);p.setFont(f);const QFontMetrics m(f);
        const bool known=std::isfinite(record_);const double low=(asked?std::min(target_,merit_):merit_)-.8,high=std::max(known?record_:merit_+1.5,merit_)+.8;const double left=8,right=width()-8,y=height()/2.;
        const auto at=[&](double v){return left+(v-low)/(high-low)*(right-left);};
        const auto label=[&](double x,double top,const QString& text,const QColor& ink,double from){const double w=m.horizontalAdvance(text);const double lx=std::clamp(x-w/2,from,std::max(from,right-w));p.setPen(ink);p.drawText(QRectF(lx,top,w+2,16),Qt::AlignLeft|Qt::AlignVCenter,text);return lx+w;};
        p.setPen(QPen(QColor("#04161b"),7,Qt::SolidLine,Qt::RoundCap));p.drawLine(QPointF(left,y),QPointF(right,y));QLinearGradient rail(left,0,right,0);rail.setColorAt(0,QColor("#17434d"));rail.setColorAt(1,QColor("#2f7a80"));p.setPen(QPen(QBrush(rail),4,Qt::SolidLine,Qt::RoundCap));p.drawLine(QPointF(left,y),QPointF(right,y));
        const double ms=climb_.moving()?climb_.at()*ClimbMs:ClimbMs,here=!asked?merit_:motion::between(target_,merit_,motion::eased(motion::standard(),(ms-150)/900));
        if(asked){const double from=at(target_),to=at(here);QLinearGradient climbed(from,0,to+(from==to),0);climbed.setColorAt(0,QColor("#8a6a12"));climbed.setColorAt(.55,QColor("#e0b51c"));climbed.setColorAt(1,QColor("#ffe45c"));p.setPen(QPen(QBrush(climbed),4,Qt::SolidLine,Qt::FlatCap));p.drawLine(QPointF(from,y),QPointF(to,y));}
        const auto mark=[&](double v,const QColor& ink){p.setPen(QPen(ink,2));p.drawLine(QPointF(at(v),y-9),QPointF(at(v),y+9));};
        double end=left-14;if(asked){mark(target_,QColor("#e8fffb"));end=label(at(target_),y+15,QString("Difficulty %1").arg(target_,0,'f',2),QColor("#9fc4c4"),left);}
        if(known){mark(record_,QColor("#69efc5"));label(at(record_),y+15,QString("Best for this gap length %1").arg(record_,0,'f',2),QColor("#69efc5"),end+14);}
        const QPointF point(at(here),y);const QColor shine("#ffd700");motion::drawGlow(p,point,26,motion::warm(shine),.22+.6*motion::bump(ms,150,ClimbMs));
        if(asked)material::ripple(p,point,8,30,shine,motion::part(ms,880,ClimbMs),2);if(known&&merit_>record_)material::sparks(p,point,32,shine,motion::part(ms,900,ClimbMs));
        gapRosetteIcon(MeritTier::Gold,false).paint(&p,QRect(qRound(point.x())-9,qRound(point.y())-10,18,21));
        const auto gold=QString("This Gold %1").arg(merit_,0,'f',2);const double end2=label(at(merit_),y-31,gold,QColor("#ffd700"),left);
        // How far it passed what was asked, when there is room to say it.
        if(const auto over=QString("%1 above the minimum").arg(merit_-target_,0,'f',2);merit_>=target_){const double w=m.horizontalAdvance(over);const auto ink=motion::faded(QColor("#9fc4c4"),motion::part(ms,900,1200));
            const double after=end2+12,ahead=end2-m.horizontalAdvance(gold)-12-w;if(after+w<=right){p.setPen(ink);p.drawText(QRectF(after,y-31,w+2,16),Qt::AlignLeft|Qt::AlignVCenter,over);}else if(ahead>=left){p.setPen(ink);p.drawText(QRectF(ahead,y-31,w+2,16),Qt::AlignLeft|Qt::AlignVCenter,over);}}
    }
private:
    double target_{std::nan("")},merit_{std::nan("")},record_{std::nan("")};motion::Motion climb_{this};
};
} // namespace pgn::ui
