#pragma once
#include "social/social_timeline.h"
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
    void showPill(){if(!pill_)return;pill_->setText(QString::fromUtf8(away_?"↓  Latest messages":"↓  New messages"));pill_->setVisible(unseen_||away_);placePill();}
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
            QTimer::singleShot(0,this,[this,token]{if(token!=revision_||!isVisible())return;apply();pending_=false;desired_=capture();if(desired_.bottom)unseen(false);});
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
    void mouseMoveEvent(QMouseEvent* event)override{QListWidget::mouseMoveEvent(event);point(event->pos());
        const bool hand=toolAt(event->pos())!=SocialMessageDelegate::NoTool||!reactionAt(event->pos()).isEmpty()||!linkAt(event->pos()).isEmpty()||!replyAt(event->pos()).isEmpty();
        if(hand!=(viewport()->cursor().shape()==Qt::PointingHandCursor))viewport()->setCursor(hand?Qt::PointingHandCursor:Qt::ArrowCursor);}
    void mousePressEvent(QMouseEvent* event)override{pressed_=event->pos();QListWidget::mousePressEvent(event);}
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
    void resizeEvent(QResizeEvent* event)override{QListWidget::resizeEvent(event);placePill();settle();}
    void showEvent(QShowEvent* event)override{QListWidget::showEvent(event);settle();}
    void wheelEvent(QWheelEvent* event)override{++revision_;pending_=false;QListWidget::wheelEvent(event);remember();}
    void keyPressEvent(QKeyEvent* event)override{++revision_;pending_=false;QListWidget::keyPressEvent(event);remember();}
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
        for(int row=0;row<count();++row){auto* entry=item(row);if(entry->data(Qt::UserRole).toString()!=id)continue;entry->setData(JumpedRole,true);
            QTimer::singleShot(2600,this,[this,id]{for(int r=0;r<count();++r)if(item(r)->data(Qt::UserRole).toString()==id)item(r)->setData(JumpedRole,{});});return;}
    }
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
            ++revision_;pending_=false;setCurrentItem(entry);scrollToItem(entry,QAbstractItemView::PositionAtCenter);remember();return true;}
        return false;
    }
    explicit SocialChatList(QWidget* parent=nullptr):QListWidget(parent){
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // A track that is always there keeps the text width stable: no second layout when history outgrows the view.
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        setResizeMode(QListView::Adjust);setLayoutMode(QListView::SinglePass);setUniformItemSizes(false);
        connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{remember();});
        connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{if(!updating_&&!applying_)settle();});
        connect(verticalScrollBar(),&QScrollBar::sliderPressed,this,[this]{++revision_;pending_=false;});
        connect(verticalScrollBar(),&QScrollBar::actionTriggered,this,[this]{if(!applying_){++revision_;pending_=false;}});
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
    void resetConversation(){++revision_;pending_=false;updating_=false;followNext_=false;holdNext_=false;desired_={};desired_.bottom=true;setAway(false);unseen(false);context_=false;setProperty("pgn_chat_anchor_unavailable",false);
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
        beginUpdate();
        {QSignalBlocker block(this);
         if(patch.rebuild){
             QString selected;if(currentItem())selected=currentItem()->data(Qt::UserRole).toString();
             clear();keys_.clear();
             for(const auto& row:rows){auto* item=new QListWidgetItem;fill(item,row);addItem(item);keys_.append({row.id,row.stamp()});if(row.id==selected&&!selected.isEmpty())setCurrentItem(item);}
         }else{
             for(const int index:patch.remove){delete takeItem(index);keys_.remove(index);}
             for(const int index:patch.insert){auto* item=new QListWidgetItem;fill(item,rows[index]);insertItem(index,item);keys_.insert(index,{rows[index].id,rows[index].stamp()});}
             for(const int index:patch.update){fill(item(index),rows[index]);keys_[index].stamp=rows[index].stamp();}
         }}
        if(inside)inside();
        endUpdate();return true;
    }
};
}
