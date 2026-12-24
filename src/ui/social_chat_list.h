#pragma once
#include "social/social_timeline.h"
#include "ui/motion.h"
#include "ui/social_message_delegate.h"
#include "ui/social_entry_delegate.h"
#include <QListWidget>
#include <QPushButton>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShowEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QGraphicsOpacityEffect>
#include <functional>

namespace pgn::ui {
// Qt lays variable-height delegates out again after insertion/resize. Preserve
// the visible message and its pixel offset, rather than a stale scrollbar range.
// https://doc.qt.io/qt-6/qabstractitemview.html#ScrollMode-enum
// https://doc.qt.io/qt-6/qlistview.html#resizeMode-prop
class SocialChatList final:public QListWidget {
    struct Bookmark {QString id;int top{};bool bottom{true};};
    QVector<social::TimelineKey> keys_;
    QPushButton* pill_{};
    void placePill(){if(!pill_)return;pill_->adjustSize();pill_->move((width()-pill_->width())/2,height()-pill_->height()-12);pill_->raise();}
    static void fill(QListWidgetItem* item,const social::TimelineRow& row){
        const auto name=SocialDisplayName(row.authorId,row.author);
        // The text is what search and assistive tools read; the delegate paints the row itself.
        if(row.kind==social::TimelineRow::Kind::Card){
            auto text=row.cardTitle+QString::fromUtf8(" · ")+name+" "+row.body;
            if(row.cardKind==social::ChainCard::Kind::NewMiner)
                text+="\n"+social::cardTimeLabel(row,row.time.toUTC().toString("yyyy-MM-dd HH:mm 'UTC'"));
            item->setText(text);
        }
        else item->setText(name+QString::fromUtf8(" · ")+row.time.toUTC().toString("yyyy-MM-dd HH:mm 'UTC'")+"\n"+row.body);
        item->setData(Qt::UserRole,row.id);item->setData(AuthorRole,name);item->setData(AuthorIdRole,row.authorId);item->setData(BodyRole,row.body);
        item->setData(MessageRowRole,QVariant::fromValue(row));item->setData(GroupedRole,!row.groupStart);
        item->setToolTip({});
    }
    static constexpr int GroupedRole=Qt::UserRole+61;   // the row follows its author's previous message in the conversation
    Bookmark desired_;bool updating_{},applying_{},pending_{},followNext_{},unseen_{};quint64 revision_{};
    // The rows shown stop before the latest message: the reader went far back and the newest rows were let go
    // (Alex, 23 Dec 2026: long conversations, as in Discord). The bottom of the list is then not the latest message.
    bool away_{},holdNext_{};
    void showPill(){if(!pill_)return;pill_->setText(QString::fromUtf8(away_?"↓  Latest messages":"↓  New messages"));const bool came=!pill_->isVisible()&&(unseen_||away_);pill_->setVisible(unseen_||away_);placePill();
        if(!came||!motion::Motion::possible(pill_))return;   // it fades in; a click on it already works
        if(!pillIn_){pillIn_=new motion::Motion(pill_);
            pillIn_->onStep=[this]{if(auto* fade=static_cast<QGraphicsOpacityEffect*>(pill_->graphicsEffect()))fade->setOpacity(pillIn_->at());};
            pillIn_->onDone=[this]{pill_->setGraphicsEffect(nullptr);};}
        auto* fade=new QGraphicsOpacityEffect(pill_);fade->setOpacity(0);pill_->setGraphicsEffect(fade);pillIn_->play(200);}
    motion::Motion* pillIn_{};
    // ---- What just came, shown once (Alex, 24 Dec 2026, choice 43A). The rows take their final place at once, as before:
    // the view shows its picture from just before, which goes up and lets the new ones in from below. Twenty at once go
    // up together. With the pointer over the conversation nothing slides: the new rows appear where they are.
    static constexpr int RiseMs=420,SettleMs=300;
    motion::Motion* came_{};QPixmap before_,after_;bool live_{},arriving_{},photo_{};
    QStringList fresh_;QString keptOwn_;QString anchorId_;int anchorTop_{};QPoint pushed_;   // how far the old rows go up, and where the new ones begin
    QListWidgetItem* rowOf(const QString& id)const{for(int r=count()-1;r>=0;--r)if(item(r)->data(Qt::UserRole).toString()==id)return item(r);return nullptr;}
    bool sliding()const{return !before_.isNull();}
    bool pointerInside()const{return viewport()->rect().contains(viewport()->mapFromGlobal(QCursor::pos()));}
    QPixmap picture(){QScopedValueRollback<bool> guard(photo_,true);return viewport()->grab();}
    QRect cameArea()const{
        if(sliding())return viewport()->rect();
        QRect area;for(const auto& id:fresh_)if(auto* row=rowOf(id))area|=visualItemRect(row);
        if(auto* row=rowOf(keptOwn_))area|=visualItemRect(row);
        return area&viewport()->rect();}
    void endCame(){if(arriving_){arriving_=false;forgetCame();viewport()->update();}if(came_)came_->finish();}
    void forgetCame(){before_=after_={};fresh_.clear();keptOwn_.clear();}
    // Which rows of this change are news: those that follow everything already there, and the reader's own message when
    // the node keeps it. Older pages, a corrected message or a card found further up move nothing.
    void announce(const social::TimelinePatch& patch,const QVector<social::TimelineRow>& rows){
        endCame();
        if(!live_||patch.rebuild||holdNext_||away_||!followingLatest()||!search_.isEmpty()||!motion::Motion::possible(viewport()))return;
        QStringList leaving;for(const int index:patch.remove){const auto row=item(index)->data(MessageRowRole).value<social::TimelineRow>();if(row.id.startsWith("pending:"))leaving<<row.body;}
        bool cards=false;for(int r=0;r<count()&&!cards;++r)cards=item(r)->data(MessageRowRole).value<social::TimelineRow>().kind==social::TimelineRow::Kind::Card;
        const QSet<int> added(patch.insert.begin(),patch.insert.end());bool waitingBelow=false;
        for(int index=int(rows.size())-1;index>=0;--index){const auto& row=rows[index];
            if(!added.contains(index)){if(row.id.startsWith("pending:")){waitingBelow=true;continue;}break;}
            if(row.kind==social::TimelineRow::Kind::Card&&!cards)continue;   // the first cards read are no news
            if(row.own&&leaving.contains(row.body)){keptOwn_=row.id;continue;}
            fresh_.prepend(row.id);}
        if(fresh_.isEmpty()&&keptOwn_.isEmpty())return;
        const bool atEnd=verticalScrollBar()->maximum()-verticalScrollBar()->value()<=2;
        if(!fresh_.isEmpty()&&keptOwn_.isEmpty()&&!waitingBelow&&atEnd&&!pending_&&!pointerInside()){
            int first=count();anchorId_.clear();   // the first row wholly on screen tells how far the others go up
            for(int r=count()-1;r>=0;--r){const auto rect=visualItemRect(item(r));if(rect.bottom()<0)break;if(!item(r)->isHidden()&&rect.top()>=0){first=r;anchorId_=item(r)->data(Qt::UserRole).toString();anchorTop_=rect.top();}}
            // Rows let go far above change nothing on screen; one that leaves the screen has no place in this picture.
            if(std::all_of(patch.remove.begin(),patch.remove.end(),[&](int index){return index<first;}))before_=picture();}
        arriving_=true;}
    void rise(){
        if(!arriving_)return;
        arriving_=false;
        if(!motion::Motion::possible(viewport())){forgetCame();return;}
        if(!came_){came_=new motion::Motion(viewport(),[this]{return cameArea();});came_->onDone=[this]{const auto area=cameArea();forgetCame();viewport()->update(area);};}
        if(sliding()){
            after_=picture();const int high=viewport()->height();auto* first=rowOf(fresh_.first());auto* anchor=rowOf(anchorId_);
            pushed_={anchor?qBound(0,anchorTop_-visualItemRect(anchor).top(),high):high,first?qBound(0,visualItemRect(first).top(),high):0};
            came_->play(RiseMs);
        }else came_->play(SettleMs,QEasingCurve::Linear);}
    void showEvents(QPaintEvent* event){
        if(sliding()){   // the picture before goes up, the new rows come from under it
            QPainter p(viewport());p.setClipRegion(event->region());const double at=came_&&came_->moving()?came_->at():0;const int high=viewport()->height();
            p.fillRect(viewport()->rect(),SocialDark::color(SocialDark::Base));p.drawPixmap(QPointF(0,-pushed_.x()*at),before_);
            if(after_.isNull())return;
            const int top=pushed_.y();const double scale=after_.devicePixelRatio(),down=motion::between(high-top,0,at);
            p.fillRect(QRectF(0,top+down,viewport()->width(),high-top),SocialDark::color(SocialDark::Base));
            p.drawPixmap(QRectF(0,top+down,viewport()->width(),high-top),after_,QRectF(0,top*scale,viewport()->width()*scale,(high-top)*scale));return;}
        QListWidget::paintEvent(event);
        if(!came_||!came_->moving())return;
        // A new row appears; the reader's own message, pale while it was on its way, takes its full colours.
        QPainter p(viewport());p.setClipRegion(event->region());const double left=1-came_->at();
        for(const auto& id:fresh_)if(auto* row=rowOf(id))p.fillRect(visualItemRect(row),SocialDark::color(SocialDark::Base,qRound(255*left)));
        if(auto* row=rowOf(keptOwn_))p.fillRect(visualItemRect(row),SocialDark::color(SocialDark::Base,qRound(115*left)));}
    // The reactions that this change brings (choice 44A).
    motion::Motion* reacted_{};QSet<QString> reactedRows_;
    QVector<SocialMessageDelegate::ReactionMove> reactionMoves(const social::TimelineRow& old,const social::TimelineRow& now)const{
        QVector<SocialMessageDelegate::ReactionMove> out;
        if(!live_||old.kind!=social::TimelineRow::Kind::Message||now.kind!=old.kind)return out;
        for(const auto& r:now.reactions){const social::Reaction* was=nullptr;for(const auto& o:old.reactions)if(o.id==r.id)was=&o;
            if(was&&was->selected==r.selected&&was->count==r.count)continue;
            out.append({now.id,r.id,was?was->count.value_or("1"):QString{},!was,r.selected&&(!was||!was->selected),was&&was->selected});}
        return out;}
    void showReactions(QVector<SocialMessageDelegate::ReactionMove> moves){
        if(!messages_||moves.isEmpty()||!motion::Motion::possible(viewport()))return;
        if(!reacted_){reacted_=new motion::Motion(viewport(),[this]{QRect area;for(const auto& id:reactedRows_)if(auto* row=rowOf(id))area|=visualItemRect(row);return area&viewport()->rect();});
            reacted_->onStep=[this]{messages_->setMovedAt(reacted_->at()*SocialMessageDelegate::ReactionMs);for(const auto& id:reactedRows_)if(auto* row=rowOf(id))viewport()->update(visualItemRect(row));};}
        reacted_->finish();reactedRows_.clear();for(const auto& move:moves)reactedRows_.insert(move.message);
        messages_->setMoved(std::move(moves));reacted_->play(SocialMessageDelegate::ReactionMs,QEasingCurve::Linear);}
    motion::Motion* lit_{};bool dimming_{};QString litId_;   // the message reached by a jump
    Bookmark capture()const{
        // An empty list is at its latest message, whatever its scroll bar still says of the channel left (Alex 20 Dec 2026, 22:55:
        // golds and every channel opened at the top).
        Bookmark result;result.bottom=count()==0||verticalScrollBar()->maximum()-verticalScrollBar()->value()<=2;
        // Prefer a visible message start: preserving a negative offset larger
        // than the reflowed row would move that message wholly out of view.
        for(int row=0;row<count();++row){auto* entry=item(row);if(entry->isHidden())continue;const auto rect=visualItemRect(entry);if(rect.bottom()<0)continue;if(result.id.isEmpty()||rect.top()>=0){result.id=entry->data(Qt::UserRole).toString();result.top=rect.top();}if(rect.top()>=0)break;}
        return result;
    }
    void unseen(bool value){if(unseen_==value)return;unseen_=value;showPill();if(unseenChanged)unseenChanged(value);}
    void remember(){if(updating_||applying_||pending_)return;desired_=capture();if(desired_.bottom)unseen(false);}
    void apply(){
        QScopedValueRollback<bool> guard(applying_,true);doItemsLayout();
        if(desired_.bottom){scrollToBottom();return;}
        for(int row=0;row<count();++row){auto* entry=item(row);if(!entry->isHidden()&&entry->data(Qt::UserRole).toString()==desired_.id){
            scrollToItem(entry,QAbstractItemView::PositionAtTop);
            verticalScrollBar()->setValue(verticalScrollBar()->value()+visualItemRect(entry).top()-desired_.top);return;
        }}
        // Retention can remove an anchor. Do not pretend it is still available.
        scrollToTop();setProperty("pgn_chat_anchor_unavailable",!desired_.id.isEmpty());
    }
    void settle(){
        pending_=true;const auto token=++revision_;
        QTimer::singleShot(0,this,[this,token]{if(token!=revision_||!isVisible())return;apply();
            // Let viewport/scrollbar geometry changes finish before accepting a
            // position as stable. A newer update/channel invalidates both jobs.
            QTimer::singleShot(0,this,[this,token]{if(token!=revision_||!isVisible())return;apply();pending_=false;desired_=capture();if(desired_.bottom)unseen(false);rise();});
        });
    }
    SocialMessageDelegate* messages_{};QPoint pressed_;
    QString search_;bool context_{};   // the words searched for; a found message shown in its conversation
    QStyleOptionViewItem optionAt(const QModelIndex& index)const{QStyleOptionViewItem option;option.rect=visualRect(index);return option;}
    QString linkAt(const QPoint& point)const{const auto index=indexAt(point);return messages_&&index.isValid()?messages_->linkAt(optionAt(index),index,point):QString{};}
    SocialMessageDelegate::Tool toolAt(const QPoint& point)const{const auto index=indexAt(point);return messages_&&index.isValid()?messages_->toolAt(optionAt(index),index,point):SocialMessageDelegate::NoTool;}
    QString reactionAt(const QPoint& point)const{const auto index=indexAt(point);return messages_&&index.isValid()?messages_->reactionAt(optionAt(index),index,point):QString{};}
    QPersistentModelIndex pointed_;   // the row whose actions follow the pointer
    void point(const QPoint& at){if(!messages_)return;messages_->setPointer(at);const QPersistentModelIndex now=indexAt(at);
        if(pointed_.isValid())viewport()->update(visualRect(pointed_));if(now.isValid())viewport()->update(visualRect(now));pointed_=now;}
    QString replyAt(const QPoint& point)const{const auto index=indexAt(point);return messages_&&index.isValid()&&messages_->replyRect(optionAt(index),index).contains(point)?SocialMessageDelegate::row(index).replyTo:QString{};}
protected:
    void paintEvent(QPaintEvent* event)override{if(photo_)QListWidget::paintEvent(event);else showEvents(event);}
    // The pointer comes over the conversation while it goes up: it is at its place at once, nothing moves under the pointer.
    void mouseMoveEvent(QMouseEvent* event)override{if(sliding())endCame();QListWidget::mouseMoveEvent(event);point(event->pos());
        const bool hand=toolAt(event->pos())!=SocialMessageDelegate::NoTool||!reactionAt(event->pos()).isEmpty()||!linkAt(event->pos()).isEmpty()||!replyAt(event->pos()).isEmpty();
        if(hand!=(viewport()->cursor().shape()==Qt::PointingHandCursor))viewport()->setCursor(hand?Qt::PointingHandCursor:Qt::ArrowCursor);}
    void mousePressEvent(QMouseEvent* event)override{if(sliding())endCame();pressed_=event->pos();QListWidget::mousePressEvent(event);}
    void mouseReleaseEvent(QMouseEvent* event)override{QListWidget::mouseReleaseEvent(event);
        if(event->button()!=Qt::LeftButton||(event->pos()-pressed_).manhattanLength()>4)return;
        if(const auto tool=toolAt(event->pos());tool!=SocialMessageDelegate::NoTool){if(toolActivated)toolActivated(indexAt(event->pos()).data(Qt::UserRole).toString(),tool,event->pos());return;}
        if(const auto emoji=reactionAt(event->pos());!emoji.isEmpty()){if(reactionClicked)reactionClicked(indexAt(event->pos()).data(Qt::UserRole).toString(),emoji);return;}
        if(const auto url=linkAt(event->pos());!url.isEmpty()){if(linkActivated)linkActivated(url);return;}
        if(const auto id=replyAt(event->pos());!id.isEmpty()){showMessage(id);return;}
        if(searching()&&foundActivated)if(const auto index=indexAt(event->pos());index.isValid())foundActivated(index.data(Qt::UserRole).toString());}
    void leaveEvent(QEvent* event)override{QListWidget::leaveEvent(event);point({-1,-1});}
    // The pointer leaves the messages themselves (their viewport): nothing is under it any more.
    bool viewportEvent(QEvent* event)override{if(event->type()==QEvent::Leave)point({-1,-1});return QListWidget::viewportEvent(event);}
    void resizeEvent(QResizeEvent* event)override{endCame();QListWidget::resizeEvent(event);placePill();settle();}
    void showEvent(QShowEvent* event)override{QListWidget::showEvent(event);settle();}
    void wheelEvent(QWheelEvent* event)override{endCame();++revision_;pending_=false;QListWidget::wheelEvent(event);remember();}
    void keyPressEvent(QKeyEvent* event)override{endCame();++revision_;pending_=false;QListWidget::keyPressEvent(event);remember();}
public:
    // While searching, a found message is read alone: show its header (avatar, name, time) even when it was grouped
    // under its author's previous message. Clearing the search puts the conversation's grouping back.
    void showHeaders(bool all){
        for(int r=0;r<count();++r){auto* entry=item(r);if(!entry->data(GroupedRole).toBool())continue;
            auto row=entry->data(MessageRowRole).value<social::TimelineRow>();if(row.groupStart==all)continue;
            row.groupStart=all;entry->setData(MessageRowRole,QVariant::fromValue(row));}
    }
    // Search, as in Discord: the messages found stand alone with the words marked; a click on one shows it in the
    // conversation, with the messages around it, and the words stay marked. Typing again goes back to the results.
    void setSearch(const QString& words){if(words==search_)return;search_=words;context_=false;
        if(messages_&&messages_->setHighlight(words.trimmed().isEmpty()?QString{}:words))viewport()->update();}
    bool searching()const{return !search_.isEmpty()&&!context_;}
    bool inContext()const{return !search_.isEmpty()&&context_;}
    void showInContext(bool shown){context_=shown;}
    std::function<void(QString)> foundActivated;   // a message found by search was clicked
    // The message reached from a result glows for a moment.
    void flash(const QString& id){
        for(int row=0;row<count();++row){auto* entry=item(row);if(entry->data(Qt::UserRole).toString()!=id)continue;if(lit_)lit_->finish();/* a message still going dark is let go first */entry->setData(JumpedRole,true);litId_=id;light(false);
            QTimer::singleShot(2600,this,[this,id]{if(id==litId_)light(true);else if(auto* row=rowOf(id))row->setData(JumpedRole,{});});return;}
    }
    // It lights up and goes out softly instead of at once.
    void light(bool out){
        if(!lit_){lit_=new motion::Motion(viewport());
            lit_->onStep=[this]{const double at=lit_->at();if(messages_)messages_->setGlow(dimming_?1-at:at);if(auto* row=rowOf(litId_))viewport()->update(visualItemRect(row));};
            lit_->onDone=[this]{if(!dimming_)return;if(auto* row=rowOf(litId_))row->setData(JumpedRole,{});litId_.clear();if(messages_)messages_->setGlow(1);};}
        dimming_=out;lit_->play(200);}
    // The conversation on screen is the one the node gave: what comes from now on is news. Until then (a change of
    // channel, the messages kept from last time, the first answer) nothing moves.
    void goLive(){live_=true;}
    motion::Motion* arrival()const{return came_;}motion::Motion* reactions()const{return reacted_;}   // for a test, that looks at one instant
    std::function<void(bool)> unseenChanged;
    std::function<void(QString)> linkActivated;   // a web address was clicked; the owner asks before opening it
    // One of the actions shown on the message under the pointer was clicked: which message, which action, where.
    std::function<void(QString,SocialMessageDelegate::Tool,QPoint)> toolActivated;
    std::function<void(QString,QString)> reactionClicked;   // a reaction under a message was clicked: which message, which emoji
    QRect previewRectOf(const QString& id)const{   // where the card of a message's link is drawn
        if(!messages_)return {};
        for(int r=0;r<count();++r)if(item(r)->data(Qt::UserRole).toString()==id)return messages_->previewRect(optionAt(model()->index(r,0)),model()->index(r,0));
        return {};}
    QString reactionUnder(const QPoint& point)const{return reactionAt(point);}   // the emoji of the reaction drawn at this point of the list; empty when there is none
    QRect reactionRectOf(const QString& id,const QString& emoji)const{   // where a reaction of a message is drawn
        if(!messages_)return {};
        for(int r=0;r<count();++r)if(item(r)->data(Qt::UserRole).toString()==id){const auto index=model()->index(r,0);return messages_->reactionRect(optionAt(index),index,emoji);}
        return {};}
    void setCanEdit(bool can){if(messages_&&messages_->canEdit()!=can){messages_->setCanEdit(can);viewport()->update();}}
    void setCanReact(bool can){if(messages_&&messages_->canReact()!=can){messages_->setCanReact(can);viewport()->update();}}
    QRect toolRectOf(const QString& id,SocialMessageDelegate::Tool tool)const{   // where an action of a message is drawn, for whoever clicks for the user
        if(!messages_)return {};
        for(int r=0;r<count();++r)if(item(r)->data(Qt::UserRole).toString()==id){const auto index=model()->index(r,0);const auto option=optionAt(index);
            const auto offered=messages_->tools(SocialMessageDelegate::row(index));const int n=offered.indexOf(tool);return n<0?QRect{}:messages_->toolRect(messages_->toolsRect(option,index),n);}
        return {};}
    // The delegate that draws messages also answers "what is under this point".
    void setMessageDelegate(SocialMessageDelegate* delegate){messages_=delegate;setItemDelegate(delegate);}
    // Bring a loaded message into view and select it. False when it is not loaded.
    bool showMessage(const QString& id){
        for(int row=0;row<count();++row){auto* entry=item(row);if(entry->isHidden()||entry->data(Qt::UserRole).toString()!=id)continue;
            endCame();++revision_;pending_=false;setCurrentItem(entry);scrollToItem(entry,QAbstractItemView::PositionAtCenter);remember();return true;}
        return false;
    }
    explicit SocialChatList(QWidget* parent=nullptr):QListWidget(parent){
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // A track that is always there keeps the text width stable: no second layout when history outgrows the view.
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        setResizeMode(QListView::Adjust);setLayoutMode(QListView::SinglePass);setUniformItemSizes(false);
        connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{remember();});
        connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{if(!updating_&&!applying_)settle();});
        connect(verticalScrollBar(),&QScrollBar::sliderPressed,this,[this]{endCame();++revision_;pending_=false;});
        connect(verticalScrollBar(),&QScrollBar::actionTriggered,this,[this]{if(!applying_){endCame();++revision_;pending_=false;}});
    }
    void beginUpdate(){if(!pending_)desired_=capture();if(holdNext_)desired_.bottom=false;++revision_;updating_=true;pending_=true;}
    void endUpdate(){updating_=false;holdNext_=false;if(followNext_&&!away_){desired_.bottom=true;followNext_=false;unseen(false);}settle();}
    // The rows that come next are added under the ones being read: the message at the top of the view stays where it
    // is, even when the reader is at the very bottom.
    void holdPosition(){holdNext_=true;}
    void setAway(bool away){if(away_==away)return;away_=away;if(away_)followNext_=false;showPill();}
    bool away()const{return away_;}
    void newMessages(bool own){if(own)followNext_=true;else if(!desired_.bottom)unseen(true);}
    void followPublished(){followNext_=true;}
    bool followingLatest()const{return !away_&&(desired_.bottom||followNext_);}
    void jumpToLatest(){desired_.bottom=true;followNext_=false;unseen(false);settle();}
    void resetConversation(){endCame();live_=false;++revision_;pending_=false;updating_=false;followNext_=false;holdNext_=false;desired_={};desired_.bottom=true;setAway(false);unseen(false);context_=false;setProperty("pgn_chat_anchor_unavailable",false);
        {QSignalBlocker block(this);clear();}keys_.clear();}
    // The floating "new messages" pill, over the bottom of the conversation.
    QPushButton* newMessagesPill(){
        if(!pill_){pill_=new QPushButton(QString::fromUtf8("↓  New messages"),this);pill_->setObjectName("pgn-social-new-messages");
            pill_->setAccessibleName("Jump to latest message");pill_->setCursor(Qt::PointingHandCursor);pill_->setFocusPolicy(Qt::NoFocus);pill_->hide();}
        return pill_;
    }
    // Bring the widget to these rows by the smallest change: an arriving
    // message inserts one item; an unchanged refresh touches nothing at all.
    // inside() runs within the same scroll-preserving update, for work that
    // also changes row geometry (the search filter). Returns whether anything changed.
    bool setRows(const QVector<social::TimelineRow>& rows,const std::function<void()>& inside={}){
        auto patch=keys_.size()==count()?social::timelinePatch(keys_,rows):social::TimelinePatch{true,{},{},{}};
        if(patch.empty())return false;
        announce(patch,rows);
        QVector<SocialMessageDelegate::ReactionMove> reacted;
        beginUpdate();
        {QSignalBlocker block(this);
         if(patch.rebuild){
             QString selected;if(currentItem())selected=currentItem()->data(Qt::UserRole).toString();
             clear();keys_.clear();
             for(const auto& row:rows){auto* item=new QListWidgetItem;fill(item,row);addItem(item);keys_.append({row.id,row.stamp()});if(row.id==selected&&!selected.isEmpty())setCurrentItem(item);}
         }else{
             for(const int index:patch.remove){delete takeItem(index);keys_.remove(index);}
             for(const int index:patch.insert){auto* item=new QListWidgetItem;fill(item,rows[index]);insertItem(index,item);keys_.insert(index,{rows[index].id,rows[index].stamp()});}
             for(const int index:patch.update){reacted+=reactionMoves(item(index)->data(MessageRowRole).value<social::TimelineRow>(),rows[index]);fill(item(index),rows[index]);keys_[index].stamp=rows[index].stamp();}
         }}
        if(inside)inside();
        endUpdate();showReactions(std::move(reacted));return true;
    }
};
}
