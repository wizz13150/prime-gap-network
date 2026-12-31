#include "ui/date_text.h"
#include "ui/social_view.h"
#include "ui/social_links_widget.h"
#include "ui/tab_pages.h"
#include "ui/social_news_widget.h"
#include "ui/loading_outline.h"
#include "ui/refresh_button.h"
#include "social/social_name_availability.h"
#include "ui/empty_hint.h"
#include "social/social_numbers.h"
#include "social/social_leaderboard_cache.h"
#include "social/social_mining_operator.h"
#include "social/social_miner_profile.h"
#include "social/social_timeline.h"
#include "ui/social_channel_delegate.h"
#include <utility>
#include <atomic>
#include <QTextCharFormat>
#include <QThreadPool>
#include <QMutex>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QRegularExpression>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include "ui/render/horizon_coin_navigation.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/social_light_style.h"
#include "ui/social_entry_delegate.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/social_leaderboard_table.h"
#include "ui/miner_sheet.h"
#include <QBuffer>
#include "ui/ranked_ranges_table.h"
#include "ui/social_icons.h"
#include "ui/social_chat_style.h"
#include "ui/social_workspace_refinement.h"
#include "ui/social_compose_edit.h"
#include "ui/social_compose_frame.h"
#include "ui/social_emoji_picker.h"
#include "ui/social_link_page.h"
#include <QStyleOptionHeader>
#include "ui/social_access_dialog.h"
#include "social/social_access.h"
#include "social/social_governance.h"
#include <QInputDialog>
#include <QDialogButtonBox>
#include "ui/social_face_cache.h"
#include <QStandardPaths>
#include <QMessageBox>
#include "ui/social_controls.h"
#include "ui/social_presentation.h"
#include "ui/social_chat_list.h"
#include <QInputMethodEvent>
#include "ui/social_forum_thread.h"
#include <QFrame>
#include <QMenu>
#include "ui/miner_profile_dialog.h"
#include <QLocale>
#include <QClipboard>
#include <QApplication>
#include <QMouseEvent>
#include <QUuid>
#include <memory>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QHelpEvent>
#include <QStyle>
#include <QToolTip>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyleOptionFocusRect>
#include <QTableWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <QDesktopServices>
#include <QSettings>
#include "ui/social_merit_page.h"
#include "ui/social_face_moderation.h"
#include <QSplitter>
#include <algorithm>
namespace pgn::ui {
namespace {
const char* names[]={"Chat","Publications","Forum","Miners"};
const char* nouns[]={"messages","publications","topics","miners"};
constexpr int LoadedLimit=500;
// The members column opens a little wider than its former 204 px, at the same width whatever the names are, and
// stays adjustable; the width set by hand is kept (Alex, 18 Dec 2026: "pas dynamique au pseudo le plus long").
constexpr int MembersDefaultWidth=240,MembersMinimumWidth=170,MembersMaximumWidth=460;
// QSplitter shares its first width in proportion to the sizes it was given: set the column's exact width once the
// splitter has its own, then leave it to the user's hand (the conversation takes every later change of window width).
class MembersWidth final:public QObject {
    QSplitter* split_;int wanted_;bool placed_{};
public:
    MembersWidth(QSplitter* split,int wanted):QObject(split),split_(split),wanted_(wanted){split->installEventFilter(this);}
    bool eventFilter(QObject*,QEvent* event)override{
        if(!placed_&&event->type()==QEvent::Resize&&split_->width()>wanted_+split_->handleWidth()){
            placed_=true;split_->setSizes({split_->width()-split_->handleWidth()-wanted_,wanted_});}
        return false;
    }
};
constexpr qint64 FirstVisitNewWindowMs=24LL*3600*1000;  // a channel seen for the first time: the last day is new
constexpr int DocumentTargetProperty=QTextFormat::UserProperty+31,DocumentAuthorProperty=QTextFormat::UserProperty+32;
QLabel* text(const QString& value,QWidget* parent=nullptr){
    auto* p=new QLabel(value,parent);p->setTextFormat(Qt::PlainText);p->setWordWrap(false);return p;
}
// One line that ends with "…" when its place is too short for it, instead of being cut in the middle of a word; the
// whole of it is then told by resting the pointer on it.
class ElidedLine final:public QLabel{
public:
    explicit ElidedLine(QWidget* parent=nullptr):QLabel(parent){setTextFormat(Qt::PlainText);setWordWrap(false);}
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);const QRect place=contentsRect();
        style()->drawItemText(&p,place,int(Qt::AlignLeft|Qt::AlignVCenter|Qt::TextSingleLine),palette(),isEnabled(),fontMetrics().elidedText(text(),Qt::ElideRight,place.width()),foregroundRole());}
    bool event(QEvent* e)override{
        if(e->type()==QEvent::ToolTip){const bool cut=fontMetrics().horizontalAdvance(text())>contentsRect().width();
            if(cut)QToolTip::showText(static_cast<QHelpEvent*>(e)->globalPos(),"<qt>"+text().toHtmlEscaped()+"</qt>",this);else QToolTip::hideText();return true;}
        return QLabel::event(e);}
};
QVBoxLayout* vertical(QWidget* widget,int margin=0){
    auto* layout=new QVBoxLayout(widget);layout->setContentsMargins(margin,margin,margin,margin);layout->setSpacing(6);return layout;
}
QString stamp(const QDateTime& value){return localDateText(value.toSecsSinceEpoch());}
QString safeTip(const QString& value){return "<qt>"+value.left(1000).toHtmlEscaped().replace("\n","<br/>")+"</qt>";}
QString metadata(const social::Entry& entry){
    QStringList result;if(!entry.author.isEmpty())result<<entry.author;
    if(entry.createdUtc.isValid())result<<stamp(entry.createdUtc);
    if(!entry.category.isEmpty())result<<entry.category;return result.join(" · ");
}
void document(QTextBrowser* browser,const social::Entry& entry,bool local=false){
    const auto scroll=browser->verticalScrollBar()->value();browser->clear();auto cursor=browser->textCursor();
    const auto base=browser->font();QTextCharFormat normal;normal.setFont(base);normal.setForeground(QColor("#161616"));normal.setProperty(DocumentTargetProperty,entry.id);normal.setProperty(DocumentAuthorProperty,entry.authorId);
    if(!entry.title.isEmpty()){auto title=normal;auto titleFont=base;titleFont.setPixelSize(20);titleFont.setWeight(QFont::DemiBold);title.setFont(titleFont);
        cursor.insertText(entry.title+"\n",title);}
    auto info=normal;info.setForeground(QColor("#525252"));
    cursor.insertText(local?"Local draft · not published\n":metadata(entry)+"\n",info);
    if(!entry.reference.isEmpty())cursor.insertText("Ticket / Gold: "+entry.reference+"\n",info);
    cursor.insertText("\n",normal);if(entry.bbcode){social::bbcode::Document body;body.setDefaultFont(base);social::bbcode::render(body,entry.body,16000);cursor.insertFragment(QTextDocumentFragment(&body));}else cursor.insertText(entry.body,normal);cursor.insertText("\n",normal);
    for(const auto& reply:entry.replies){auto replyFormat=normal;replyFormat.setProperty(DocumentTargetProperty,reply.id);replyFormat.setProperty(DocumentAuthorProperty,reply.authorId);auto author=replyFormat;author.setFontWeight(QFont::DemiBold);
        cursor.insertText("\n"+reply.author+" · "+stamp(reply.createdUtc)+"\n",author);cursor.insertText(reply.body+"\n",replyFormat);}
    browser->verticalScrollBar()->setValue(scroll);
}

// The sections a user goes through, in the order of their numbers.
constexpr social::Section shownSections[]{social::Section::Chat,social::Section::Miners,social::Section::Links,social::Section::News};

}
SocialView::SocialView(QString path,social::Services services,QWidget* parent)
    :QWidget(parent),services_(std::move(services)),store_(std::move(path)){
    leaderboardWarmTimer_.setSingleShot(true);
    connect(&leaderboardWarmTimer_,&QTimer::timeout,this,&SocialView::warmLeaderboard);
    setObjectName("pgn-social-workspace");
    setStyleSheet(SocialLightStyle()+SocialChatContrastStyle()+SocialReadableStyle()+SocialConversationStyle()+SocialWorkspaceRefinement());
    auto* box=vertical(this);box->setSpacing(0);tabs_=new QTabWidget(this);tabs_->setProperty("socialSurface",true);tabs_->setObjectName("pgn-social-sections");
    for(int i=0;i<4;++i){
        auto& p=pages_[i];auto* page=new QWidget(tabPages(tabs_));if(i==0)page->setObjectName("pgn-social-chat-surface");if(i==3)page->setObjectName("pgn-social-leaderboard-surface");auto* layout=vertical(page,14);
        auto* tools=new QHBoxLayout;tools->setSpacing(8);
        if(i==0){channelTitle_=text("Conversation");channelTitle_->setProperty("heading",true);channelTitle_->setObjectName("pgn-social-global-channel");tools->addWidget(channelTitle_);
            channelDescription_=new ElidedLine;channelDescription_->setObjectName("pgn-social-channel-description");channelDescription_->setProperty("caption",true);channelDescription_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);tools->addWidget(channelDescription_,1);}
        if(i==3){
            p.filter=new SocialComboBox;p.filter->setObjectName("pgn-social-miner-window");p.filter->setAccessibleName("Miner observation window");
            p.filter->addItem("Total");for(const auto window:{social::Window::Day,social::Window::Week,social::Window::Month,social::Window::Hour})p.filter->addItem(social::windowLabel(window));p.filter->hide();
            p.filter->setToolTip("Confirmed activity on the current chain. Fixed UTC calendar intervals; weeks start Monday. Canonical block-header timestamps, not physical mining time.");
            auto* periods=new QWidget;periods->setObjectName("pgn-social-periods");p.filter->setParent(periods);p.filter->hide();auto* periodBox=new QHBoxLayout(periods);periodBox->setContentsMargins(3,3,3,3);periodBox->setSpacing(2);
            auto* group=new QButtonGroup(periods);group->setExclusive(true);
            const QStringList periodIds{"total","today","week","month","hour"};
            // Robert 20 Dec 2026: Total, This hour, Today, This week, This month (the hour comes second, not last).
            for(const int n:{0,4,1,2,3}){auto* button=new QPushButton(n?social::windowLabel(static_cast<social::Window>(n)):QString("Total"));button->setObjectName("pgn-social-period-"+periodIds[n]);button->setAccessibleName(button->text()+" leaderboard period");button->setCheckable(true);button->setChecked(!n);button->setMinimumHeight(32);button->setVisible(n<2);group->addButton(button,n);periodBox->addWidget(button);connect(button,&QPushButton::clicked,this,[this,n]{pages_[3].filter->setCurrentIndex(n);});}
            connect(p.filter,&QComboBox::currentIndexChanged,group,[group](int n){if(group->button(n))group->button(n)->setChecked(true);});tools->addWidget(periods);
            p.windowInfo=text({});p.windowInfo->setObjectName("pgn-social-miner-interval");p.windowInfo->setProperty("caption",true);
        }
        p.search=new QLineEdit;p.search->setMaxLength(160);p.search->setPlaceholderText(i==0?"Find in loaded messages":"Filter loaded "+QString(nouns[i]));
        p.search->setAccessibleName(QString("Filter loaded %1").arg(nouns[i]));p.search->setObjectName(QString("pgn-social-search-%1").arg(i));tools->addWidget(p.search,i==0?0:1);
        if(i==0){p.search->setFixedWidth(184);p.search->setPlaceholderText("Search messages");p.search->addAction(SocialIcon(SocialGlyph::Search,QColor("#9bb9bf")),QLineEdit::LeadingPosition);
            auto* members=new QPushButton("Members");members->setObjectName("pgn-social-toggle-members");members->setCheckable(true);members->setChecked(true);members->setIcon(SocialIcon(SocialGlyph::Members,QColor("#bdd5d8")));members->setIconSize({18,18});tools->addWidget(members);
            connect(members,&QPushButton::toggled,this,[this](bool shown){membersPane_->setVisible(shown);});}
        p.refresh=new QPushButton("Refresh");p.refresh->setObjectName(QString("pgn-social-refresh-%1").arg(i));if(i<3)dressRefreshButton(p.refresh);tools->addWidget(p.refresh);
        connect(p.refresh,&QPushButton::clicked,this,[this,i]{
            auto& page=pages_[i];page.asked=true;
            // A read already in flight can predate the click, including a background fetch.
            if(i==3&&(page.busy||!leaderboardWaiters_.at(page.filter->currentIndex()).isEmpty()))
                leaderboardRefreshPending_.at(page.filter->currentIndex())=true;
            read(i);
            if(i==3){rangesAsked_=true;refreshRankedRanges();}
        });
        // The first reading and the one asked for are shown on the button; the silent refresh is not (Alex, 20 Dec 2026).
        new LoadingOutline(p.refresh,[this,i]{auto& page=pages_[i];
            if(i==0&&!working_.isEmpty())return working_;
            // The chat before its first messages: while they are read, and while the node that will give them starts. A node
            // that no longer answers is told in words, in the page: nothing turns for it.
            if(i==0&&!page.loaded&&(page.busy||(nodeState_==NodeState::Starting&&!(identity_.valid()&&services_.read))))return QString("Loading messages")+QChar(0x2026);
            // The Top 100 read beside the interface: named when it was asked for or never shown yet, silent otherwise.
            if(i==3){if(!rangesBusy_)rangesAsked_=false;else if((rangesAsked_||!rangesRead_)&&rangeRows_&&!rangeRows_->isHidden())return QString("Reading best ranges")+QChar(0x2026);}
            if(!page.busy){page.asked=false;return QString{};}return page.asked||!page.loaded||page.leaderboardSaved?QString("Reading "+QString(i==3?"ranking":nouns[i])+QChar(0x2026)):QString{};});connect(p.search,&QLineEdit::textChanged,this,[this,i]{filter(i);});
        auto* browse=new QWidget;auto* browseBox=vertical(browse);
        if(i==3){browse->setObjectName("pgn-social-ranking-content");browseBox->setSpacing(0);
            auto* toolbar=new QWidget;toolbar->setObjectName("pgn-social-ranking-toolbar");auto* cap=vertical(toolbar,16);cap->setSpacing(12);
            auto* title=text("Leaderboard");title->setObjectName("pgn-social-ranking-title");auto* titleRow=new QHBoxLayout;titleRow->setSpacing(12);titleRow->addWidget(title);
            // Robert, 12 Dec 2026: the miners, or the best ranges, over the same periods.
            auto* mode=new QWidget;mode->setObjectName("pgn-social-ranking-mode");auto* modeBox=new QHBoxLayout(mode);modeBox->setContentsMargins(3,3,3,3);modeBox->setSpacing(2);auto* modes=new QButtonGroup(mode);modes->setExclusive(true);
            for(const bool ranges:{false,true}){auto* button=new QPushButton(ranges?"Top 100 ranges":"Miners");button->setObjectName(ranges?"pgn-social-mode-ranges":"pgn-social-mode-miners");button->setCheckable(true);button->setChecked(!ranges);button->setMinimumHeight(32);
                modes->addButton(button);modeBox->addWidget(button);connect(button,&QPushButton::clicked,this,[this,ranges]{showRankedRanges(ranges);});}
            titleRow->addWidget(mode);titleRow->addStretch();titleRow->addWidget(p.windowInfo);cap->addLayout(titleRow);
            p.search->setPlaceholderText("Search loaded miners");p.search->setMaximumWidth(330);p.search->setMinimumWidth(230);tools->setStretchFactor(p.search,0);tools->insertStretch(1,1);p.refresh->setMinimumHeight(32);
            p.search->addAction(SocialIcon(SocialGlyph::Search,SocialDark::color(SocialDark::TextMuted)),QLineEdit::LeadingPosition);p.refresh->setIcon(SocialIcon(SocialGlyph::Refresh,QColor("#f1fbf7")));p.refresh->setIconSize({17,17});
            p.refresh->setText({});p.refresh->setToolTip("Refresh leaderboard");p.refresh->setAccessibleName("Refresh leaderboard");
            p.refresh->setFixedSize(36,36);p.refresh->setStyleSheet("QPushButton{padding:0;}QPushButton:focus{padding:0;}");
            auto* me=new QPushButton("Me");me->setObjectName("pgn-social-me");me->setAccessibleName("Go to my miner");
            me->setToolTip("Go to my miner");me->setFixedSize(36,36);me->setStyleSheet(p.refresh->styleSheet());tools->addWidget(me);
            connect(me,&QPushButton::clicked,this,&SocialView::jumpToOwnLeaderboardRow);
            cap->addLayout(tools);browseBox->addWidget(toolbar);
        }else browseBox->addLayout(tools);
        if(i==0){
            meritInterval_=text({});
            meritInterval_->setObjectName("pgn-social-merit-interval");
            meritInterval_->setProperty("caption",true);
            meritInterval_->setWordWrap(true);
            meritInterval_->hide();
            browseBox->addWidget(meritInterval_);
            meritPage_=new SocialMeritPage([this](int thread){openMeritThread(thread);},browse);
            meritPage_->openBlock=[this](const QString& block){if(careerBlock_)careerBlock_(block);};
            meritPage_->hide();
            browseBox->addWidget(meritPage_,4);
        }
        p.dataSlot=i==3?new LeaderboardStack:new QStackedWidget;p.dataSlot->setObjectName(QString("pgn-social-data-slot-%1").arg(i));
        if(i==3){
            auto* table=new LeaderboardTable;p.ranking=table;p.ranking->setObjectName("pgn-social-miners");new EmptyHint(p.ranking,"Nobody has a validated ticket in this period yet.\nTotal shows every miner since the beginning.");
            table->onProfileAction=[this](QString action,QString id){profileAction(action,id);};
            table->onExpanded=[this](QString id){if(id!=careerOf_){careerOf_=std::move(id);career_.reset();sheetDrawn_.clear();sheetDialog_=false;compareWith({});}readCareer();presentSheet();followSheet();};
            table->onSheetMoved=[this]{followSheet();};
            auto* header=new LeaderboardHeader(p.ranking);p.ranking->setHorizontalHeader(header);
            p.ranking->setHorizontalHeaderLabels({"Miner","Validated positions","Ranges reported","Tickets validated","Audits validated","Last activity · block","Quadrigantium","Gold","Silver","Bronze","Rust","Largest recorded gap"});
            header->setSectionResizeMode(0,QHeaderView::Stretch);const int widths[]{0,158,116,116,112,152};for(int col=1;col<6;++col){header->setSectionResizeMode(col,QHeaderView::Fixed);header->resizeSection(col,widths[col]);}
            p.ranking->setAccessibleName("Leaderboard of authenticated network activity. Rank among loaded rows for the selected sort.");
            p.ranking->setStyleSheet(SocialLeaderboardTableStyle());
            // Presentation only: the current authenticated snapshot supplies no
            // exhaustive per-operator tier totals. Never infer zero/medals.
            const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
            for(int col=6;col<11;++col){auto* item=p.ranking->horizontalHeaderItem(col);item->setIcon(col==6?quadrigantiumRosetteIcon():gapRosetteIcon(tiers[col-7],false));item->setData(Qt::AccessibleTextRole,item->text());item->setToolTip(col==6?QString::fromUtf8("Quadrigantium — merit 40"):gapRosetteDescription(tiers[col-7],false));item->setData(Qt::AccessibleTextRole,item->toolTip());item->setData(Qt::AccessibleDescriptionRole,item->toolTip()+" · Recorded discoveries from validated reports; not coin payments. Q is independent of G/S/B/R.");header->setSectionResizeMode(col,QHeaderView::Fixed);header->resizeSection(col,LeaderboardAwardWidth);item->setSizeHint(QSize(LeaderboardAwardWidth,LeaderboardHeaderHeight));}
            for(int n=0;n<5;++n)header->moveSection(header->visualIndex(6+n),1+n);
            header->moveSection(header->visualIndex(11),7);
            p.ranking->horizontalHeaderItem(11)->setToolTip("Largest unique gap first disclosed in the selected UTC period by this miner, among currently qualified reports. Canonical publication header time; not physical discovery time or coin payments.");
            table->relayout();header->setSortIndicator(sortColumn_,Qt::DescendingOrder);header->onSort=[this](int col){if(leaderboardAwardColumn(col))return;sortDescending_=sortColumn_==col?!sortDescending_:col!=0;sortColumn_=col;renderMiners();};
            p.ranking->verticalHeader()->hide();p.ranking->setEditTriggers(QAbstractItemView::NoEditTriggers);p.ranking->setSelectionBehavior(QAbstractItemView::SelectRows);
            p.ranking->setSelectionMode(QAbstractItemView::SingleSelection);p.ranking->setWordWrap(false);
            p.dataSlot->addWidget(p.ranking);
             connect(p.filter,&QComboBox::currentIndexChanged,this,[this](int index){selectLeaderboardWindow(index);});
        }else{
        p.list=i==0?new SocialChatList:new QListWidget;p.list->setWordWrap(true);p.list->setMouseTracking(true);p.list->viewport()->setAttribute(Qt::WA_Hover,true);p.list->setObjectName(QString("pgn-social-list-%1").arg(i));p.list->setAccessibleName(i==0?"Global message chronology":i==1?"Publication feed":"Forum topics");
            if(i==0)static_cast<SocialChatList*>(p.list)->setMessageDelegate(new SocialMessageDelegate(p.list));else p.list->setItemDelegate(new SocialEntryDelegate(i,p.list));
            if(i==0)p.list->installEventFilter(this);if(i==2){p.list->viewport()->installEventFilter(this);p.list->setCursor(Qt::PointingHandCursor);}
            p.list->setSelectionMode(QAbstractItemView::SingleSelection);p.dataSlot->addWidget(p.list);
            if(i>0){connect(p.list,&QListWidget::itemActivated,this,[this,i]{openRead(i);});connect(p.list,&QListWidget::itemClicked,this,[this,i]{openRead(i);});}
        }
        auto* emptyPane=new QWidget;emptyPane->setObjectName(QString("pgn-social-empty-pane-%1").arg(i));auto* emptyBox=vertical(emptyPane,12);p.empty=text({});p.empty->setWordWrap(true);p.empty->setAlignment(Qt::AlignLeft|Qt::AlignTop);
        p.empty->setObjectName(QString("pgn-social-empty-%1").arg(i));emptyBox->addWidget(p.empty);emptyBox->addStretch();p.dataSlot->addWidget(emptyPane);
        p.dataSlot->setCurrentIndex(1);
        if(i==2){auto* headers=new QHBoxLayout;headers->setContentsMargins(24,4,12,4);headers->setSpacing(0);headers->addWidget(text("Topic"),1);for(const auto& spec:QList<QPair<QString,int>>{{"Participants",140},{"Replies",88},{"Activity",140},{"State",100}}){auto* label=text(spec.first);label->setFixedWidth(spec.second);headers->addWidget(label);}browseBox->addLayout(headers);}
        auto* rowsBox=browseBox;
        if(i==3){rankingRows_=new QWidget;rowsBox=vertical(rankingRows_);rowsBox->setSpacing(0);browseBox->addWidget(rankingRows_,1);
            rangeRows_=new QWidget;auto* rangeBox=vertical(rangeRows_);rangeBox->setSpacing(8);ranges_=new RankedRangesTable;ranges_->setStyleSheet(SocialLeaderboardTableStyle());ranges_->minersShowGap=[this]{return pages_[3].ranking&&!pages_[3].ranking->isColumnHidden(11);};rangeBox->addWidget(ranges_,1);
            rangesNote_=text({});rangesNote_->setObjectName("pgn-social-record-ranges-note");rangesNote_->setProperty("caption",true);rangesNote_->setAlignment(Qt::AlignCenter);rangeBox->addWidget(rangesNote_);rangeRows_->hide();browseBox->addWidget(rangeRows_,1);}
        rowsBox->addWidget(p.dataSlot,1);
        auto* pager=new QHBoxLayout;p.count=text({});p.count->setObjectName(QString("pgn-social-loaded-%1").arg(i));pager->addWidget(p.count,1);
        if(i==0){auto* chat=static_cast<SocialChatList*>(p.list);
            // The "new messages" pill floats over the conversation; reaching the latest message clears the NEW line.
            connect(chat->newMessagesPill(),&QPushButton::clicked,chat,[this,chat]{if(pages_[0].away){rejoinLatest();return;}chat->jumpToLatest();read(0);});
            chat->linkActivated=[this](QString url){confirmLink(url);};
            chat->reactionClicked=[this](QString id,QString emoji){toggleReaction(id,emoji);};
            // The actions on the message under the pointer: answer, correct one's own where it is, or its whole menu.
            chat->toolActivated=[this,chat](QString id,SocialMessageDelegate::Tool tool,QPoint at){
                if(id.isEmpty())return;
                if(tool==SocialMessageDelegate::ToolReact)pickReaction(id,chat->toolRectOf(id,tool));
                else if(tool==SocialMessageDelegate::ToolReply)replyToMessage(id);
                else if(tool==SocialMessageDelegate::ToolEdit){for(const auto& entry:std::as_const(pages_[0].entries))if(entry.id==id&&entry.authorId==identity_.subject){editMessage(id,entry.body,currentChannel());break;}}
                else if(tool==SocialMessageDelegate::ToolMore){if(auto* item=chat->itemAt(at))chat->setCurrentItem(item);contextMenu(0,at);}};
            // A message found by search, clicked or chosen with Enter, is shown in its conversation (Alex, 18 Dec 2026).
            chat->foundActivated=[this,chat](QString id){chat->showInContext(true);filter(0);chat->doItemsLayout();if(chat->showMessage(id))chat->flash(id);};
            connect(chat,&QListWidget::itemActivated,this,[chat](QListWidgetItem* item){if(chat->searching()&&item&&chat->foundActivated)chat->foundActivated(item->data(Qt::UserRole).toString());});
            // Enter in the search box goes back from the conversation to the results.
            // Out of a conversation, Enter searches the whole history kept on this computer (typing only filters the screen).
            connect(p.search,&QLineEdit::returnPressed,this,[this,chat]{if(chat->inContext()){chat->showInContext(false);filter(0);}else searchHistory();});
            p.search->setToolTip("Type to find among the messages on screen.\nPress Enter to search the whole history of this channel kept on this computer.");
            chat->unseenChanged=[this](bool unseen){if(unseen||firstNewId_.isEmpty())return;firstNewId_.clear();QTimer::singleShot(0,this,[this]{renderChat();});};}
        p.more=new QPushButton(i==0?"Older messages":i==1?"Older publications":i==2?"More topics":"Load more");p.more->setObjectName(QString("pgn-social-more-%1").arg(i));pager->addWidget(p.more);rowsBox->addLayout(pager);
        p.more->setVisible(i==0);connect(p.more,&QPushButton::clicked,this,[this,i]{read(i,true);});
        // Far back in a long conversation: the page that comes after what is shown.
        if(i==0){p.newer=new QPushButton("Newer messages");p.newer->setObjectName("pgn-social-newer-0");p.newer->hide();pager->addWidget(p.newer);connect(p.newer,&QPushButton::clicked,this,[this]{readNewer();});}
        // As in Discord: reaching the top of the conversation reads the page before it, without a click (Alex, 23 Dec
        // 2026). Only a movement of the reader counts (wheel, keys, the handle), never a position set by the program,
        // and the button stays for a conversation too short to scroll.
        if(i==0)if(auto* bar=p.list->verticalScrollBar())connect(bar,&QAbstractSlider::actionTriggered,this,[this,bar]{
            if(meritThread_>=0)return;
            if(bar->sliderPosition()<=bar->minimum()+120&&pages_[0].more->isEnabled())read(0,true);
            // And coming down again from far back reads the page after it.
            else if(pages_[0].away&&bar->sliderPosition()>=bar->maximum()-120)readNewer();});
        if(i==0){
            layout->setContentsMargins(0,0,0,0);auto* columns=new QHBoxLayout;columns->setSpacing(0);
            auto* rail=new QFrame;rail->setObjectName("pgn-social-channels-pane");rail->setFixedWidth(220);auto* railBox=vertical(rail,14);railBox->setSpacing(12);
            auto* heading=text("Network");heading->setProperty("heading",true);railBox->addWidget(heading);auto* caption=text("Text channels");caption->setProperty("caption",true);railBox->addWidget(caption);
            channels_=new QListWidget;channels_->setObjectName("pgn-social-chat-channels");channels_->setItemDelegate(new SocialChannelDelegate(channels_));channels_->setMouseTracking(true);channels_->setAccessibleName("Text channels from the authenticated service");railBox->addWidget(channels_,1);
            meritExpanded_=QSettings().value("social/meritRecordsExpanded",true).toBool();
            connect(channels_,&QListWidget::itemActivated,this,[this]{selectChannel();});
            connect(channels_,&QListWidget::itemClicked,this,[this](QListWidgetItem* item){
                if(item->data(ChannelRecordFoldRole).isValid()){
                    const auto point=channels_->viewport()->mapFromGlobal(QCursor::pos());
                    const auto rect=channels_->visualItemRect(item);
                    const int heading=SocialChannelDelegate::categoryHeight(channels_->model()->index(channels_->row(item),0));
                    if(point.x()<rect.left()+29&&point.y()>=rect.top()+heading){
                        expandMerit(!meritExpanded_);
                        return;
                    }
                }
                selectChannel();
            });
            for(const bool expand:{false,true}){
                auto* key=new QShortcut(QKeySequence(expand?Qt::Key_Right:Qt::Key_Left),channels_);
                key->setContext(Qt::WidgetShortcut);
                connect(key,&QShortcut::activated,this,[this,expand]{
                    const auto* item=channels_->currentItem();
                    if(item&&(item->data(ChannelRecordFoldRole).isValid()||item->data(ChannelRecordWindowRole).isValid()))
                        expandMerit(expand);
                });
            }
            auto* access=new QPushButton("Chat settings");access->setToolTip("Roles, members, channels, bans and the log of what was decided");access->setObjectName("pgn-social-open-access");railBox->addWidget(access);connect(access,&QPushButton::clicked,this,[this]{openAccess();});columns->addWidget(rail);
            channels_->setContextMenuPolicy(Qt::CustomContextMenu);connect(channels_,&QListWidget::customContextMenuRequested,this,[this](QPoint pos){channelMenu(pos);});
            auto* conversation=new QWidget;conversation->setObjectName("pgn-social-conversation");auto* cb=vertical(conversation,14);cb->setSpacing(12);
            chatComposer_=makeComposer(i);
            cb->addWidget(browse,1);cb->addWidget(chatComposer_);
            auto* side=new QFrame;side->setObjectName("pgn-social-members-pane");side->setMinimumWidth(MembersMinimumWidth);side->setMaximumWidth(MembersMaximumWidth);membersPane_=side;auto* mb=vertical(side,14);memberCount_=text("Participants unavailable");memberCount_->setProperty("caption",true);mb->addWidget(memberCount_);
            members_=new QListWidget;members_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);members_->setTextElideMode(Qt::ElideRight);members_->setObjectName("pgn-social-chat-members");members_->setItemDelegate(new SocialMemberDelegate(members_));members_->setAccessibleName("Authenticated channel participants and reported presence");mb->addWidget(members_,1);
            connect(members_,&QListWidget::itemActivated,this,[this]{if(members_->currentItem())openAccess(members_->currentItem()->data(Qt::UserRole).toString());});
            members_->setContextMenuPolicy(Qt::CustomContextMenu);connect(members_,&QListWidget::customContextMenuRequested,this,[this](QPoint pos){auto* item=members_->itemAt(pos);if(!item)item=members_->currentItem();if(!item||item->data(Qt::UserRole).toString().isEmpty())return;const auto id=item->data(Qt::UserRole).toString();auto* menu=SocialMenu(this);menu->setProperty("socialSurface",true);SocialFaces::shared().watch(menu);if(!item->data(MemberSelfRole).toBool()){const auto name=item->text().section('\n',0,0);auto* mention=menu->addAction(SocialFaceIcon(id,name),"Mention");connect(mention,&QAction::triggered,this,[this,name]{auto* editor=pages_[0].draft;if(!editor->isEnabled())return;editor->insertPlainText("@"+name+" ");editor->setFocus(Qt::OtherFocusReason);});}auto* copy=menu->addAction("Copy full identity");connect(copy,&QAction::triggered,this,[id]{QApplication::clipboard()->setText(id);});menu->addSeparator();memberActions(menu,id,item->text().section('\n',0,0));connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);menu->popup(members_->viewport()->mapToGlobal(pos.x()<0?QPoint(20,20):pos));});
            // The members column can be widened to read full names, like the other split panes (Alex, 18 Dec 2026);
            // it opens at a fixed width, never fitted to the longest name, and a width set by hand is kept.
            auto* split=new QSplitter(Qt::Horizontal);split->setObjectName("pgn-social-members-split");split->setChildrenCollapsible(false);split->setHandleWidth(6);
            split->addWidget(conversation);split->addWidget(side);split->setStretchFactor(0,1);split->setStretchFactor(1,0);
            const int sideWidth=std::clamp(QSettings().value("social/membersWidth",MembersDefaultWidth).toInt(),MembersMinimumWidth,MembersMaximumWidth);
            split->setSizes({1000,sideWidth});new MembersWidth(split,sideWidth);
            connect(split,&QSplitter::splitterMoved,this,[side]{QSettings().setValue("social/membersWidth",side->width());});
            columns->addWidget(split,1);layout->addLayout(columns,1);
        }
        else if(i==3){layout->setContentsMargins(24,20,24,20);layout->addWidget(browse,1);
            // This page carries its own rules: a parent stylesheet cannot override them.
            page->setStyleSheet(SocialLeaderboardPageStyle()+SocialWorkspaceRefinement());
        }
        else{
            auto* create=new QPushButton(i==1?"New publication":"New topic");create->setObjectName(QString("pgn-social-new-%1").arg(i));tools->addWidget(create);
            connect(create,&QPushButton::clicked,this,[this,i]{openComposer(i);});
            p.journey=new QStackedWidget;p.journey->setObjectName(QString("pgn-social-journey-%1").arg(i));
            if(i==2){auto* overview=new QWidget;auto* columns=new QHBoxLayout(overview);columns->setContentsMargins(0,0,0,0);columns->setSpacing(12);auto* categories=new QWidget;categories->setFixedWidth(164);auto* cb=vertical(categories);auto* heading=text("Categories");heading->setProperty("heading",true);cb->addWidget(heading);forumCategories_=new QListWidget;forumCategories_->setObjectName("pgn-social-forum-categories");forumCategories_->setAccessibleName("Forum categories");forumCategories_->addItems(social::categories());forumCategories_->setCurrentRow(0);forumCategories_->setStyleSheet("QListWidget{background:#09262d;color:#c9eee7;border:0;}QListWidget::item:selected{background:#16434a;color:#ffffff;}");cb->addWidget(forumCategories_,1);connect(forumCategories_,&QListWidget::currentRowChanged,this,[this]{filter(2);});columns->addWidget(categories);columns->addWidget(browse,1);p.journey->addWidget(overview);}else p.journey->addWidget(browse);
            auto* reading=new QWidget;auto* rb=vertical(reading);auto* readActions=new QHBoxLayout;
            auto* backButton=new QPushButton(i==1?"← Publications":"← Topics");backButton->setObjectName(QString("pgn-social-back-read-%1").arg(i));readActions->addWidget(backButton);readActions->addStretch();
            connect(backButton,&QPushButton::clicked,this,[this,i]{back(i);});
            rb->addLayout(readActions);
            if(i==2){p.threadTitle=text({});p.threadTitle->setProperty("heading",true);p.threadTitle->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);p.threadTitle->setObjectName("pgn-social-forum-title");rb->addWidget(p.threadTitle);p.thread=new ForumThread;rb->addWidget(p.thread,1);
                p.thread->onReply=[this](QString post){replyToPost(post);};p.thread->onQuote=[this](QString post,QString quote){replyToPost(post,quote);};p.thread->onMenu=[this](QString post,QPoint pos){contextMenu(2,pos,true,post);};
                p.thread->onReact=[this](QString post,QString reaction){reactToPost(post,reaction);};p.thread->reactionUnavailable=[this](QString post,QString reaction){const auto r=postRequest(post,social::AccessAction::ReactContent,reaction);return social::unavailable(access_?&*access_:nullptr,r,bool(services_.manage));};
                p.thread->setContextMenuPolicy(Qt::CustomContextMenu);connect(p.thread,&QListWidget::customContextMenuRequested,this,[this](QPoint pos){contextMenu(2,pos,true);});auto* footer=new QHBoxLayout;p.threadState=text({});p.threadState->setObjectName("pgn-social-forum-thread-state");footer->addWidget(p.threadState,1);p.moreReplies=new QPushButton("More replies");p.moreReplies->setObjectName("pgn-social-more-replies");footer->addWidget(p.moreReplies);connect(p.moreReplies,&QPushButton::clicked,this,[this]{readThread();});rb->addLayout(footer);
            }else{p.detail=new QTextBrowser;p.detail->setDocument(new social::bbcode::Document(p.detail));p.detail->document()->setDocumentMargin(24);p.detail->setOpenLinks(false);p.detail->setOpenExternalLinks(false);p.detail->setObjectName(QString("pgn-social-detail-%1").arg(i));rb->addWidget(p.detail,1);p.detail->setContextMenuPolicy(Qt::CustomContextMenu);connect(p.detail,&QTextBrowser::customContextMenuRequested,this,[this,i](QPoint pos){contextMenu(i,pos,true);});}
            if(i==2){auto* replyActions=new QHBoxLayout;p.reply=new QPushButton("Reply");p.reply->setObjectName("pgn-social-reply-topic");replyActions->addStretch();replyActions->addWidget(p.reply);rb->addLayout(replyActions);connect(p.reply,&QPushButton::clicked,this,[this]{openComposer(2,true);});}
            p.journey->addWidget(reading);p.journey->addWidget(makeComposer(i));
            if(i==1||i==2){auto* previewPane=new QWidget;auto* pv=vertical(previewPane);auto* bar=new QHBoxLayout;
                auto* returnDraft=new QPushButton("← Edit draft");returnDraft->setObjectName("pgn-social-back-preview");bar->addWidget(returnDraft);bar->addWidget(text("Preview · local draft"),1);pv->addLayout(bar);
                returnDraft->setObjectName(i==1?"pgn-social-back-preview":"pgn-social-forum-back-preview");p.preview=new QTextBrowser;p.preview->setDocument(new social::bbcode::Document(p.preview));p.preview->document()->setDocumentMargin(24);p.preview->setOpenLinks(false);p.preview->setOpenExternalLinks(false);p.preview->setObjectName(i==1?"pgn-social-publication-preview":"pgn-social-forum-preview");pv->addWidget(p.preview,1);
                connect(returnDraft,&QPushButton::clicked,this,[this,i]{pages_[i].journey->setCurrentIndex(2);pages_[i].draft->setFocus();});p.journey->addWidget(previewPane);}
            layout->addWidget(p.journey,1);
        }
        tabs_->addTab(page,names[i]);
        QWidget* target=i==3?static_cast<QWidget*>(p.ranking):static_cast<QWidget*>(p.list);target->setContextMenuPolicy(Qt::CustomContextMenu);connect(target,&QWidget::customContextMenuRequested,this,[this,i](QPoint pos){contextMenu(i,pos);});
        if(i==3){QWidget::setTabOrder(p.refresh,p.ranking->horizontalHeader());QWidget::setTabOrder(p.ranking->horizontalHeader(),p.ranking);}
    }
    links_=new SocialLinksWidget(tabs_);tabs_->addTab(links_,"Links");
    news_=new SocialNewsWidget(store_,services_,tabs_);tabs_->addTab(news_,"News");
    auto* nav=HorizonCoinNavigation(tabs_,{{"01 CHAT","GLOBAL CHANNEL",TabIcon::Chat},{"02 PUBLICATIONS","IDEAS + UPDATES"},{"03 FORUM","TOPICS + REPLIES"},{"04 MINERS","VERIFIED ACTIVITY",TabIcon::Leaderboard},{"03 LINKS","OFFICIAL PAGES + PROJECTS",TabIcon::Links},{"04 NEWS","HOME ANNOUNCEMENTS",TabIcon::News}},this);
    // Retain legacy pages/drafts, remove them from every user navigation route.
    tabs_->setTabVisible(1,false);tabs_->setTabVisible(2,false);tabs_->setTabText(3,"Leaderboard");
    for(const int legacy:{1,2}){tabs_->widget(legacy)->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);tabs_->widget(legacy)->setMinimumSize(0,0);}
    constexpr int newsPage=static_cast<int>(social::Section::News);
    tabs_->setTabVisible(newsPage,false);
    if(auto* group=nav->findChild<QButtonGroup*>()){
        group->button(1)->hide();group->button(2)->hide();
        group->button(3)->setText("02 LEADERBOARD\nVERIFIED ACTIVITY");
        auto* button=group->button(newsPage);button->setObjectName("pgn-social-open-news");button->hide();
        news_->openSection=links_->openSection=[this](int number){if(number>=1&&number<=int(std::size(shownSections)))selectSection(shownSections[number-1]);};
        news_->accessChanged=[this,button]{
            const bool allowed=news_->canSee();
            if(!allowed&&tabs_->currentIndex()==newsPage)tabs_->setCurrentIndex(0);
            tabs_->setTabVisible(newsPage,allowed);button->setVisible(allowed);
        };
    }
    box->addWidget(nav);
    auto* context=contextBar_=new QWidget;context->setProperty("socialSurface",true);context->setProperty("socialChrome",true);context->setFixedHeight(30);auto* contextBox=new QHBoxLayout(context);contextBox->setContentsMargins(14,2,14,2);contextBox->setSpacing(12);
    auto* accountBlock=new QWidget(context);
    auto* accountBox=new QHBoxLayout(accountBlock);
    accountBox->setContentsMargins(0,0,0,0);
    accountBox->setSpacing(6);
    accountFace_=new SocialFaceBadge(20,accountBlock);
    accountFace_->hide();
    accountBox->addWidget(accountFace_);
    account_=text({});account_->setObjectName("pgn-social-account");account_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);accountBox->addWidget(account_,1);
    contextBox->addWidget(accountBlock,1);
    account_->setFocusPolicy(Qt::StrongFocus);account_->setAccessibleDescription("Public Social identity; Shift+F10 opens identity and name-link actions.");account_->setContextMenuPolicy(Qt::CustomContextMenu);connect(account_,&QLabel::customContextMenuRequested,this,[this](QPoint pos){if(identity_.subject.isEmpty())return;auto* menu=SocialMenu(this);auto* copy=menu->addAction("Copy full identity");connect(copy,&QAction::triggered,this,[this]{QApplication::clipboard()->setText(identity_.subject);});auto* link=menu->addAction("Link / withdraw public mining name...");link->setEnabled(bool(services_.publicNameLink));connect(link,&QAction::triggered,this,[this]{if(services_.publicNameLink)services_.publicNameLink(identity_,{});});connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);menu->popup(account_->mapToGlobal(pos));});
    // The conversation and the members column are drawn again when a profile picture arrives or changes.
        if(members_)SocialFaces::shared().watch(members_->viewport());
    for(const auto& page:pages_){
        if(page.list)SocialFaces::shared().watch(page.list->viewport());
        if(page.ranking)SocialFaces::shared().watch(page.ranking->viewport());
    }
    network_=text({});network_->setObjectName("pgn-social-network");network_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);contextBox->addWidget(network_,1);box->addWidget(context);
    // The Tab key reaches the sections and the account before the pages, which are made first.
    QWidget* last=tabs_->previousInFocusChain();while(last!=tabs_&&!(last->focusPolicy()&Qt::TabFocus))last=last->previousInFocusChain();
    for(auto* button:nav->findChildren<QPushButton*>()){setTabOrder(last,button);last=button;}
    setTabOrder(last,account_);
    status_=text({});status_->setProperty("socialSurface",true);status_->setProperty("socialChrome",true);status_->setObjectName("pgn-social-status");status_->setFixedHeight(22);status_->setContentsMargins(0,0,0,0);status_->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);status_->setMinimumWidth(180);status_->setMaximumWidth(540);contextBox->insertWidget(1,status_);box->addWidget(tabs_,1);
    tabs_->setFocusPolicy(Qt::NoFocus);tabs_->tabBar()->setFocusPolicy(Qt::NoFocus);
    auto* periodClock=new QTimer(this);
    periodClock->setInterval(1000);
    connect(periodClock,&QTimer::timeout,this,[this]{
        refreshExpiredLeaderboardWindow();
        const auto now=QDateTime::currentSecsSinceEpoch();
        if(meritPeriods_[2].start!=social::leaderboardWindowStart(social::Window::Day,now))refreshMeritRecords();
        if(meritThread_>=0&&meritInterval_->isVisible())meritInterval_->setText(meritPage_->interval(meritThread_));
    });
    periodClock->start();
    leaderboardNamesTimer_.setInterval(5000);
    connect(&leaderboardNamesTimer_,&QTimer::timeout,this,&SocialView::refreshLeaderboardNames);
    connect(tabs_,&QTabWidget::currentChanged,this,[this](int i){
        updateStatus();
        const bool drawn=tabs_->widget(i)==news_||tabs_->widget(i)==links_;
        contextBar_->setVisible(!drawn); // a page fills the tab; News draws its own bar, with the role and the clock.
        for(const int other:{0,3})tabs_->widget(other)->setSizePolicy(drawn?QSizePolicy::Ignored:QSizePolicy::Preferred,QSizePolicy::Preferred);
        if(tabs_->widget(i)==news_){news_->refreshFromService();news_->focusEditor();return;}
        if(i<0||i>=int(pages_.size()))return;
        if(!pages_[i].loaded || (i==3 && pages_[i].leaderboardSaved))read(i);
    });
    for(int i=0;i<int(std::size(shownSections));++i){auto* shortcut=new QShortcut(QKeySequence(QString("Alt+%1").arg(i+1)),this);shortcut->setContext(Qt::WidgetWithChildrenShortcut);connect(shortcut,&QShortcut::activated,this,[this,i]{selectSection(shownSections[i]);});}
    auto* save=new QShortcut(QKeySequence::Save,this);save->setContext(Qt::WidgetWithChildrenShortcut);connect(save,&QShortcut::activated,this,[this]{saveDrafts();});
    auto* toggleMembers=new QShortcut(QKeySequence("Ctrl+U"),this);toggleMembers->setContext(Qt::WidgetWithChildrenShortcut);connect(toggleMembers,&QShortcut::activated,this,[this]{if(tabs_->currentIndex()==0)findChild<QPushButton*>("pgn-social-toggle-members")->toggle();});
    for(const auto sequence:{QKeySequence("Shift+F10"),QKeySequence(Qt::Key_Menu)}){auto* menu=new QShortcut(sequence,this);menu->setObjectName("pgn-social-keyboard-context");menu->setContext(Qt::WidgetWithChildrenShortcut);connect(menu,&QShortcut::activated,this,[this]{
        const auto* focused=QApplication::focusWidget();if(tabs_->currentIndex()==0&&(focused==channels_||focused==members_)){auto* list=focused==channels_?channels_:members_;QMetaObject::invokeMethod(list,"customContextMenuRequested",Qt::DirectConnection,Q_ARG(QPoint,QPoint(-1,-1)));return;}
        const int i=tabs_->currentIndex();if(i<0||i>=int(pages_.size()))return;QString post;if(i==2&&pages_[i].journey->currentIndex()==1)for(auto* widget=QApplication::focusWidget();widget&&widget!=this;widget=widget->parentWidget())if(widget->property("forumPostId").isValid()){post=widget->property("forumPostId").toString();break;}contextMenu(i,{-1,-1},i>0&&i<3&&pages_[i].journey->currentIndex()==1,post);});}
    for(const bool backwards:{false,true}){auto* jump=new QShortcut(QKeySequence(backwards?"Shift+F6":"F6"),this);jump->setContext(Qt::WidgetWithChildrenShortcut);connect(jump,&QShortcut::activated,this,[this,backwards]{
        if(tabs_->currentIndex()!=0)return;QVector<QWidget*> zones{channels_,pages_[0].list};if(membersPane_->isVisible())zones<<members_;zones<<pages_[0].draft;
        int current=-1;for(int i=0;i<zones.size();++i)if(zones[i]->hasFocus()||zones[i]->isAncestorOf(QApplication::focusWidget()))current=i;
        zones[(current+(backwards?zones.size()-1:1)+zones.size())%zones.size()]->setFocus();});}
    auto* escape=new QShortcut(QKeySequence(Qt::Key_Escape),this);escape->setContext(Qt::WidgetWithChildrenShortcut);connect(escape,&QShortcut::activated,this,[this]{if(tabs_->currentIndex()==0&&!chatEditId_.isEmpty()){endEdit();return;}
        if(tabs_->currentIndex()==0&&!chatReplyId_.isEmpty()){replyToMessage({});return;}   // Escape leaves the answer being written, as in Discord
        back(tabs_->currentIndex());});
    autosave_.setSingleShot(true);autosave_.setInterval(500);connect(&autosave_,&QTimer::timeout,this,[this]{saveDraftsAside();});
    updateAccess();for(int i=0;i<3;++i)loadEditor(i);
}
QWidget* SocialView::makeComposer(int i){
    auto& p=pages_[i];auto* compose=new QWidget;compose->setObjectName(QString("pgn-social-composer-%1").arg(i));auto* box=vertical(compose);QHBoxLayout* chatTools=nullptr;if(i==0){box->setContentsMargins(12,7,12,6);box->setSpacing(4);
        // Shown while the next message answers another one.
        replyBar_=new QWidget;replyBar_->setObjectName("pgn-social-reply-bar");replyBar_->setAttribute(Qt::WA_StyledBackground);auto* row=new QHBoxLayout(replyBar_);row->setContentsMargins(9,3,4,3);row->setSpacing(6);
        replyFace_=new SocialFaceBadge(20,replyBar_);row->addWidget(replyFace_);replyLabel_=new QLabel;replyLabel_->setObjectName("pgn-social-reply-target");replyLabel_->setTextFormat(Qt::PlainText);replyLabel_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);row->addWidget(replyLabel_,1);
        auto* cancel=new QPushButton(QString::fromUtf8("\u2715"));cancel->setObjectName("pgn-social-reply-cancel");cancel->setAccessibleName("Cancel reply");cancel->setToolTip("Cancel reply");cancel->setFixedSize(22,22);cancel->setCursor(Qt::PointingHandCursor);row->addWidget(cancel);
        connect(cancel,&QPushButton::clicked,this,[this]{replyToMessage({});});replyBar_->hide();box->addWidget(replyBar_);
        // A link of a listed site in the message being written: one line says that its preview will be added when the
        // message is sent. Words only: nothing is asked of the site before. The cross sends the link without a preview.
        linkBar_=new QWidget;linkBar_->setObjectName("pgn-social-link-bar");linkBar_->setAttribute(Qt::WA_StyledBackground);auto* line=new QHBoxLayout(linkBar_);line->setContentsMargins(9,3,4,3);line->setSpacing(6);
        linkLabel_=new QLabel;linkLabel_->setObjectName("pgn-social-link-text");linkLabel_->setTextFormat(Qt::PlainText);linkLabel_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);line->addWidget(linkLabel_,1);
        auto* drop=new QPushButton(QString::fromUtf8("\u2715"));drop->setObjectName("pgn-social-link-drop");drop->setAccessibleName("Send without preview");drop->setToolTip("Send this link without its preview\nRight-click the message box to turn link previews off");drop->setFixedSize(22,22);drop->setCursor(Qt::PointingHandCursor);line->addWidget(drop);
        connect(drop,&QPushButton::clicked,this,[this]{if(link_)linkDropped_=link_->url;link_.reset();showLink();});linkBar_->hide();box->addWidget(linkBar_);
        linkPreviews_=QSettings().value("social/linkPreviews",true).toBool();linkTimer_.setSingleShot(true);linkTimer_.setInterval(900);reactTimer_.setSingleShot(true);reactTimer_.setInterval(1200);connect(&reactTimer_,&QTimer::timeout,this,&SocialView::flushReactions);connect(&linkTimer_,&QTimer::timeout,this,[this]{linkChanged();});}
    if(i>0){auto* bar=new QHBoxLayout;auto* button=new QPushButton(i==1?"← Publications":"← Topic");button->setObjectName(QString("pgn-social-back-compose-%1").arg(i));bar->addWidget(button);
        p.composeContext=text(i==1?"New publication":"New topic");p.composeContext->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);bar->addWidget(p.composeContext,1);box->addLayout(bar);connect(button,&QPushButton::clicked,this,[this,i]{back(i);});
        if(i==2){p.categoryRow=new QWidget;auto* row=new QHBoxLayout(p.categoryRow);row->setContentsMargins(0,0,0,0);row->addWidget(text("Category"));p.category=new SocialComboBox;p.category->addItems(social::categories());p.category->setObjectName("pgn-social-topic-category");row->addWidget(p.category,1);box->addWidget(p.categoryRow);}
        p.titleRow=new QWidget;auto* row=new QHBoxLayout(p.titleRow);row->setContentsMargins(0,0,0,0);row->addWidget(text("Title"));
        p.title=new QLineEdit;p.title->setMaxLength(160);p.title->setAccessibleName(i==1?"Publication title":"Topic title");p.title->setObjectName(QString("pgn-social-draft-title-%1").arg(i));row->addWidget(p.title,1);box->addWidget(p.titleRow);
    }
    p.draft=i==0?new SocialComposeEdit:new QPlainTextEdit;p.draft->setTabChangesFocus(true);p.draft->setMinimumHeight(60);p.draft->setObjectName(QString("pgn-social-draft-body-%1").arg(i));p.draft->setAccessibleName(QString("%1 draft text").arg(names[i]));
    p.draft->setPlaceholderText(i==0?"Write a message":i==1?"Write your publication…":"Write a topic or reply…");
    {auto palette=p.draft->palette();palette.setColor(QPalette::PlaceholderText,SocialDark::color(SocialDark::TextFaint));p.draft->setPalette(palette);}
    if(i==0){
        auto* toolbar=new QHBoxLayout;chatTools=toolbar;toolbar->setSpacing(3);
        for(const auto& tag:{"b","i","u","s"}){const QString name=tag;const QString label=name=="b"?"Bold":name=="i"?"Italic":name=="u"?"Underline":"Strikethrough";auto* button=new QPushButton(name.toUpper());button->setObjectName("pgn-social-format-"+name);button->setProperty("composeTool",true);button->setAccessibleName(label);button->setToolTip(label);button->setCheckable(true);button->setFixedSize(32,30);button->setText({});button->setIcon(SocialIcon(name=="b"?SocialGlyph::Bold:name=="i"?SocialGlyph::Italic:name=="u"?SocialGlyph::Underline:SocialGlyph::Strike,SocialDark::color(SocialDark::TextMuted)));button->setIconSize({18,18});auto font=button->font();font.setBold(name=="b");font.setItalic(name=="i");font.setUnderline(name=="u");font.setStrikeOut(name=="s");button->setFont(font);toolbar->addWidget(button);connect(button,&QPushButton::clicked,this,[this,name]{formatChat(name);});}
        const auto sync=[this]{const auto f=pages_[0].draft->currentCharFormat();for(const auto& tag:QStringList{"b","i","u","s"}){auto* button=findChild<QPushButton*>("pgn-social-format-"+tag);if(button)button->setChecked(tag=="b"?f.fontWeight()>=QFont::DemiBold:tag=="i"?f.fontItalic():tag=="u"?f.fontUnderline():f.fontStrikeOut());}};
        static_cast<SocialComposeEdit*>(p.draft)->formatChanged=sync;connect(p.draft,&QPlainTextEdit::cursorPositionChanged,this,sync);connect(p.draft,&QPlainTextEdit::selectionChanged,this,sync);connect(p.draft,&QPlainTextEdit::textChanged,this,sync);
        // The emoji picker (Alex, 23 Dec 2026): the pictures of Discord and PGN's collection, arranged as Discord's.
        {auto* button=new QPushButton;button->setObjectName("pgn-social-format-emoji");button->setProperty("composeTool",true);button->setAccessibleName("Emoji");button->setToolTip("Emoji");button->setFixedSize(32,30);
            {const qreal ratio=devicePixelRatioF();QPixmap face=QPixmap::fromImage(SocialEmojiCell::of(QString::fromUtf8("\U0001F600")).image(qMax(1,qRound(18*ratio))));face.setDevicePixelRatio(ratio);
                if(face.isNull())button->setText(":)");else{button->setIcon(QIcon(face));button->setIconSize({18,18});}}
            toolbar->addSpacing(6);toolbar->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,button]{
                // Made at the first opening. It carries no Q_OBJECT, so it is found as the frame it is.
                auto* picker=static_cast<SocialEmojiPicker*>(findChild<QFrame*>("pgn-social-emoji-picker"));
                if(!picker)picker=new SocialEmojiPicker(this);
                picker->picked=[this](const QString& text){static_cast<SocialComposeEdit*>(pages_[0].draft)->insert(text);};   // the same picker also serves the reactions
                picker->openAbove(button);});}
        toolbar->addStretch();
        chatEditor_=new SocialComposeFrame(p.draft);box->addWidget(chatEditor_);
    }else{
        if(i==2){auto* toolbar=new QHBoxLayout;for(const auto& tag:{"b","i","u","s","quote","code","url"}){const QString t=tag;auto* button=new QPushButton(t=="url"?"Link":t=="quote"?"Quote":t=="code"?"Code":t.toUpper());button->setObjectName("pgn-social-forum-bbcode-"+t);button->setToolTip(social::bbcode::opening(t)+"…[/"+t+"]");toolbar->addWidget(button);connect(button,&QPushButton::clicked,this,[this,t]{formatDraft(2,t);});}toolbar->addStretch();box->addLayout(toolbar);}
        box->addWidget(p.draft,1);
    }
    if(i==1){auto* row=new QHBoxLayout;row->addWidget(text("Ticket / Gold reference (optional)"));p.reference=new QLineEdit;p.reference->setMaxLength(256);p.reference->setAccessibleName("Optional ticket or Gold reference");p.reference->setObjectName("pgn-social-publication-reference");row->addWidget(p.reference,1);box->addLayout(row);}
    auto* actions=new QHBoxLayout;actions->setSpacing(4);if(i==0){actions->addLayout(chatTools,1);chatActions_=actions;chatEditor_->installEventFilter(this);}p.saved=text({});p.saved->setObjectName(QString("pgn-social-save-status-%1").arg(i));p.saved->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);if(i)actions->addWidget(p.saved,1);
    p.counter=text({});p.counter->setObjectName(QString("pgn-social-counter-%1").arg(i));if(i==0)p.counter->setToolTip("Formatting counts toward message capacity.");actions->addWidget(p.counter);
    p.save=new QPushButton("Save draft");p.save->setObjectName(QString("pgn-social-save-%1").arg(i));p.save->setAccessibleName("Save draft");actions->addWidget(p.save);
    auto* clear=new QPushButton("Clear");clear->setObjectName(QString("pgn-social-clear-%1").arg(i));actions->addWidget(clear);
    if(i==1||i==2){auto* preview=new QPushButton("Preview");preview->setObjectName(i==1?"pgn-social-preview-publication":"pgn-social-preview-forum");actions->addWidget(preview);connect(preview,&QPushButton::clicked,this,[this,i]{previewPublication(i);});}
    p.send=new QPushButton(i==0?"Send":i==1?"Publish":"Post topic");p.send->setObjectName(QString("pgn-social-send-%1").arg(i));p.send->setEnabled(false);actions->addWidget(p.send);box->addLayout(actions);
    if(i==0){p.save->setMinimumSize(84,30);clear->setMinimumSize(58,30);p.send->setMinimumSize(96,36);p.send->setToolTip("Enter sends · Shift+Enter starts a new line");p.draft->installEventFilter(this);p.send->setIcon(SocialIcon(SocialGlyph::Send,QColor("#f3ffff")));}
    p.reason=text("Sending unavailable · no authenticated send service connected.");p.reason->setObjectName(QString("pgn-social-send-reason-%1").arg(i));if(i==0){p.reason->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);p.saved->setMinimumWidth(150);p.saved->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Preferred);   /* as wide as its sentence, 150 at least: "Select identity and network for drafts" was cut at 150 */auto* notices=new QHBoxLayout;notices->addWidget(p.reason,1);notices->addWidget(p.saved);box->addLayout(notices);}else box->addWidget(p.reason);
    if(i==0)connect(p.send,&QPushButton::clicked,this,[this]{sendChat();});
    connect(p.save,&QPushButton::clicked,this,[this]{saveDrafts();});connect(clear,&QPushButton::clicked,this,[this,i]{
        pages_[i].draft->clear();if(!pages_[i].replyMode){if(pages_[i].title)pages_[i].title->clear();if(pages_[i].reference)pages_[i].reference->clear();}saveDrafts();
    });
    connect(p.draft,&QPlainTextEdit::textChanged,this,[this,i]{draftChanged(i);});
    // The line about a link's preview follows what the member writes, once the words stand still (words put back by
    // Horizon itself, a saved draft at start-up, change nothing). It asks nothing of any site.
    if(i==0){connect(p.draft,&QPlainTextEdit::textChanged,this,[this]{if(!loadingDraft_)linkTimer_.start();});
        // The box's own menu, with the choice to read or not the pages of the links one writes.
        p.draft->setContextMenuPolicy(Qt::CustomContextMenu);connect(p.draft,&QPlainTextEdit::customContextMenuRequested,this,[this](QPoint pos){
            auto* box=pages_[0].draft;auto* menu=box->createStandardContextMenu();menu->setObjectName("pgn-social-draft-menu");menu->addSeparator();
            auto* previews=menu->addAction("Preview the links I send");previews->setObjectName("pgn-social-link-previews");previews->setCheckable(true);previews->setChecked(linkPreviews_);
            // Said where the choice is made: making a preview shows this computer's internet address to the site.
            previews->setToolTip(QString("When you send a link to one of these sites (%1), Horizon reads that page to build the preview: the site then sees your internet address. Nothing is read before you send. Readers never contact the site.").arg(link_page::sites().join(", ")));menu->setToolTipsVisible(true);
            connect(previews,&QAction::toggled,this,[this](bool on){setLinkPreviews(on);});
            connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);menu->popup(box->viewport()->mapToGlobal(pos));});}
    if(p.title)connect(p.title,&QLineEdit::textChanged,this,[this,i]{draftChanged(i);});
    if(p.reference)connect(p.reference,&QLineEdit::textChanged,this,[this,i]{draftChanged(i);});
    if(p.category)connect(p.category,&QComboBox::currentTextChanged,this,[this,i]{draftChanged(i);});
    return compose;
}
SocialView::~SocialView(){if(services_.linkPreviewStop)services_.linkPreviewStop();   // a page still being read for a preview is cut with the chat
    news_->accessChanged={};tabs_->blockSignals(true);delete news_;
    if(dirty_&&!loadFailed_&&identity_.valid())writeDrafts();if(chatCacheTimer_.isActive())writeChatCache(true);}
void SocialView::setPages(LocalPage* news,LocalPage* links){news_->setPage(news);links_->setPage(links);}
void SocialView::selectSection(social::Section section){
    using enum social::Section;
    if(section==Chat||section==Miners||section==Links||(section==News&&news_->canSee()))tabs_->setCurrentIndex(static_cast<int>(section));}
void SocialView::loadEditor(int i){
    QScopedValueRollback<bool> guard(loadingDraft_,true);auto& p=pages_[i];const auto& d=drafts_.sections[i];
    const bool reply=i==2&&p.replyMode;const bool room=!reply||drafts_.replies.contains(replyId_)||drafts_.replies.size()<8;
    const auto draftKey=i==0?chatDraftKey():QString{};
    const bool protectedLegacy=i==0&&draftKey.isEmpty()&&!currentChannel().isEmpty()&&!d.body.isEmpty()
        &&(drafts_.chats.contains(currentChannel())||drafts_.chats.size()>=16);
    const bool chatRoom=i!=0||draftKey.isEmpty()||drafts_.chats.contains(draftKey)||drafts_.chats.size()<16;
    const bool enabled=identity_.valid()&&!loadFailed_&&room&&chatRoom&&(!reply||!replyId_.isEmpty());
    if(p.title){p.titleRow->setVisible(!reply);p.title->setText(d.title);p.title->setEnabled(enabled);}
    if(p.reference){p.reference->setText(d.reference);p.reference->setEnabled(enabled);}
    if(p.category){p.categoryRow->setVisible(!reply);p.category->setCurrentText(d.category);p.category->setEnabled(enabled);}
    const auto source=i==0&&!draftKey.isEmpty()?drafts_.chats.value(draftKey):reply?drafts_.replies.value(replyId_):d.body;if(i==0)static_cast<SocialComposeEdit*>(p.draft)->setWireSource(source);else p.draft->setPlainText(source);p.draft->setEnabled(enabled);p.save->setEnabled(enabled);
    if(i==0){
        chatEditor_->setCurrentIndex(0);
        p.draft->setReadOnly(protectedLegacy);
        for(auto* button:findChildren<QPushButton*>())
            if(button->objectName().startsWith("pgn-social-format-")||button->objectName()=="pgn-social-clear-0")
                button->setEnabled(enabled&&!protectedLegacy);
    }
    p.send->setText(i==0?"Send":i==1?"Publish":reply?"Send reply":"Post topic");p.send->setEnabled(false);
    p.counter->setText(QString("%1 / %2").arg(i==0?static_cast<SocialComposeEdit*>(p.draft)->wireSource().size():p.draft->toPlainText().size()).arg(reply?4000:social::draftLimit(i)));
    p.saved->setText(loadFailed_?"Draft file unavailable":!identity_.valid()?"Select identity and network for drafts":!room?"Eight reply drafts already saved":reply&&replyId_.isEmpty()?"Select a topic before replying":"Local draft · autosave");
    p.saved->setToolTip(safeTip(loadError_));
    if(i==0)updateChatSend();
}
void SocialView::draftChanged(int i){
    if(loadingDraft_||!identity_.valid()||loadFailed_)return;auto& p=pages_[i];const bool reply=i==2&&p.replyMode;
    if(i==0&&p.draft->isReadOnly()){loadEditor(0);return;} // also guard programmatic inserts
    if(reply&&replyId_.isEmpty())return;const int limit=reply?4000:social::draftLimit(i);
    if(p.draft->toPlainText().size()>limit){QSignalBlocker guard(p.draft);auto value=p.draft->toPlainText().left(limit);if(!value.isEmpty()&&value.back().isHighSurrogate())value.chop(1);p.draft->setPlainText(value);}
    if(i==0&&!static_cast<SocialComposeEdit*>(p.draft)->wireError().isEmpty()){p.saved->setText("Not saved · message limit");updateChatSend();return;}
    auto draftKey=i==0?chatDraftKey():QString{};
    // Only a new edit in a known room can replace an unscoped draft.
    // Leave the original intact on read and never overwrite a distinct keyed draft.
    if(i==0&&draftKey.isEmpty()&&!currentChannel().isEmpty()&&!legacyAutoOnly_
            &&!drafts_.chats.contains(currentChannel())&&drafts_.chats.size()<16){
        draftKey=currentChannel();
        drafts_.sections[0].body.clear();
        legacyDraftChannel_.clear();
    }
    if(i==0&&!draftKey.isEmpty()){const auto value=static_cast<SocialComposeEdit*>(p.draft)->wireSource();if(value.isEmpty())drafts_.chats.remove(draftKey);else if(drafts_.chats.contains(draftKey)||drafts_.chats.size()<16)drafts_.chats[draftKey]=value;}
    else if(reply){const auto value=p.draft->toPlainText();if(value.isEmpty()){drafts_.replies.remove(replyId_);drafts_.replyTargets.remove(replyId_);}else if(drafts_.replies.contains(replyId_)||drafts_.replies.size()<8){drafts_.replies.insert(replyId_,value);drafts_.replyTargets.insert(replyId_,replyPostId_.isEmpty()?replyId_:replyPostId_);}}
    else{auto& d=drafts_.sections[i];d.body=i==0?static_cast<SocialComposeEdit*>(p.draft)->wireSource():p.draft->toPlainText();if(p.title)d.title=p.title->text();if(p.reference)d.reference=p.reference->text();if(p.category)d.category=p.category->currentText();}
    dirty_=true;p.counter->setText(QString("%1 / %2").arg(i==0?static_cast<SocialComposeEdit*>(p.draft)->wireSource().size():p.draft->toPlainText().size()).arg(limit));p.saved->setText("Saving locally…");autosave_.start();if(i==0)fitChatActions();
    if(i==0){p.sendNotice.clear();updateChatSend();}
}
// ---- The drafts' file. What follows the keys (half a second after the last one) and each message read is written by
// a worker: typing never waits for the disk (Alex's point 9). A save somebody asks for (the button, Ctrl+S, before a
// message leaves, when the identity or the channel changes) is still written before going on, as before. ----
struct SocialView::DraftWriter{QMutex guard;std::atomic<quint64> asked{0};};
QString SocialView::writeDrafts(){
    if(!draftWriter_)draftWriter_=std::make_shared<DraftWriter>();
    const QMutexLocker lock(&draftWriter_->guard);++draftWriter_->asked;return store_.save(identity_,drafts_);
}
void SocialView::saveDraftsAside(){
    if(!identity_.valid()||loadFailed_){saveDrafts();return;}   // nothing is written then: only the words shown change
    autosave_.stop();if(!draftWriter_)draftWriter_=std::make_shared<DraftWriter>();
    const auto turn=++draftWriter_->asked;const QPointer<SocialView> weak(this);
    QThreadPool::globalInstance()->start([weak,writer=draftWriter_,turn,store=store_,identity=identity_,drafts=drafts_]{
        QString error;
        {const QMutexLocker lock(&writer->guard);if(writer->asked.load()!=turn)return;error=store.save(identity,drafts);}   // a later save took its place
        auto* app=QCoreApplication::instance();if(!app)return;
        QMetaObject::invokeMethod(app,[weak,writer,turn,identity,drafts,error]{
            if(!weak||weak->identity_!=identity)return;auto& view=*weak;
            if(writer->asked.load()!=turn)return;              // a later save says what is on the disk
            const bool typedSince=view.autosave_.isActive();   // its own save follows
            const auto key=view.store_.path(identity);
            if(error.isEmpty()){view.pending_.remove(key);if(typedSince)return;view.dirty_=false;}
            else if(view.pending_.contains(key)||view.pending_.size()<64)view.pending_.insert(key,typedSince?view.drafts_:drafts);
            for(int i=0;i<3;++i){view.pages_[i].saved->setText(error.isEmpty()?"Saved locally · "+QDateTime::currentDateTime().toString("HH:mm"):"Draft not saved");view.pages_[i].saved->setToolTip(safeTip(error));}
        },Qt::QueuedConnection);});
}
bool SocialView::saveDrafts(){
    autosave_.stop();QString error=!identity_.valid()?"Select identity and network before saving.":loadFailed_?loadError_:writeDrafts();
    // The hour of the local save reads on the same clock as the messages above it (it showed UTC without saying so).
    for(int i=0;i<3;++i){pages_[i].saved->setText(error.isEmpty()?"Saved locally · "+QDateTime::currentDateTime().toString("HH:mm"):"Draft not saved");pages_[i].saved->setToolTip(safeTip(error));}
    if(error.isEmpty()){dirty_=false;pending_.remove(store_.path(identity_));}
    else if(dirty_&&identity_.valid()&&(pending_.contains(store_.path(identity_))||pending_.size()<64))pending_.insert(store_.path(identity_),drafts_);
    return error.isEmpty();
}
void SocialView::setLeaderboardCacheScope(QString directory, QString genesis){
    const bool chainChanged=!leaderboardCacheGenesis_.isEmpty()&&leaderboardCacheGenesis_!=genesis;
    leaderboardCacheDirectory_=std::move(directory);
    leaderboardCacheGenesis_=std::move(genesis);
    if(chainChanged){
        chainGolds_.reset();chainCardsFromChain_.clear();meritNames_.clear();
        meritUnread_={};meritLoaded_=false;refreshMeritRecords();
    }
    restoreChainCards();
    restoreLeaderboard();
    updateAccess();
    loadChatCache(identity_.valid()?identity_.subject:QString{});
}
// ---- The chat kept between two openings, and what the node is doing (Alex, 23 Dec 2026) ----
struct SocialView::ChatCacheWriter{std::atomic_bool writing{false};QMutex guard;QByteArray digest;};
QString SocialView::savedChatStatus()const{
    const QString saved=QString::fromUtf8("Saved messages \u00b7 ");
    if(identity_.valid()&&services_.read)return saved+QString::fromUtf8("updating\u2026");
    return saved+(nodeState_==NodeState::Starting?QString::fromUtf8("the node is starting\u2026"):nodeState_==NodeState::Silent?QString("the node does not answer, trying again"):nodeState_==NodeState::Absent?QString("the node is not running"):QString("social service not connected"));
}
void SocialView::setNodeState(NodeState state,QString why){
    if(state==nodeState_&&why==nodeWhy_)return;nodeState_=state;nodeWhy_=std::move(why);
    // Only what is shown without a service changes; a reading under way keeps its own words.
    if(!(identity_.valid()&&services_.read)){updateAccess();updateChatSend();}
}
void SocialView::loadChatCache(const QString& subject){
    const auto load=++chatCacheLoad_;if(leaderboardCacheDirectory_.isEmpty())return;
    QThreadPool::globalInstance()->start([weak=QPointer<SocialView>(this),load,subject,directory=leaderboardCacheDirectory_,genesis=leaderboardCacheGenesis_]{
        auto found=social::chat_cache::load(directory,genesis,subject);auto* app=QCoreApplication::instance();if(!found||!app)return;
        QMetaObject::invokeMethod(app,[weak,load,found=std::move(*found)]{
            if(!weak||weak->chatCacheLoad_!=load||weak->pages_[0].loaded)return;
            if(weak->identity_.valid()&&weak->identity_.subject!=found.subject)return;
            weak->chatCache_=found;weak->showSavedChat();},Qt::QueuedConnection);});
}
// The channels and the last messages read from the node, until it answers again. Nothing here counts as unread, marks
// a channel read or raises a notification: the node's answer does.
void SocialView::showSavedChat(){
    auto& p=pages_[0];
    if(p.loaded||chatCache_.empty()||(identity_.valid()&&(identity_.subject!=chatCache_.subject||identity_.genesis!=leaderboardCacheGenesis_)))return;
    QString shown=channel_.isEmpty()?chatCache_.channel:channel_;bool listed=false;
    for(const auto& channel:chatCache_.channels)listed|=channel.id==shown;if(!listed)shown=chatCache_.channels.first().id;
    social::Snapshot saved;saved.channel=shown;saved.channels=chatCache_.channels;
    chatSaved_=true;savedChannel_=shown;renderChannels(saved,true);
    saved.entries=chatCache_.messages.value(shown);nameFromChain(saved);p.entries=saved.entries;p.dataSlot->setCurrentIndex(0);renderChat();
    pageState(0,"saved",savedChatStatus());
}
void SocialView::rememberChat(){
    if(!identity_.valid()||identity_.genesis!=leaderboardCacheGenesis_||leaderboardCacheDirectory_.isEmpty())return;
    social::chat_cache::remember(chatCache_,identity_.subject,currentChannel(),channelData_,pages_[0].entries);
    // What a moderator removed since, or what a banned member wrote, does not stay on this disk in the channels that
    // are not on screen (Alex, 23 Dec 2026: removed means deleted, not hidden).
    if(rules_)for(auto channel=chatCache_.messages.begin();channel!=chatCache_.messages.end();++channel)
        channel->erase(std::remove_if(channel->begin(),channel->end(),[&](const social::Entry& entry){return !rules_->shows(entry.id,entry.authorId,channel.key(),entry.createdUtc.toMSecsSinceEpoch());}),channel->end());
    if(!chatCacheTimer_.isSingleShot()){chatCacheTimer_.setSingleShot(true);connect(&chatCacheTimer_,&QTimer::timeout,this,[this]{writeChatCache();});}
    if(!chatCacheTimer_.isActive())chatCacheTimer_.start(int(qBound(qint64(0),30000-(QDateTime::currentMSecsSinceEpoch()-chatCacheWrittenMs_),qint64(30000))));
}
void SocialView::writeChatCache(bool closing){
    const auto filename=social::chat_cache::path(leaderboardCacheDirectory_,leaderboardCacheGenesis_,chatCache_.subject);
    if(filename.isEmpty()||chatCache_.empty())return;
    if(!chatCacheWriter_)chatCacheWriter_=std::make_shared<ChatCacheWriter>();
    if(chatCacheWriter_->writing.exchange(true)){if(!closing)chatCacheTimer_.start(30000);return;}
    chatCacheWrittenMs_=QDateTime::currentMSecsSinceEpoch();
    QThreadPool::globalInstance()->start([filename,cache=chatCache_,genesis=leaderboardCacheGenesis_,writer=chatCacheWriter_]{
        const auto bytes=social::chat_cache::bytes(cache,genesis);const auto digest=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);
        bool same=false;{const QMutexLocker lock(&writer->guard);same=writer->digest==digest;}
        if(!same&&social::chat_cache::save(filename,bytes)){const QMutexLocker lock(&writer->guard);writer->digest=digest;}
        writer->writing.store(false);});
}

bool SocialView::restoreLeaderboard(){
    if(identity_.valid() && identity_.genesis!=leaderboardCacheGenesis_)return false;
    auto& page=pages_[3];
    const auto window=static_cast<social::Window>(page.filter->currentIndex());
    const auto saved=social::leaderboard_cache::load(leaderboardCacheDirectory_,leaderboardCacheGenesis_,window);
    if(!saved)return false;
    page.leaderboardSaved=true;
    present(3,*saved,false);
    return true;
}

void SocialView::setIdentity(social::Identity identity){
    if(identity==identity_)return;flushReactions();if(dirty_)saveDrafts();autosave_.stop();++sendEpoch_;identity_=std::move(identity);   // the reactions still waiting leave under the name that made them
    SocialFaces::shared().set({},{});SocialFaces::shared().setSelf(identity_.subject);drafts_={};dirty_=false;loadError_.clear();loadFailed_=false;replyId_.clear();reactionsToSend_.clear();reactTimer_.stop();reactSince_=0;pages_[0].canReact=false;pages_[0].canSend=pages_[0].sending=false;pages_[0].sendNotice.clear();pages_[0].sendWhy.clear();
    legacyDraftChannel_.clear();legacyAutoOnly_=false;channelTitle_->setProperty("channelId",QString{});
    meritThread_=-1;meritPage_->hide();pages_[0].dataSlot->show();meritInterval_->hide();chatComposer_->show();
    static_cast<SocialChatList*>(pages_[0].list)->resetConversation();firstNewId_.clear();pendingMessages_.clear();selfName_.clear();replyToMessage({});link_.reset();linkDropped_.clear();linkJobs_.clear();showLink();channel_.clear();channelData_.clear();channels_->clear();members_->clear();memberRows_.clear();chatParticipants_.reset();replyPostId_.clear();memberCount_->setText("Participants unavailable");channelTitle_->setText("Conversation");channelDescription_->clear();access_.reset();rules_.reset();people_.clear();if(accessDialog_)delete accessDialog_;
    if(identity_.valid()){loadError_=store_.load(identity_,drafts_);loadFailed_=!loadError_.isEmpty();const auto key=store_.path(identity_);if(pending_.contains(key)){drafts_=pending_.value(key);dirty_=true;}else if(pending_.size()>=64){loadFailed_=true;loadError_="Recover pending drafts before editing another identity.";}}
    for(auto& p:pages_){++p.generation;++p.threadGeneration;p.threadBusy=false;if(p.thread)p.thread->clear();p.loaded=p.busy=p.replyMode=false;p.entries.clear();p.miners.clear();p.selectedId.clear();p.nextCursor.clear();p.away=p.forward=p.cameForward=p.rejoin=false;if(p.newer){static_cast<SocialChatList*>(p.list)->setAway(false);p.newer->hide();}p.chatHistoryGeneration.clear();p.observedUtc={};p.leaderboardPeriod.reset();if(p.windowInfo){p.windowInfo->clear();p.windowInfo->setToolTip({});}
        if(p.list){QSignalBlocker block(p.list);p.list->clear();}if(p.detail)p.detail->clear();if(p.ranking)p.ranking->setRowCount(0);if(p.journey)p.journey->setCurrentIndex(0);}
    leaderboardCache_={};chainCards_.clear();restoreChainCards();
    // Another identity, or none: the old count must not keep the SOCIAL dot lit until the next good read.
    if(unreadTotal_){unreadTotal_=0;if(unreadTotalChanged)unreadTotalChanged(0);}
    leaderboardWaiters_={};
    leaderboardRefreshPending_={};
    leaderboardWarmAfter_={};
    leaderboardWindows_.clear();
    leaderboardWarmTimer_.stop();
    ++leaderboardIdentityGeneration_;
    ++leaderboardJumpGeneration_;
    ++leaderboardNameGeneration_;
    ++leaderboardNameEpoch_;
    leaderboardNamesInFlight_=false;
    leaderboardWarmInFlight_=false;
    persons_={};
    leaderboardStartupRetries_=0;
    pages_[3].utcRefreshAttemptMs=0;
    auto* leaderboard=static_cast<LeaderboardTable*>(pages_[3].ranking);
    careerOf_.clear();career_.reset();careerWith_.clear();careerOther_.reset();chain_.clear();chainSent_=0;sheetDialog_=false;leaderboard->resetExpandedProfile();presentSheet();leaderboard->showLargestGap(false);if(ranges_)ranges_->layoutColumns();
    auto& ranking=pages_[3];
    ranking.leaderboardSaved=false;
    for(const auto* id:{"week","month","hour"})if(auto* button=findChild<QPushButton*>("pgn-social-period-"+QString::fromLatin1(id)))button->hide();
    if(!restoreLeaderboard() && ranking.filter->currentIndex()>1){
        QSignalBlocker block(ranking.filter);
        ranking.filter->setCurrentIndex(0);
        restoreLeaderboard();
    }
    const QStringList periodIds{"total","today","week","month","hour"};
    if(auto* button=findChild<QPushButton*>("pgn-social-period-"+periodIds.value(ranking.filter->currentIndex())))button->setChecked(true);
    chatSaved_=false;if(identity_.valid()&&identity_.subject!=chatCache_.subject){chatCache_={};loadChatCache(identity_.subject);}
    updateAccess();for(int i=0;i<3;++i)loadEditor(i);news_->setIdentity(identity_);showSavedChat();read(tabs_->currentIndex());
    if(tabs_->currentIndex()!=3&&identity_.valid()&&identity_.genesis==leaderboardCacheGenesis_){
        const auto generation=leaderboardIdentityGeneration_;
        QTimer::singleShot(0,this,[this,generation]{
            const auto& ranking=pages_[3];
            if(leaderboardIdentityGeneration_==generation&&identity_.valid()&&
               identity_.genesis==leaderboardCacheGenesis_&&(!ranking.loaded||ranking.leaderboardSaved))read(3);
        });
    }
}
void SocialView::pageState(int i,QString state,QString message,QString detail){
    auto& p=pages_[i];p.state=std::move(state);p.statusText=std::move(message);if(detail.isEmpty())detail=p.statusText;
    if(tabs_->currentIndex()==i){status_->setText(p.statusText);status_->setToolTip(safeTip(detail));status_->setProperty("socialState",p.state);}
    setProperty(QString("pgn_social_state_%1").arg(i).toLatin1().constData(),p.state);
}
void SocialView::updateStatus(){
    const int index=tabs_->currentIndex();
    if(index<0||index>=int(pages_.size())){status_->clear();status_->setToolTip({});status_->setProperty("socialState",QVariant{});return;}
    const auto& p=pages_[index];status_->setText(p.statusText);status_->setToolTip(safeTip(p.statusText));status_->setProperty("socialState",p.state);
}
void SocialView::updateAccess(){
    const bool connected=identity_.valid()&&bool(services_.read);
    accountFace_->setSubject(identity_.valid()?persons_.of(identity_.subject):QString{},{});
    account_->setText(identity_.valid()?SocialDisplayName(persons_.of(identity_.subject)):"Identity not selected");account_->setToolTip(safeTip(identity_.subject));
    network_->setText(identity_.valid()?"Selected PGN network":"Network not selected");network_->setToolTip(safeTip(identity_.genesis));
    for(int i=0;i<4;++i){auto& p=pages_[i];p.refresh->setEnabled(connected&&(i==3||!p.busy));
        const int count=i==3?p.miners.size():p.entries.size();p.more->setEnabled(connected&&!p.busy&&!p.nextCursor.isEmpty()&&(i==0||count<LoadedLimit));if(i)p.more->setVisible(!p.nextCursor.isEmpty()&&count<LoadedLimit);
        if(i==3 && p.leaderboardSaved)continue;
        p.count->setText(p.loaded?QString("%1 %2 loaded").arg(count).arg(nouns[i]):QString{});
        if(i==0&&chatSaved_){pageState(0,"saved",savedChatStatus());continue;}
        if(!connected&&nodeState_==NodeState::Starting){pageState(i,"loading",QString::fromUtf8("The node is starting \u00b7 ")+QString(nouns[i])+" load as soon as it answers");p.empty->setText("The node is starting. Nothing to do: the "+QString(nouns[i])+" load as soon as it answers.");p.dataSlot->setCurrentIndex(1);}
        else if(!connected&&nodeState_==NodeState::Silent){pageState(i,"offline","The node does not answer, trying again");p.empty->setText("The node does not answer. Nothing to do: the "+QString(nouns[i])+" load as soon as it does.");p.dataSlot->setCurrentIndex(1);}
        else if(!connected&&nodeState_==NodeState::Absent){pageState(i,"offline","The node is not running"+(nodeWhy_.isEmpty()?QString{}:QString::fromUtf8(" \u00b7 ")+nodeWhy_.left(120)),nodeWhy_);p.empty->setText("The node is not running: the "+QString(nouns[i])+" cannot be loaded.");p.dataSlot->setCurrentIndex(1);}
        else if(!connected){pageState(i,"offline","Offline · social service not connected");p.empty->setText("Connect an authenticated social service to load "+QString(nouns[i])+".");p.dataSlot->setCurrentIndex(1);}
        else if(!p.loaded){pageState(i,"ready","Ready to load "+QString(nouns[i]));p.empty->setText("No "+QString(nouns[i])+" loaded yet.");p.dataSlot->setCurrentIndex(1);}
    }
    updateStatus();
}
void SocialView::openRead(int i){
    auto& p=pages_[i];const int row=p.list->currentRow();if(row<0||row>=p.entries.size())return;p.selectedId=p.entries[row].id;++p.threadGeneration;p.threadBusy=false;showDetail(i);p.journey->setCurrentIndex(1);if(p.thread)p.thread->setFocus();else p.detail->setFocus();
}
void SocialView::showDetail(int i,bool preserve){
    auto& p=pages_[i];const auto it=std::find_if(p.entries.begin(),p.entries.end(),[&](const auto& item){return item.id==p.selectedId;});
    if(it==p.entries.end()){if(p.detail)p.detail->setPlainText("This item is unavailable in the current snapshot. Return to the list or refresh.");if(p.thread){p.thread->clear();p.threadTitle->setText("Topic unavailable in the current snapshot");p.moreReplies->setEnabled(false);}if(p.reply)p.reply->setEnabled(false);return;}
    if(p.thread){p.threadTitle->setText(it->category+" / "+it->title);p.thread->canDraft=identity_.valid()&&!loadFailed_;p.thread->setTopic(*it,preserve);
        p.threadState->setText(QString("%1 replies loaded").arg(it->replies.size())+(it->replyCount?" · "+*it->replyCount+" total":" · total unavailable"));
        p.moreReplies->setEnabled(!p.threadBusy&&bool(services_.readThread)&&!it->nextReplyCursor.isEmpty()&&it->replies.size()<200);
        p.moreReplies->setToolTip(!it->nextReplyCursor.isEmpty()&&!services_.readThread?"No authenticated thread paging service connected.":it->replies.size()>=200?"Loaded reply limit reached.":QString{});
    }else{const int scroll=preserve?p.detail->verticalScrollBar()->value():0;document(p.detail,*it);p.detail->verticalScrollBar()->setValue(scroll);}if(p.reply)p.reply->setEnabled(true);
}
void SocialView::openComposer(int i,bool reply){
    auto& p=pages_[i];p.replyMode=reply;
    if(reply){const auto it=std::find_if(p.entries.begin(),p.entries.end(),[&](const auto& item){return item.id==p.selectedId;});if(it==p.entries.end())return;replyId_=it->id;replyPostId_=drafts_.replyTargets.value(replyId_,replyId_);p.composeContext->setText("Reply to: "+it->title);p.composeContext->setToolTip(safeTip(it->title+"\nPost: "+replyPostId_));}
    else if(p.composeContext)p.composeContext->setText(i==1?"New publication":"New topic");
    if(i==2)if(auto* button=findChild<QPushButton*>("pgn-social-back-compose-2"))button->setText(reply?"← Topic":"← Topics");
    loadEditor(i);p.journey->setCurrentIndex(2);if(p.draft->isEnabled())p.draft->setFocus();
}
void SocialView::back(int i){
    if(i==0){pages_[0].draft->setFocus();return;}
    if(i<1||i>2)return;auto& p=pages_[i];if(p.journey->currentIndex()==3){p.journey->setCurrentIndex(2);p.draft->setFocus();return;}
    if(p.journey->currentIndex()==2&&i==2&&p.replyMode&&!p.selectedId.isEmpty()){p.journey->setCurrentIndex(1);p.thread->setFocus();}
    else{p.journey->setCurrentIndex(0);p.list->setFocus();}
}
void SocialView::previewPublication(int i){
    auto& p=pages_[i];const auto& d=drafts_.sections[i];social::Entry entry;entry.title=p.replyMode?p.composeContext->text():d.title;entry.body=i==2&&p.replyMode?drafts_.replies.value(replyId_):d.body;entry.reference=d.reference;entry.bbcode=i==2;
    document(p.preview,entry,true);p.journey->setCurrentIndex(3);p.preview->setFocus();
}
social::AccessRequest SocialView::postRequest(QString post,social::AccessAction action,QString reaction)const{
    social::AccessRequest r;r.identity=identity_;r.community=access_?access_->community:QString{};r.revision=access_?access_->revision:QString{};r.sessionReference=access_?access_->session.reference:QString{};r.scope=social::AccessScope::Forum;r.action=action;r.reaction=std::move(reaction);
    const auto& page=pages_[2];for(const auto& topic:page.entries)if(topic.id==page.selectedId){if(post==topic.id)r.target=post;else for(const auto& reply:topic.replies)if(reply.id==post){r.target=post;r.parent=topic.id;}}
    return r;
}
void SocialView::reactToPost(QString post,QString reaction){auto r=postRequest(post,social::AccessAction::ReactContent,reaction);if(!r.target.isEmpty())manageContext(std::move(r));}
void SocialView::replyToPost(QString post,QString quote){
    auto& p=pages_[2];QString author;bool found=false;for(const auto& topic:p.entries)if(topic.id==p.selectedId){if(topic.id==post){author=topic.author;found=true;}else for(const auto& reply:topic.replies)if(reply.id==post){author=reply.author;found=true;}}
    if(!found)return;openComposer(2,true);if(!p.draft->isEnabled())return;replyPostId_=post;p.composeContext->setText("Reply to "+author);p.composeContext->setToolTip(safeTip("Topic: "+p.selectedId+"\nPost: "+post));
    if(drafts_.replies.contains(replyId_)){drafts_.replyTargets.insert(replyId_,post);dirty_=true;autosave_.start();}
    if(!quote.isEmpty()){const QString insertion="[quote]"+quote+"[/quote]\n";if(insertion.size()+p.draft->toPlainText().size()+(p.draft->toPlainText().isEmpty()?0:1)>4000){p.saved->setText("Quote exceeds reply limit · select a shorter excerpt");return;}
        auto cursor=p.draft->textCursor();cursor.movePosition(QTextCursor::End);cursor.insertText((p.draft->toPlainText().isEmpty()?QString{}:"\n")+insertion);p.draft->setTextCursor(cursor);}
    p.draft->setFocus();
}
void SocialView::readThread(){
    auto& p=pages_[2];auto it=std::find_if(p.entries.begin(),p.entries.end(),[&](const auto& e){return e.id==p.selectedId;});
    if(it==p.entries.end()||p.threadBusy||!services_.readThread||it->nextReplyCursor.isEmpty()||it->replies.size()>=200)return;
    const social::ThreadRequest request{identity_,it->id,it->nextReplyCursor,qMin(50,200-int(it->replies.size()))};const auto generation=++p.threadGeneration;p.threadBusy=true;p.moreReplies->setEnabled(false);p.threadState->setText("Loading replies…");const QPointer<SocialView> weak(this);
    services_.readThread(request,[weak,request,generation](social::ThreadSnapshot data,QString error){if(!weak||weak->identity_!=request.identity)return;auto& p=weak->pages_[2];if(!p.threadBusy||p.threadGeneration!=generation||p.selectedId!=request.topic)return;p.threadBusy=false;
        auto topic=std::find_if(p.entries.begin(),p.entries.end(),[&](const auto& e){return e.id==request.topic;});if(topic==p.entries.end())return;
        if(error.isEmpty())error=social::validateThread(data,request);
        if(error.isEmpty()){QSet<QString> ids{topic->id};for(const auto& q:topic->replies)ids.insert(q.id);for(const auto& q:data.replies)if(ids.contains(q.id))error="Reply page overlaps loaded posts.";if(topic->replies.size()+data.replies.size()>200)error="Loaded reply limit exceeded.";}
        if(!error.isEmpty()){p.threadState->setText("Unable to load replies · previous posts retained");p.threadState->setToolTip(safeTip(error));p.moreReplies->setEnabled(true);return;}
        topic->replies+=data.replies;topic->nextReplyCursor=data.nextCursor;weak->showDetail(2,true);
    });
}

void SocialView::setChainGolds(QVector<social::ChainGold> golds){
    refreshRankedRanges();
    if(chainGolds_&&*chainGolds_==golds)return;
    chainGolds_=std::move(golds);rebuildChainCards();
}
void SocialView::loadKnownSigners(){
    const auto namesFile=chainCardsFile().isEmpty()?QString{}:QFileInfo(chainCardsFile()).absolutePath()+"/chain-card-names.json";
    if(knownSignersGenesis_!=leaderboardCacheGenesis_){knownSigners_.clear();knownSignersGenesis_=leaderboardCacheGenesis_;
        QFile file(namesFile);if(!namesFile.isEmpty()&&file.open(QIODevice::ReadOnly)&&file.size()<=256*1024){
            const auto data=QJsonDocument::fromJson(file.readAll()).object();
            if(data.value("schema")=="PGN_SOCIAL_CHAIN_CARD_NAMES_V1"&&data.value("genesis")==leaderboardCacheGenesis_)
                for(const auto& entry:data.value("signers").toArray()){const auto o=entry.toObject();const auto script=o.value("script").toString();
                    if(QRegularExpression("^[0-9a-f]{4,160}$").match(script).hasMatch()&&!o.value("id").toString().isEmpty())knownSigners_.insert(script,{o.value("id").toString(),o.value("name").toString().left(256)});}}}
}
QHash<QString,social::Miner> SocialView::signingMiners()const{
    // A reward is paid to one of the miner's signing scripts, not to its social profile script.
    QHash<QString,social::Miner> out;
    for(const auto& snapshot:leaderboardCache_)if(snapshot)for(const auto& miner:snapshot->miners){
        if(miner.publicIdentity)for(const auto& script:miner.publicIdentity->signingScripts)if(!script.isEmpty()&&!out.contains(script))out.insert(script,miner);
        if(!miner.profileScript.isEmpty()&&!out.contains(miner.profileScript))out.insert(miner.profileScript,miner);}
    // The ranking saved on disk keeps no signing script: after a restart the names learnt from the node before it are
    // used until the node is read again (Alex, 22 Dec 2026: every row of the Top 100 read "No public name").
    for(auto it=knownSigners_.cbegin();it!=knownSigners_.cend();++it)if(!out.contains(it.key())&&!it.value().second.isEmpty()){
        social::Miner miner;for(const auto& snapshot:leaderboardCache_)if(snapshot)for(const auto& saved:snapshot->miners)if(saved.id==it.value().first)miner=saved;
        if(miner.id.isEmpty()){miner.id=it.value().first;miner.name=it.value().second;}
        out.insert(it.key(),miner);}
    return out;
}
void SocialView::setRankedRangeReader(std::function<std::optional<QVector<social::RankedRange>>(qint64)> reader){rankedRangeReader_=std::move(reader);refreshRankedRanges();}
void SocialView::showRankedRanges(bool shown){
    rankingRows_->setVisible(!shown);rangeRows_->setVisible(shown);
    // The search and "Me" act on the miners' rows only.
    pages_[3].search->setVisible(!shown);if(auto* me=findChild<QPushButton*>("pgn-social-me"))me->setVisible(!shown);if(shown)rangesAsked_=true;refreshRankedRanges();
}
void SocialView::setRankedRangeAsyncReader(std::function<void(qint64,RankedRangeAnswer)> reader){rankedRangeAsyncReader_=std::move(reader);refreshRankedRanges();}
void SocialView::refreshRankedRanges(){
    if(!ranges_||rangeRows_->isHidden())return;
    const auto window=static_cast<social::Window>(qMax(0,pages_[3].filter->currentIndex()));
    const auto from=social::leaderboardWindowStart(window,QDateTime::currentSecsSinceEpoch());
    if(!rankedRangeAsyncReader_){presentRankedRanges(rankedRangeReader_?rankedRangeReader_(from):std::nullopt);return;}
    // Read beside the interface (Alex, 22 Dec 2026: the window never waits for a reading). The rows shown stay until
    // the answer; a request made during a reading is read once more, so the last one asked is the one shown.
    if(rangesBusy_){rangesAgain_=true;return;}
    rangesBusy_=true;rangesAgain_=false;const QPointer<SocialView> weak(this);
    rankedRangeAsyncReader_(from,[weak](std::optional<QVector<social::RankedRange>> found,bool read){
        if(!weak)return;weak->rangesBusy_=false;
        if(weak->rangesAgain_){weak->refreshRankedRanges();return;}
        if(read&&weak->ranges_&&!weak->rangeRows_->isHidden())weak->presentRankedRanges(found);});
}
void SocialView::presentRankedRanges(const std::optional<QVector<social::RankedRange>>& found){
    rangesRead_=true;
    loadKnownSigners();const auto miners=signingMiners();
    ranges_->setRanges(found.value_or(QVector<social::RankedRange>{}),[&](const QString& script){const auto known=miners.constFind(script);
        return known==miners.cend()?RankedRangesTable::Who{script,"Miner "+script.left(8),false}:RankedRangesTable::Who{known->id,known->name,ownLeaderboardRow(*known)||(!ownMiningScript_.isEmpty()&&script==ownMiningScript_)};});
    ranges_->setVisible(found&&!found->isEmpty());
    rangesNote_->setText(!found?QString("A full node reads this ranking from the blocks: it appears here once they are read."):found->isEmpty()?QString("No range has earned a rosette in this period yet.")
        :QString("%1 best ranges \u00b7 Gold 8 points, Silver 4, Bronze 2, Rust 1").arg(found->size()));
}
// The names every other screen shows: Home, the Explorer, Network and its nodes. The name alone; whoever has several
// codes carries the same name under each of them.
void SocialView::shareNames(){
    QVariantHash shown;QHash<QString,QString> ofPerson;
    auto scripts=knownSigners_.keys();scripts.sort();
    for(const auto& script:scripts){const auto& known=knownSigners_[script];if(known.second.isEmpty())continue;
        social::Miner row;row.id=known.first;row.name=known.second;const auto bare=social::leaderboardRowLabel(row);const auto name=bare.isEmpty()?row.name:bare;
        shown.insert(script,name);const auto person=persons_.of(script);if(!ofPerson.contains(person))ofPerson.insert(person,name);}
    for(auto it=persons_.heads().cbegin();it!=persons_.heads().cend();++it)if(!shown.contains(it.key())&&ofPerson.contains(it.value()))shown.insert(it.key(),ofPerson.value(it.value()));
    if(property("pgn_miner_names").toHash()!=shown||!property("pgn_miner_names").isValid())setProperty("pgn_miner_names",shown);
}
QString SocialView::personOf(const QString& end)const{
    if(end.size()<8)return {};
    for(auto it=persons_.heads().cbegin();it!=persons_.heads().cend();++it)if(it.key().endsWith(end))return it.value();
    for(auto it=knownSigners_.cbegin();it!=knownSigners_.cend();++it)if(it.key().endsWith(end))return it.key();
    return {};
}
void SocialView::rebuildChainCards(){
    if(!chainGolds_)return;
    // Names come from the ranking this view already read: owner script -> (id, name). A Gold is paid to one of
    // the miner's signing scripts, not to its social profile script: the same order as social_members.h.
    QHash<QString,QPair<QString,QString>> names;
    const auto name=[&names](const QString& script,const social::Miner& miner){
        if(!script.isEmpty()&&!names.contains(script))names.insert(script,{miner.id,miner.name});};
    for(const auto& snapshot:leaderboardCache_)if(snapshot)for(const auto& miner:snapshot->miners){
        if(miner.publicIdentity)for(const auto& script:miner.publicIdentity->signingScripts)name(script,miner);
        name(miner.profileScript,miner);
    }
    // The ranking saved on disk keeps no signing script: the names learnt from the node are kept beside the cards,
    // so a restart (an update) still names the Golds before the node is read again (Alex 20 Dec 2026, 22:55).
    const auto namesFile=chainCardsFile().isEmpty()?QString{}:QFileInfo(chainCardsFile()).absolutePath()+"/chain-card-names.json";
    loadKnownSigners();
    bool learnt=false;
    for(auto it=names.cbegin();it!=names.cend();++it)if(!it.value().second.isEmpty()&&knownSigners_.value(it.key())!=it.value()){knownSigners_.insert(it.key(),it.value());learnt=true;}
    for(auto it=knownSigners_.cbegin();it!=knownSigners_.cend();++it)if(!names.contains(it.key()))names.insert(it.key(),it.value());
    // Written by another thread than the interface's (Alex, 22 Dec 2026: the window never waits for the disk).
    if(learnt||!property("pgn_miner_names").isValid())shareNames();
    if((learnt||namesUnsaved_)&&!namesFile.isEmpty()&&knownSigners_.size()<=2000){
        if(namesWriting_->exchange(true))namesUnsaved_=true;
        else{namesUnsaved_=false;
            QThreadPool::globalInstance()->start([namesFile,known=knownSigners_,genesis=leaderboardCacheGenesis_,writing=namesWriting_]{QJsonArray signers;
                for(auto it=known.cbegin();it!=known.cend();++it)signers.append(QJsonObject{{"script",it.key()},{"id",it.value().first},{"name",it.value().second}});
                const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_SOCIAL_CHAIN_CARD_NAMES_V1"},{"genesis",genesis},{"signers",signers}}).toJson(QJsonDocument::Compact);
                QDir().mkpath(QFileInfo(namesFile).absolutePath());QSaveFile file(namesFile);if(file.open(QIODevice::WriteOnly)){file.write(bytes);file.commit();}
                writing->store(false);});}}
    // A Gold whose miner is still unknown: the ranking is read once, it gives each miner's signing scripts.
    if(!askedSigners_&&identity_.valid()&&identity_.genesis==leaderboardCacheGenesis_)
        for(const auto& gold:*chainGolds_)if(!gold.owner.isEmpty()&&!names.contains(gold.owner)){askedSigners_=true;
            QTimer::singleShot(0,this,[weak=QPointer<SocialView>(this)]{if(weak&&!weak->pages_[3].busy)weak->read(3);});break;}
    meritNames_=names;
    refreshMeritRecords();
    auto cards=social::chainCardsFromGolds(*chainGolds_,names);
    if(cards.size()==chainCardsFromChain_.size()&&std::equal(cards.begin(),cards.end(),chainCardsFromChain_.begin(),
        [](const social::ChainCard& a,const social::ChainCard& b){return a.id==b.id&&a.minerName==b.minerName&&a.title==b.title&&a.rosettes==b.rosettes;}))return;
    chainCardsFromChain_=std::move(cards);
    if(currentChannel()!="records-golds"&&social::chainCardChannel(currentChannel()))renderChat();
}
void SocialView::refreshMeritRecords(){
    const auto now=QDateTime::currentSecsSinceEpoch();
    static const QVector<social::ChainGold> empty;
    auto periods=social::meritPeriods(chainGolds_?*chainGolds_:empty,now);
    for(size_t i=0;i<periods.size();++i){
        const auto& before=meritPeriods_[i];
        const auto& after=periods[i];
        auto& unread=meritUnread_[i];
        QSet<QString> oldIds,canonical;
        for(const auto& step:before.steps)oldIds.insert(step.gold.block);
        const int tip=before.holder?before.holder->height:0;
        for(const auto& step:after.steps){
            if(step.before<0)continue;   // the first Gold of a period beats nobody
            canonical.insert(step.gold.block);
            if(meritLoaded_&&before.start==after.start&&step.gold.height>=tip&&!oldIds.contains(step.gold.block))
                unread.insert(step.gold.block);
        }
        unread.intersect(canonical);
        if(currentChannel()=="records-golds"&&meritThread_==int(i)&&isVisible()&&tabs_->currentIndex()==0)
            unread.clear();
    }
    meritLoaded_=chainGolds_.has_value()&&!chainGolds_->isEmpty();
    meritPeriods_=std::move(periods);
    showMeritSurface();
    updateMeritRail();
    if(currentChannel()=="records-golds")renderChat();
}

void SocialView::showMeritSurface(){
    const bool records=currentChannel()=="records-golds";
    auto& p=pages_[0];
    meritPage_->setVisible(records&&(chainGolds_||meritThread_>=0));
    meritInterval_->hide();
    chatComposer_->setVisible(!records);
    p.more->setVisible(!records);
    p.count->setVisible(!records);
    p.search->setPlaceholderText(records?"Search records":"Search messages");
    if(!records){p.dataSlot->show();return;}
    meritPage_->setRecords(meritPeriods_,chainGolds_.has_value(),meritNames_,meritThread_,p.search->text());
    channelTitle_->setText(meritThread_<0?QStringLiteral("# merit-records"):social::meritPeriodLabel(social::MeritWindows[meritThread_]));
    channelDescription_->clear();
    if(meritThread_<0)return;
    const auto bounds=meritPage_->interval(meritThread_);
    meritInterval_->setText(bounds);
    meritInterval_->setVisible(!bounds.isEmpty());
}

void SocialView::updateMeritRail(){
    int unread=0;
    for(const auto& period:meritUnread_)unread+=period.size();
    for(int row=0;row<channels_->count();++row){
        auto* item=channels_->item(row);
        if(item->data(Qt::UserRole).toString()=="records-golds"){
            item->setData(ChannelRecordFoldRole,meritExpanded_);
            item->setData(ChannelUnreadRole,meritExpanded_?0:unread);
            item->setData(Qt::AccessibleDescriptionRole,meritExpanded_?"Expanded. Left arrow collapses.":"Collapsed. Right arrow expands.");
        }
        if(const auto thread=item->data(ChannelRecordWindowRole);thread.isValid()){
            const int count=meritUnread_[thread.toInt()].size();
            item->setHidden(!meritExpanded_);
            item->setData(ChannelUnreadRole,count);
            const auto& holder=meritPeriods_[thread.toInt()].holder;
            item->setData(ChannelRecordMeritRole,holder?QVariant(holder->merit):QVariant{});
            QStringList told;if(holder)told<<"Merit "+merit::two(holder->merit);if(count)told<<QString("%1 new record%2").arg(count).arg(count==1?"":"s");
            item->setData(Qt::AccessibleDescriptionRole,told.join(", "));
        }
    }
}

void SocialView::expandMerit(bool expanded){
    if(meritExpanded_==expanded)return;
    meritExpanded_=expanded;
    QSettings().setValue("social/meritRecordsExpanded",expanded);
    if(!expanded&&meritThread_>=0)openMeritThread(-1);
    updateMeritRail();
}

void SocialView::openMeritThread(int thread){
    if(thread>=0)expandMerit(true);
    for(int row=0;row<channels_->count();++row){
        auto* item=channels_->item(row);
        const auto window=item->data(ChannelRecordWindowRole);
        if((thread>=0&&window.isValid()&&window.toInt()==thread)||
           (thread<0&&item->data(Qt::UserRole).toString()=="records-golds")){
            channels_->setCurrentItem(item);
            selectChannel();
            return;
        }
    }
}

void SocialView::renderChat(){
    auto& p=pages_[0];auto* chat=static_cast<SocialChatList*>(p.list);
    social::TimelineInput input;input.entries=p.entries;input.self=identity_.subject;input.persons=persons_.heads();input.firstNewId=firstNewId_;
    input.selfNames={selfName_,selfName_.section(QString::fromUtf8(" \u00b7 "),0,0)};const auto channel=chatSaved_&&currentChannel().isEmpty()?savedChannel_:currentChannel();
    if(channel=="records-golds"&&meritThread_>=0)input.entries.clear();
    else{
        for(const auto& waiting:pendingMessages_)if(waiting.channel==channel)input.pending.append(waiting);
        // Without the blocks (Light Miner), the records this Horizon saw fall are told as cards.
        if((channel!="records-golds"||!chainGolds_)&&social::chainCardChannel(channel))
            input.cards=social::chainCardsOf(channel,chainGolds_?chainCardsFromChain_:chainCards_.cards());
    }
    auto rows=social::timeline(input);
    // An answer whose original is not on screen: said deleted when an owner, or a member trusted with the messages,
    // removed it; otherwise it is only further back than what is loaded.
    if(rules_)for(auto& row:rows)if(row.replyMissing){const auto asked=rules_->deletions.constFind(row.replyTo);if(asked==rules_->deletions.cend())continue;
        for(const auto& writer:*asked)if(rules_->owner(writer)||rules_->level(writer,social::gov::perm::Messages)>0){row.replyExcerpt="Original message was deleted";break;}}
    if(!chatEditId_.isEmpty()){   // the message being corrected keeps room for its field; gone, the correction ends
        bool found=false;for(auto& row:rows)if(row.id==chatEditId_&&row.kind==social::TimelineRow::Kind::Message){row.editing=chatEditHeight_;found=true;}
        if(!found){chatEditId_.clear();chatEditOriginal_.clear();chatEditText_.clear();chatEditHeight_=0;}}
    if(!chat->setRows(rows,[this]{filter(0);}))filter(0);
    placeEdit();
    // A message found in the history is still being looked for: the page just read may hold it.
    if(!seekId_.isEmpty()){const auto id=seekId_;QTimer::singleShot(0,this,[this,id]{if(seekId_==id)goToMessage(id);});}
}
// Enter in the search box. Typing filters the messages on screen at once; Enter asks the history kept on this
// computer, which goes back much further, and lists what it finds under the box: latest first, fifty at most.
void SocialView::searchHistory(){
    if(meritThread_>=0)return;
    auto& p=pages_[0];const auto text=p.search->text().trimmed();
    if(text.isEmpty()||!services_.searchChat||!identity_.valid())return;
    const QPointer<SocialView> weak(this);const auto channel=currentChannel();const int asked=++searchAsked_;
    p.count->setText(QString::fromUtf8("Searching the history kept on this computer\u2026"));
    services_.searchChat({channel,text,50},[weak,channel,text,asked](social::ChatSearchResult found){
        if(!weak||weak->searchAsked_!=asked||weak->currentChannel()!=channel||weak->pages_[0].search->text().trimmed()!=text)return;
        weak->showHistoryHits(found);});
}
void SocialView::showHistoryHits(const social::ChatSearchResult& found){
    auto& p=pages_[0];filter(0);
    if(auto* old=findChild<QMenu*>("pgn-social-history-hits"))old->close();
    auto* menu=new QMenu(this);menu->setObjectName("pgn-social-history-hits");menu->setAttribute(Qt::WA_DeleteOnClose);menu->setToolTipsVisible(true);
    const auto say=[menu](const QString& words){menu->addAction(words)->setEnabled(false);};
    if(!found.error.isEmpty())say(found.error);
    else if(found.hits.isEmpty())say("No message of this channel kept on this computer has these words.");
    else say(QString(found.hits.size()==1?"1 message in the history of this channel":"%1 messages in the history of this channel, latest first").arg(found.hits.size()));
    loadKnownSigners();const auto miners=signingMiners();
    SocialFaces::shared().watch(menu);
    for(auto hit:found.hits){
        if(const auto known=persons_.name(hit.authorId);!known.isEmpty())hit.author=known;
        if(hit.author==hit.authorId){const auto miner=miners.constFind(hit.authorId);hit.author=SocialDisplayName(persons_.of(hit.authorId),miner==miners.cend()?QString{}:miner->name);}
        QString line=hit.excerpt.simplified();if(line.size()>90)line=line.left(89)+QChar(0x2026);
        auto* action=menu->addAction(SocialFaceIcon(hit.authorId,hit.author),QString::fromUtf8("%1  \u00b7  %2  \u2014  %3").arg(hit.author.left(24).replace('&',"&&"),QLocale::c().toString(hit.createdUtc.toLocalTime(),"d MMM yyyy HH:mm"),line.replace('&',"&&")));
        action->setToolTip(safeTip(hit.excerpt));action->setData(hit.id);const auto id=hit.id;
        connect(action,&QAction::triggered,this,[this,id]{seekPages_=0;seekChannel_=currentChannel();goToMessage(id);});}
    if(found.more)say("Older messages may match too: add a word to narrow the search.");
    menu->popup(p.search->mapToGlobal(QPoint(0,p.search->height()+2)));
}
// A message found in the history is shown in its conversation. When it is older than what the screen holds, the
// older pages are read one after the other until it appears.
void SocialView::goToMessage(const QString& id){
    auto& p=pages_[0];auto* chat=static_cast<SocialChatList*>(p.list);
    if(!seekChannel_.isEmpty()&&seekChannel_!=currentChannel()){seekId_.clear();return;}
    for(const auto& entry:std::as_const(p.entries))if(entry.id==id){seekId_.clear();if(chat->foundActivated)chat->foundActivated(id);return;}
    if(p.busy){seekId_=id;return;}   // the page being read is looked at when it arrives
    if(p.nextCursor.isEmpty()||seekPages_>=SeekPages||!services_.read){seekId_.clear();p.count->setText("This message is older than what the chat can show again.");return;}
    seekId_=id;++seekPages_;read(0,true);
}
void SocialView::renderList(int i){
    if(i==0){renderChat();return;}
    auto& p=pages_[i];QString selected;const int row=p.list->currentRow();if(row>=0&&row<p.list->count())selected=p.list->item(row)->data(Qt::UserRole).toString();
    auto* chat=i==0?static_cast<SocialChatList*>(p.list):nullptr;if(chat)chat->beginUpdate();
    const int scroll=p.list->verticalScrollBar()->value();QSignalBlocker block(p.list);p.list->clear();
    int entryIndex=0;for(const auto& e:p.entries){const auto display=SocialDisplayName(e.authorId,e.author);QString value=i==0?display+" · "+stamp(e.createdUtc)+"\n"+e.body:i==1?e.title+"\n"+metadata(e)+"\n"+e.body.left(210):e.title+"\n"+metadata(e);
        auto* item=new QListWidgetItem(value);item->setData(Qt::UserRole,e.id);item->setData(AuthorRole,display);item->setData(PinnedRole,e.pinned);item->setData(TimeRole,i==0?e.createdUtc.toUTC().toString("HH:mm"):stamp(e.createdUtc));item->setData(BodyRole,e.body);item->setData(TitleRole,e.title);item->setData(CategoryRole,e.category);item->setData(AuthorIdRole,e.authorId);item->setData(RepliesRole,e.replyCount.value_or("unavailable"));item->setData(ActivityRole,e.lastActivity.isValid()?e.lastActivity.toUTC().toString("MM-dd HH:mm 'UTC'"):"unavailable");item->setData(StateRole,e.state.isEmpty()?"unavailable":e.state);
        if(i==0){const auto* previous=entryIndex?&p.entries[entryIndex-1]:nullptr;const bool day=!previous||previous->createdUtc.toUTC().date()!=e.createdUtc.toUTC().date();const bool start=e.pinned||day||previous->authorId!=e.authorId||previous->createdUtc.secsTo(e.createdUtc)>300;item->setData(MessageDayRole,day);item->setData(MessageGroupRole,start);item->setData(MessageDateRole,e.createdUtc);item->setToolTip(safeTip(display+"\n"+e.authorId+"\n"+e.createdUtc.toUTC().toString(Qt::ISODate)));}++entryIndex;
        item->setData(ActivityTimeRole,e.lastActivity);item->setData(LastContributorRole,e.lastContributor);QStringList people,peopleInfo;if(e.contributors)for(const auto& person:*e.contributors){people<<person.name;peopleInfo<<person.name+" · "+person.id;}item->setData(ContributorsRole,people);
        if(i==2){item->setText(value+"\nReplies: "+e.replyCount.value_or("unavailable")+" · Activity: "+item->data(ActivityRole).toString()+" · State: "+item->data(StateRole).toString());item->setToolTip(safeTip(item->text()+"\nRecent contributors: "+peopleInfo.join(", ")+"\nLast contributor: "+e.lastContributor));item->setData(Qt::AccessibleDescriptionRole,"Enter reads the topic. Menu or Shift+F10 opens its actions.");}
        p.list->addItem(item);if(e.id==selected)p.list->setCurrentItem(item);}
    if(!chat)p.list->verticalScrollBar()->setValue(scroll);filter(i);if(chat)chat->endUpdate();
}
void SocialView::filter(int i){
    auto& p=pages_[i];const auto query=p.search->text();int visible=0;
    if(i==3){for(int row=0;row<p.ranking->rowCount();++row){bool match=false;for(int col=0;col<4;++col)match|=p.ranking->item(row,col)->text().contains(query,Qt::CaseInsensitive);p.ranking->setRowHidden(row,!match);if(match)++visible;}p.ranking->updateGeometry();p.dataSlot->updateGeometry();}
    else if(i==0){
        // Rows are not only messages: read each row's own text. Hiding an
        // already hidden row would still schedule a full layout, so compare first.
        // A found message shown in its conversation brings every row back; the words stay marked.
        auto* chat=static_cast<SocialChatList*>(p.list);chat->setSearch(query);p.count->setToolTip({});const bool context=chat->inContext();int found=0;
        for(int row=0;row<p.list->count();++row){auto* item=p.list->item(row);const bool match=query.isEmpty()||item->text().contains(query,Qt::CaseInsensitive);
            if(item->isHidden()==(match||context))item->setHidden(!(match||context));if(match)++found;if(match||context)++visible;}
        // A message found by search stands alone: it shows its avatar, name and time again (Alex, 18 Dec 2026).
        chat->showHeaders(!query.isEmpty()&&!context);
        if(context&&p.loaded){p.dataSlot->setCurrentIndex(0);p.count->setText(QString("%1 of %2 messages match · shown in the conversation").arg(found).arg(p.entries.size()));p.count->setToolTip("Press Enter in the search box to return to the results.");
            p.more->setEnabled(identity_.valid()&&bool(services_.read)&&!p.busy&&!p.nextCursor.isEmpty()&&(i==0||p.entries.size()<LoadedLimit));return;}
    }
    else for(int row=0;row<p.entries.size();++row){const auto& e=p.entries[row];const bool match=(i!=2||e.category==forumCategories_->currentItem()->text())&&(e.title+" "+e.author+" "+e.body+" "+e.reference).contains(query,Qt::CaseInsensitive);p.list->item(row)->setHidden(!match);if(match)++visible;}
    if(i==0&&currentChannel()=="records-golds"){
        // The page tells the records; the list keeps what members wrote here before the chain had this channel.
        meritPage_->search(query);
        p.dataSlot->setVisible(meritThread_<0&&(visible||!chainGolds_));
        p.dataSlot->setCurrentIndex(visible?0:1);
        p.empty->setText(chainGolds_?QString{}:QString("The records are read from the blocks by a full node. Those that fall while this Horizon is open appear here."));
        p.more->setEnabled(false);
        p.newer->hide();
        return;
    }
    const int total=i==3?p.miners.size():p.entries.size();
    const bool emptyRanking=i==3&&p.loaded&&!total;
    p.dataSlot->setCurrentIndex(visible||emptyRanking?0:1);
    if(!visible&&total)p.empty->setText(i==2?"No topics match this category or filter.":"No matches in loaded "+QString(nouns[i])+". Change the filter.");
    else if(!visible&&p.loaded)p.empty->setText(i==0?QString("No messages here yet. Write the first one."):"No "+QString(nouns[i])+" in this snapshot.");
    if(i==0){ // the rows also hold cards and messages on their way: only the messages are counted
        int messages=0,matching=0;for(int row=0;row<p.list->count();++row)if(SocialMessageDelegate::row(p.list->model()->index(row,0)).kind==social::TimelineRow::Kind::Message){++messages;if(!p.list->item(row)->isHidden())++matching;}
        const int golds=currentChannel()=="golds"?p.list->count()-messages:0;
        if(!messages&&golds&&query.isEmpty())p.count->setText(QString("%1 Gold%2 of the chain").arg(golds).arg(golds==1?"":"s"));
        else p.count->setText(!p.loaded?QString{}:query.isEmpty()?QString("%1 message%2 loaded").arg(messages).arg(messages==1?"":"s")+(p.away?QString::fromUtf8(" · older part of the conversation"):QString{})+(messages>0&&p.nextCursor.isEmpty()&&!p.busy?QString::fromUtf8(" · start of the channel"):QString{}):QString("%1 of %2 messages match").arg(matching).arg(messages));}
    else p.count->setText(p.loaded?QString("%1 of %2 %3 loaded").arg(visible).arg(total).arg(nouns[i]):QString{});
    if(i==3&&p.loaded)p.count->setText(p.count->text()+" · Sorted by "+p.ranking->horizontalHeaderItem(sortColumn_)->text()+(sortDescending_?" (descending)":" (ascending)"));
    p.more->setEnabled(identity_.valid()&&bool(services_.read)&&!p.busy&&!p.nextCursor.isEmpty()&&(i==0||total<LoadedLimit));if(i)p.more->setVisible(!p.nextCursor.isEmpty()&&total<LoadedLimit);
}
namespace {
constexpr qint64 LeaderboardFreshSeconds = 30;
bool leaderboardPeriodCurrent(const social::Snapshot& snapshot,qint64 now){
    if(snapshot.window==social::Window::AllTime)return true;
    if(!snapshot.leaderboardPeriod||!snapshot.leaderboardPeriod->utcStart)return false;
    const auto start=*snapshot.leaderboardPeriod->utcStart;
    const auto end=social::leaderboardWindowEnd(snapshot.window,start);
    return end&&now>=start&&now<*end;
}
bool leaderboardFresh(const social::Snapshot& snapshot,qint64 now){
    const auto observed=snapshot.observedUtc.toSecsSinceEpoch();
    return snapshot.observedUtc.isValid()&&now>=observed&&now-observed<=LeaderboardFreshSeconds&&
           leaderboardPeriodCurrent(snapshot,now);
}
}

void SocialView::selectLeaderboardWindow(int index,bool restoreSaved){
    if(index<0||static_cast<size_t>(index)>=leaderboardCache_.size())return;
    ++leaderboardJumpGeneration_;refreshRankedRanges();
    auto& page=pages_[3];
    leaderboardStartupRetries_=0;
    ++page.generation;
    page.busy=page.loaded=page.leaderboardSaved=false;
    page.nextCursor.clear();
    page.miners.clear();
    page.leaderboardPeriod.reset();
    page.windowInfo->clear();
    page.windowInfo->setToolTip({});
    const auto window=static_cast<social::Window>(index);
    const auto& cached=leaderboardCache_.at(index);
    const auto now=QDateTime::currentSecsSinceEpoch();
    if(cached&&leaderboardPeriodCurrent(*cached,now)){
        page.leaderboardSaved=!cached->authenticated;
        present(3,*cached,false);
        // Rejoin a pending read when returning to a period, even if its old rows are fresh.
        if(cached->authenticated&&leaderboardFresh(*cached,now)&&leaderboardWaiters_.at(index).isEmpty()&&
           !leaderboardRefreshPending_.at(index)){
            updateAccess();
            if(!leaderboardWarmTimer_.isActive())leaderboardWarmTimer_.start(150);
            return;
        }
    }else if(!restoreSaved||!restoreLeaderboard()){
        if(window!=social::Window::AllTime)page.windowInfo->setText("UTC interval loading…");
        renderMiners();
        updateAccess();
    }
    updateAccess();
    read(3);
}

void SocialView::fetchLeaderboard(const social::ReadRequest& request,social::Services::Reply reply,bool retryExpired){
    const auto index=static_cast<int>(request.window);
    auto& waiting=leaderboardWaiters_.at(index);
    const bool active=!waiting.isEmpty();
    waiting.append(std::move(reply));
    if(active)return;
    const auto identityGeneration=leaderboardIdentityGeneration_;
    const auto requestGeneration=++leaderboardRequestGeneration_.at(index);
    const QPointer<SocialView> weak(this);
    const auto complete=[weak,request,index,identityGeneration,requestGeneration,retryExpired]
        (social::Snapshot snapshot,QString error,bool namesVerified){
        if(!weak||weak->leaderboardIdentityGeneration_!=identityGeneration||weak->identity_!=request.identity||
           weak->leaderboardRequestGeneration_.at(index)!=requestGeneration)return;
        auto replies=std::move(weak->leaderboardWaiters_.at(index));
        weak->leaderboardWaiters_.at(index).clear();
        if(replies.isEmpty())return;
        if(error.isEmpty()&&!leaderboardPeriodCurrent(snapshot,QDateTime::currentSecsSinceEpoch())){
            if(retryExpired){
                // Every caller waiting for this first page must receive the same replacement.
                weak->fetchLeaderboard(request,[weak,identityGeneration,replies=std::move(replies)]
                    (social::Snapshot refreshed,QString refreshError) mutable {
                    for(auto& completion:replies){
                        if(!weak||weak->leaderboardIdentityGeneration_!=identityGeneration)return;
                        completion(refreshed,refreshError);
                    }
                },false);
                return;
            }
            error="The leaderboard period changed while loading. Refresh to try again.";
        }
        if(error.isEmpty()){
            if(namesVerified)weak->updateCachedLeaderboardNames(snapshot.miners,request.window);
            auto& cache=weak->leaderboardCache_.at(index);
            // Two readings of the same period show what the chain just did. After a restart (an update), the last reading
            // saved on disk for this period is the one compared: a record set while Horizon was closed still gets its card.
            std::optional<social::Snapshot> saved;
            if(!cache)saved=social::leaderboard_cache::load(weak->leaderboardCacheDirectory_,weak->leaderboardCacheGenesis_,snapshot.window);
            if(weak->chainCards_.observe(cache?&*cache:saved?&*saved:nullptr,snapshot)){
                weak->saveChainCards();
                if(social::chainCardChannel(weak->currentChannel()))weak->renderChat();
            }
            cache=snapshot;
            cache->access.reset();
            weak->saveLeaderboard(*cache);
            weak->rebuildChainCards();  // names of new miners, from this reading
            if(index==static_cast<int>(social::Window::Day)||index==static_cast<int>(social::Window::AllTime))weak->tellOwnMiners();
            if(weak->pages_[3].filter->currentIndex()==index){
                if(!snapshot.leaderboardWindows.isEmpty())weak->leaderboardWindows_=snapshot.leaderboardWindows;
                else if(weak->leaderboardWindows_.isEmpty())
                    weak->leaderboardWindows_={social::Window::AllTime,social::Window::Day};
            }
        }
        // The node may still be computing the ranking it did not answer in time. Another period asked for at once would
        // wait behind it and hold one more of its sixteen readers, until the wallet and the chat find none left
        // (ALEX, 23 Dec 2026, 3 min 30): the periods read ahead wait a minute.
        if(!error.isEmpty())for(auto& after:weak->leaderboardWarmAfter_)after=qMax(after,QDateTime::currentSecsSinceEpoch()+60);
        for(auto& completion:replies){
            if(!weak||weak->leaderboardIdentityGeneration_!=identityGeneration)return;
            completion(snapshot,error);
        }
        if(weak&&weak->leaderboardIdentityGeneration_==identityGeneration&&
           !weak->leaderboardWarmTimer_.isActive())weak->leaderboardWarmTimer_.start(150);
    };
    services_.read(request,[weak,request,identityGeneration,complete](social::Snapshot snapshot,QString error){
        if(!weak||weak->leaderboardIdentityGeneration_!=identityGeneration)return;
        if(error.isEmpty())error=social::validate(snapshot,request);
        if(!error.isEmpty()){complete({},std::move(error),false);return;}
        weak->resolveLeaderboardNames(std::move(snapshot),[weak,complete](social::Snapshot named,QString nameError){
            if(!weak)return;
            if(nameError==social::leaderboardNameAnchorChanged){complete({},std::move(nameError),false);return;}
            if(!nameError.isEmpty())weak->reuseLeaderboardNames(named);
            complete(std::move(named),{},nameError.isEmpty());
        });
    });
}

// The chain's cards outlive a restart: one file per genesis, beside the saved leaderboard readings.
QString SocialView::chainCardsFile() const{
    if(leaderboardCacheDirectory_.isEmpty()||!social::Identity{leaderboardCacheGenesis_,"public"}.valid())return {};
    return QDir(leaderboardCacheDirectory_).filePath(leaderboardCacheGenesis_+"/chain-cards.json");
}
void SocialView::restoreChainCards(){
    chainCards_.clear();
    if(identity_.valid()&&identity_.genesis!=leaderboardCacheGenesis_)return;
    const auto filename=chainCardsFile();if(filename.isEmpty())return;
    QFile file(filename);if(!file.open(QIODevice::ReadOnly)||file.size()>256*1024)return;
    const auto data=QJsonDocument::fromJson(file.readAll()).object();
    if(data.value("schema")!="PGN_SOCIAL_CHAIN_CARDS_V1"||data.value("genesis")!=leaderboardCacheGenesis_)return;
    chainCards_.restore(data.value("cards").toArray());
}
void SocialView::saveChainCards(){
    const auto filename=chainCardsFile();if(filename.isEmpty()||(identity_.valid()&&identity_.genesis!=leaderboardCacheGenesis_))return;
    const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_SOCIAL_CHAIN_CARDS_V1"},{"genesis",leaderboardCacheGenesis_},
        {"cards",chainCards_.toJson()}}).toJson(QJsonDocument::Compact);
    // Saves leave in order: an older one that ends last never replaces a newer one (Fable audit of lots 141-142).
    static std::atomic<quint64> issued{0},written{0};
    const auto revision=++issued;
    QThreadPool::globalInstance()->start([filename,bytes,revision]{
        if(!QDir().mkpath(QFileInfo(filename).absolutePath()))return;
        QLockFile lock(filename+".lock");if(!lock.tryLock(5000))return;
        if(revision<=written.load())return;
        QSaveFile file(filename);if(!file.open(QIODevice::WriteOnly))return;file.write(bytes);
        if(file.commit())written.store(revision);
    });
}
void SocialView::saveLeaderboard(const social::Snapshot& snapshot){
    if(leaderboardCacheDirectory_.isEmpty()||snapshot.identity.genesis!=leaderboardCacheGenesis_)return;
    leaderboardCacheRevision_=qMax(leaderboardCacheRevision_+1,QDateTime::currentMSecsSinceEpoch());
    QThreadPool::globalInstance()->start([directory=leaderboardCacheDirectory_,genesis=leaderboardCacheGenesis_,
        saved=snapshot,revision=leaderboardCacheRevision_]{
        social::leaderboard_cache::save(directory,genesis,saved,revision);
    });
}

void SocialView::reuseLeaderboardNames(social::Snapshot& snapshot) const{
    const auto index=static_cast<int>(snapshot.window);
    const auto& cached=leaderboardCache_.at(index);
    const auto& current=pages_[3];
    const auto* rows=cached ? &cached->miners :
        current.filter->currentIndex()==index ? &current.miners : nullptr;
    QHash<QString,QString> names;
    if(rows)for(const auto& row:*rows)names.insert(row.id,row.name);
    for(auto& row:snapshot.miners){
        row.name=names.value(row.id,social::publicIdentityDisplayName(row.id));
        if(row.publicIdentity)row.publicIdentity->displayName.clear();
    }
}

void SocialView::updateCachedLeaderboardNames(const QVector<social::Miner>& rows,social::Window window){
    if(!leaderboardNameReader_||rows.isEmpty())return;
    QHash<QString,QString> names;
    for(const auto& row:rows)names.insert(row.id,row.name);
    for(size_t i=0;i<leaderboardCache_.size();++i){
        if(i==static_cast<size_t>(window))continue;
        auto& current=leaderboardCache_.at(i);
        auto saved=current ? current : social::leaderboard_cache::load(
            leaderboardCacheDirectory_,leaderboardCacheGenesis_,static_cast<social::Window>(i));
        if(!saved)continue;
        bool changed=false;
        for(auto& row:saved->miners){
            const auto name=names.constFind(row.id);
            if(name==names.cend()||row.name==*name)continue;
            row.name=*name;
            if(row.publicIdentity)row.publicIdentity->displayName.clear();
            changed=true;
        }
        if(!changed)continue;
        // A restored page can be amended as public data without granting a live session.
        current=saved;
        saved->authenticated=true;
        saveLeaderboard(*saved);
    }
}

void SocialView::resolveLeaderboardNames(social::Snapshot snapshot,social::Services::Reply reply){
    if(!leaderboardNameReader_||!snapshot.leaderboardPeriod||snapshot.miners.isEmpty()){
        reply(std::move(snapshot),{});
        return;
    }
    struct Lookup{
        social::Snapshot snapshot;
        social::Services::Reply reply;
        qsizetype remaining;
        QHash<QString,QString> names;
    };
    QStringList ids;
    for(const auto& row:snapshot.miners)ids.append(row.id);
    constexpr qsizetype batch=100;
    const auto period=*snapshot.leaderboardPeriod;
    const auto job=std::make_shared<Lookup>(Lookup{std::move(snapshot),std::move(reply),(ids.size()+batch-1)/batch,{}});
    const auto reader=leaderboardNameReader_;
    const auto nameTip=leaderboardTipReader_?leaderboardTipReader_():QString{};
    const auto epoch=leaderboardNameEpoch_;
    const QPointer<SocialView> weak(this);
    for(qsizetype offset=0;offset<ids.size()&&weak&&job->reply;offset+=batch){
        const auto group=ids.mid(offset,batch);
        reader(period,group,[weak,job,group,nameTip,epoch](QHash<QString,QString> names,QString error){
            if(!weak||!job->reply)return;
            if(!error.isEmpty()||weak->leaderboardNameEpoch_!=epoch||
               (weak->leaderboardTipReader_&&weak->leaderboardTipReader_()!=nameTip)){
                auto complete=std::exchange(job->reply,{});
                complete(std::move(job->snapshot),error==social::leaderboardNameAnchorChanged
                    ? error : QString("Verified miner names unavailable."));
                return;
            }
            for(const auto& id:group)
                if(social::publicLabel(names.value(id)))job->names.insert(id,names.value(id));
            if(--job->remaining)return;
            for(auto& row:job->snapshot.miners){
                const auto label=job->names.value(row.id);
                row.name=social::publicIdentityDisplayName(row.id,label);
                if(row.publicIdentity)row.publicIdentity->displayName=label;
            }
            auto complete=std::exchange(job->reply,{});
            complete(std::move(job->snapshot),{});
        });
    }
}

void SocialView::warmLeaderboard(){
    if(pages_[3].busy||leaderboardWarmInFlight_||!services_.read||!identity_.valid())return;
    const bool visible=isVisible()&&tabs_->currentIndex()==3;
    if(!visible&&identity_.genesis!=leaderboardCacheGenesis_)return;
    const auto now=QDateTime::currentSecsSinceEpoch();
    const auto active=static_cast<social::Window>(pages_[3].filter->currentIndex());
    for(const auto window:{social::Window::Day,social::Window::Hour,social::Window::Week,
                          social::Window::Month,social::Window::AllTime}){
        const auto index=static_cast<int>(window);
        const auto& cached=leaderboardCache_.at(index);
        if(window==active||!leaderboardWindows_.contains(window)||(!visible&&window!=social::Window::Day&&window!=social::Window::AllTime)||
           !leaderboardWaiters_.at(index).isEmpty()||now<leaderboardWarmAfter_.at(index)||
           (cached&&leaderboardFresh(*cached,now)))continue;
        leaderboardWarmAfter_.at(index)=now+60;
        leaderboardWarmInFlight_=true;
        const QPointer<SocialView> weak(this);
        const auto identityGeneration=leaderboardIdentityGeneration_;
        fetchLeaderboard({social::Section::Miners,identity_,window,{},100,{}},
            [weak,identityGeneration](social::Snapshot,QString){
                if(weak&&weak->leaderboardIdentityGeneration_==identityGeneration)
                    weak->leaderboardWarmInFlight_=false;
            });
        return;
    }
}

// The Chat is read even when another page is open, so a new message lights its channel and the SOCIAL tab.
void SocialView::refresh(){news_->refreshFromService();read(tabs_->currentIndex());if(tabs_->currentIndex()!=0)read(0);}
void SocialView::setLeaderboardNameReader(social::LeaderboardNameReader reader){
    ++leaderboardNameGeneration_;
    ++leaderboardNameEpoch_;
    leaderboardNamesInFlight_=false;
    leaderboardNameReader_=std::move(reader);
    if(leaderboardNameReader_){
        leaderboardNamesTimer_.start();
        refreshLeaderboardNames();
    }else leaderboardNamesTimer_.stop();
}
void SocialView::setLeaderboardTipReader(std::function<QString()> reader){
    leaderboardTipReader_=std::move(reader);
}
void SocialView::setMinerCareerReader(MinerCareerReader reader,std::function<void(const QString&)> openBlock){
    careerReader_=std::move(reader);careerBlock_=std::move(openBlock);readCareer();
}
// Read when the sheet opens and each time the ranking is drawn again: a new Gold of this miner then shows itself.
void SocialView::readCareer(){
    readChain();
    if(careerOf_.isEmpty()||!careerReader_||!pages_[3].ranking)return;
    const auto& rows=pages_[3].miners;const auto miner=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==careerOf_;});
    if(miner==rows.end())return;
    careerReader_(careerOf_,miner->publicIdentity?miner->publicIdentity->signingScripts:QStringList{},
        [guard=QPointer<SocialView>(this),id=careerOf_](std::optional<social::MinerCareer> read){
            if(!guard||id!=guard->careerOf_||!read)return;
            auto now=std::make_shared<const social::MinerCareer>(std::move(*read));const auto was=std::exchange(guard->career_,now);
            const bool found=was&&now->tip>was->tip&&now->golds>was->golds;
            static_cast<LeaderboardTable*>(guard->pages_[3].ranking)->setCareer(id,now,found?was:nullptr,guard->careerSpan_);
        });
    if(careerWith_.isEmpty())return;
    const auto other=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==careerWith_;});
    if(other==rows.end()){compareWith({});return;}   // no longer among the rows shown
    careerReader_(careerWith_,other->publicIdentity?other->publicIdentity->signingScripts:QStringList{},
        [guard=QPointer<SocialView>(this),id=careerOf_,with=careerWith_](std::optional<social::MinerCareer> read){
            if(!guard||id!=guard->careerOf_||with!=guard->careerWith_||!read)return;
            guard->careerOther_=std::make_shared<const social::MinerCareer>(std::move(*read));guard->showCompared();
        });
}
// Another miner beside the one whose sheet is open: its row of the ranking and its Golds of the chain. Nothing: alone again.
void SocialView::compareWith(const QString& id){
    careerWith_=id;careerOther_.reset();
    if(id.isEmpty())showCompared();else readCareer();
}
void SocialView::showCompared(){
    if(!pages_[3].ranking||careerOf_.isEmpty())return;std::shared_ptr<social::MinerProfile> shown;
    const auto& rows=pages_[3].miners;const auto other=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==careerWith_;});
    if(other!=rows.end()&&careerOther_){shown=std::make_shared<social::MinerProfile>(social::minerProfile(*other,0,ownLeaderboardRow(*other),{rows,pages_[3].leaderboardPeriod,{}}));shown->career=careerOther_;}
    static_cast<LeaderboardTable*>(pages_[3].ranking)->setCompared(careerOf_,std::move(shown));
}
void SocialView::setMinerSheet(MinerSheet* sheet,MinedGoldsReader reader){
    delete sheet_;sheet_=sheet;chainReader_=std::move(reader);if(!sheet_)return;
    sheet_->setParent(this);sheet_->onCommand=[this](const QJsonObject& command){sheetCommand(command);};
    sheet_->onReady=[this]{
        static_cast<LeaderboardTable*>(pages_[3].ranking)->setPaged(sheet_->usable());
        chainSent_=0;sheetQuiet_=true;presentSheet();followSheet();};
    sheet_->show();if(isVisible())sheet_->warm();readChain();
}
bool SocialView::event(QEvent* event){
    const bool handled=QWidget::event(event);if(!sheet_)return handled;
    // What changed while the tab was away is shown as it is now, without playing it again.
    if(event->type()==QEvent::Show){sheet_->warm();sheetQuiet_=true;presentSheet();followSheet();}
    if(event->type()==QEvent::Resize||event->type()==QEvent::LayoutRequest)QTimer::singleShot(0,this,[this]{followSheet();});
    return handled;
}
// The last hundred blocks are read again each time: a report that settles late gives its Gold a ticket.
void SocialView::readChain(){
    if(!sheet_||!chainReader_)return;if(chainAsked_){chainAgain_=true;return;}chainAsked_=true;chainAgain_=false;
    const int above=qMax(0,int(chain_.size())-100);
    chainReader_(above,[guard=QPointer<SocialView>(this),above](std::optional<social::MinedGolds> read){
        if(!guard)return;auto& all=guard->chain_;guard->chainAsked_=false;
        if(read){
            if(above&&(above+read->size()<all.size()||read->first().block!=all[above].block)){all.clear();guard->chainSent_=0;guard->readChain();return;}
            int same=above;while(same<all.size()&&same-above<read->size()&&all[same].block==(*read)[same-above].block&&all[same].ticket==(*read)[same-above].ticket&&all[same].rosettes==(*read)[same-above].rosettes)++same;
            if(same<above+read->size()){all.resize(above);all+=*read;guard->chainSent_=qMin(guard->chainSent_,same);guard->presentSheet();}}
        if(guard->chainAgain_)guard->readChain();});
}
void SocialView::presentSheet(){
    if(!sheet_||!sheet_->usable())return;if(careerOf_.isEmpty()){sheet_->present({{"closed",true}});return;}
    auto people=sheetPeople_;bool known=false;
    for(int i=0;i<people.size();++i)if(auto row=people[i].toObject();row["id"]==careerOf_){known=true;
        if(const auto face=SocialFaces::shared().image(row["face"].toString());!face.isNull()){QByteArray bytes;QBuffer out(&bytes);out.open(QIODevice::WriteOnly);face.save(&out,"PNG");row["photo"]="data:image/png;base64,"+QString::fromLatin1(bytes.toBase64());people[i]=row;}}
    if(!known)return;   // the ranking is being read again: the sheet keeps what it shows
    QHash<QString,QString> owners;
    for(const auto& miner:pages_[3].miners)if(miner.publicIdentity)for(const auto& script:miner.publicIdentity->signingScripts)owners.insert(script,miner.id);
    for(const auto& gold:chain_)if(!gold.owner.isEmpty()&&!owners.contains(gold.owner))owners.insert(gold.owner,minerSheetKeyId(gold.owner));
    if(owners!=sheetOwners_){sheetOwners_=owners;chainSent_=0;}
    QJsonObject packet{{"open",careerOf_},{"people",people},{"calm",calmMotion()},{"window",window()->height()}};
    if(!chain_.isEmpty()){
        packet.insert("tip",int(chain_.size()));packet.insert("tipTime",chain_.last().time);
        if(chainSent_<chain_.size()){const auto chain=minerSheetChain(chain_,chainSent_,owners);for(auto it=chain.begin();it!=chain.end();++it)packet.insert(it.key(),it.value());chainSent_=int(chain_.size());}}
    if(std::exchange(sheetQuiet_,false))packet.insert("quiet",true);
    sheet_->present(packet);
}
// The page stands exactly over the ground the table keeps for it, cut at the edges of the table.
void SocialView::followSheet(){
    auto* table=pages_[3].ranking?static_cast<LeaderboardTable*>(pages_[3].ranking):nullptr;if(!sheet_||!table||!sheet_->usable())return;
    const auto rect=table->pageRect();const bool shown=!rect.isEmpty()&&table->isVisible()&&!careerOf_.isEmpty()&&sheetDrawn_==careerOf_;
    if(!shown){sheetAt_=sheetSeen_=QRect();sheetDialog_=false;sheet_->place({},{});return;}
    auto* view=table->viewport();const auto at=view->mapTo(this,QPoint());const QRect all=rect.translated(at),seen=all&QRect(at,view->size())&QWidget::rect();
    if(sheetDialog_)return;   // the page covers the tab; it comes back to its place with the end of the dialog
    sheetAt_=all;sheetSeen_=seen;sheet_->place(all,seen);
}
void SocialView::sheetCommand(const QJsonObject& command){
    const auto action=command["action"].toString();auto* table=static_cast<LeaderboardTable*>(pages_[3].ranking);
    if(action=="drawn"){if(command["id"]==careerOf_&&sheetDrawn_!=careerOf_){sheetDrawn_=careerOf_;followSheet();}}
    else if(action=="height"){if(!careerOf_.isEmpty())table->setPageHeight(command["high"].toInt());}
    else if(action=="wheel"){auto* bar=table->verticalScrollBar();bar->setValue(bar->value()+qRound(command["by"].toDouble()));}
    else if(action=="close"){if(table->expandedRow()>=0)table->toggleProfile(table->expandedRow());table->setFocus();}
    else if(action=="dialog"){if(!sheetSeen_.isEmpty()){sheetDialog_=true;sheet_->cover(sheetAt_,sheetSeen_);}}
    else if(action=="undialog"){sheetDialog_=false;const auto rect=table->pageRect().translated(table->viewport()->mapTo(this,QPoint()));if(rect!=sheetAt_)followSheet();}
    else if(action=="block"){const int height=command["height"].toInt();if(careerBlock_&&height>0&&height<=chain_.size())careerBlock_(chain_[height-1].block);}
    else if(action=="copy")profileAction("copy-id",careerOf_);
    else if(action=="mention"||action=="messages"||action=="link")profileAction(action,careerOf_);
}
void SocialView::setLeaderboardOwnerReader(std::function<void(std::function<void(QString,QString)>)> reader){
    leaderboardOwnerReader_=std::move(reader);
}

static bool matchesLeaderboardOwner(const social::Miner& miner,const QString& operatorOrScript){
    if(operatorOrScript.size()!=44)return miner.id==operatorOrScript;
    if(miner.profileScript==operatorOrScript)return true;
    if(miner.publicIdentity&&miner.publicIdentity->signingScripts.contains(operatorOrScript))return true;
    const auto script=QByteArray::fromHex(operatorOrScript.toLatin1());
    return miner.id==QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
}

bool SocialView::ownLeaderboardRow(const social::Miner& m)const{
    // Your row: the Social profile linked to it, or the identity this Horizon mines with.
    // The chain links a miner to its Social profile (profileScript): a PC that uses the same profile owns that row
    // too, even if it never mined (Alex, 20 Dec 2026: ALEX and WIZZ under one identity), and so does each linked computer.
    return persons_.same(m.socialMemberId,identity_.subject)||persons_.same(m.profileScript,identity_.subject)||(!ownMiningScript_.isEmpty()&&matchesLeaderboardOwner(m,ownMiningScript_));
}

void SocialView::setOwnMinersListener(std::function<void(QVector<social::Miner>)> listener){
    ownMinersListener_=std::move(listener);
    tellOwnMiners();
}

QJsonObject SocialView::ownTotals(social::Window window)const{
    const auto& read=leaderboardCache_.at(static_cast<size_t>(window));
    if(!read)return {};
    std::array<qint64,5> sums{}; // Quint, Gold, Silver, Bronze, Rust
    qint64 tickets=0;bool known=false;
    for(const auto& m:read->miners)if(ownLeaderboardRow(m)){
        if(!m.ticketsValidated.value)return {};
        tickets+=m.ticketsValidated.value->toLongLong();known=true;
        for(size_t tier=0;tier<sums.size();++tier){if(!m.rosettes[tier].value)return {};sums[tier]+=m.rosettes[tier].value->toLongLong();}
    }
    if(!known)return {};
    return {{"mine",tickets},{"found",QJsonArray{sums[0]+sums[1],sums[2],sums[3],sums[4]}}};
}

void SocialView::tellOwnMiners(){
    const auto& today=leaderboardCache_.at(static_cast<size_t>(social::Window::Day));
    if(ownMinersListener_&&today){QVector<social::Miner> own;for(const auto& m:today->miners)if(ownLeaderboardRow(m))own.append(m);ownMinersListener_(own);}
}

QStringList SocialView::ownMinerIdentities()const{
    if(!leaderboardCache_.at(static_cast<size_t>(social::Window::AllTime)))return {};
    QStringList out;
    for(const auto& snapshot:leaderboardCache_)if(snapshot)for(const auto& miner:snapshot->miners){
        if(!ownLeaderboardRow(miner))continue;
        out.append(miner.id);
        if(miner.publicIdentity)for(const auto& script:miner.publicIdentity->signingScripts)
            out.append(QString::fromLatin1(QCryptographicHash::hash(QByteArray::fromHex(script.toLatin1()),QCryptographicHash::Sha256).toHex()));
    }
    out.removeDuplicates();
    return out;
}

void SocialView::setOwnMiningAddress(const QString& address){
    // Only a key-hash script names a leaderboard row (matchesLeaderboardOwner); anything else marks nothing.
    auto script=social::segwitV0Script(address);
    if(script.size()!=44)script.clear();
    if(script==ownMiningScript_)return;
    ownMiningScript_=script;
    if(pages_[3].ranking&&!pages_[3].miners.isEmpty())renderMiners();
}

bool SocialView::revealLeaderboardOperator(const QString& id){
    auto& page=pages_[3];
    auto owner=std::find_if(page.miners.cbegin(),page.miners.cend(),
                            [&](const auto& miner){return matchesLeaderboardOwner(miner,id);});
    // ME on a node that does not mine (ALEX, 19 Dec 2026): its own operator has no row, but the rows of the same
    // identity mined elsewhere (same Social profile or mining address) are "me" too; the best placed is shown.
    if(owner==page.miners.cend())owner=std::find_if(page.miners.cbegin(),page.miners.cend(),
                                                    [&](const auto& miner){return ownLeaderboardRow(miner);});
    if(owner==page.miners.cend())return false;
    for(int row=0;row<page.ranking->rowCount();++row){
        auto* item=page.ranking->item(row,0);
        if(!item||item->data(Qt::UserRole).toString()!=owner->id)continue;
        if(!page.search->text().isEmpty())page.search->clear();
        // Lit long enough to be seen, then as any other row.
        page.ranking->setCurrentItem(item);
        QTimer::singleShot(2500,page.ranking,&QTableWidget::clearSelection);
        page.ranking->scrollToItem(item,QAbstractItemView::PositionAtTop);
        auto* scroll=page.ranking->verticalScrollBar();
        const auto top=scroll->value()+page.ranking->rowViewportPosition(row);
        if(top>scroll->maximum())scroll->setMaximum(top);
        scroll->setValue(top);
        return true;
    }
    return false;
}

void SocialView::jumpToOwnLeaderboardRow(){
    if(!identity_.valid()||!leaderboardOwnerReader_){
        pageState(3,"ready","Connect your mining profile to find your row.");
        return;
    }
    const auto generation=++leaderboardJumpGeneration_;
    const QPointer<SocialView> weak(this);
    leaderboardOwnerReader_([weak,generation](QString id,QString error){
        if(!weak||weak->leaderboardJumpGeneration_!=generation)return;
        if(!error.isEmpty()||!QRegularExpression("^([0-9a-f]{64}|0014[0-9a-f]{40})$").match(id).hasMatch()){
            // A node that never mined has no operator of its own: the rows of its identity mined elsewhere still count.
            if(weak->ownMiningScript_.isEmpty()&&weak->identity_.subject.isEmpty()){
                weak->pageState(3,"ready",error.isEmpty()?QString("Your mining profile has no verified operator."):error);
                return;
            }
            id.clear();
        }
        if(weak->revealLeaderboardOperator(id))return;
        auto& page=weak->pages_[3];
        page.filter->setCurrentIndex(static_cast<int>(social::Window::AllTime));
        if(weak->revealLeaderboardOperator(id))return;
        weak->scanLeaderboardForOwner(id,{social::Section::Miners,weak->identity_,social::Window::AllTime},
                                     weak->leaderboardJumpGeneration_);
    });
}

void SocialView::scanLeaderboardForOwner(const QString& id,social::ReadRequest request,quint64 generation){
    if(leaderboardJumpGeneration_!=generation||!services_.read)return;
    const QPointer<SocialView> weak(this);
    services_.read(request,[weak,id,request,generation](social::Snapshot snapshot,QString error){
        if(!weak||weak->leaderboardJumpGeneration_!=generation||weak->identity_!=request.identity)return;
        if(error.isEmpty())error=social::validate(snapshot,request);
        if(!error.isEmpty()){weak->pageState(3,"error",error);return;}
        const bool found=std::any_of(snapshot.miners.cbegin(),snapshot.miners.cend(),
                                     [&](const auto& miner){return matchesLeaderboardOwner(miner,id)||weak->ownLeaderboardRow(miner);});
        if(found){
            const auto offset=request.cursor.isEmpty()?0:request.cursor.section(':',1,1).toLongLong();
            weak->resolveLeaderboardNames(std::move(snapshot),[weak,id,generation,offset](social::Snapshot named,QString nameError){
                if(!weak||weak->leaderboardJumpGeneration_!=generation)return;
                if(nameError==social::leaderboardNameAnchorChanged){weak->pageState(3,"error",nameError);return;}
                if(!nameError.isEmpty())weak->reuseLeaderboardNames(named);
                auto& page=weak->pages_[3];
                ++page.generation;page.busy=false;page.leaderboardSaved=false;
                weak->present(3,named,false,offset);
                weak->revealLeaderboardOperator(id);
            });
        }else if(!snapshot.nextCursor.isEmpty()){
            auto next=request;next.cursor=snapshot.nextCursor;
            QTimer::singleShot(0,weak,[weak,id,next,generation]{if(weak)weak->scanLeaderboardForOwner(id,next,generation);});
        }else weak->pageState(3,"ready","No row for this profile yet. You mine on another computer? Copy its private profile code, then Import it here: your profile, at the top right.");
    });
}
void SocialView::refreshPublicNames(){
    ++leaderboardNameEpoch_;
    if(tabs_->currentIndex()==3){
        // A confirmed local publish/withdraw can supersede an earlier lookup.
        ++leaderboardNameGeneration_;
        leaderboardNamesInFlight_=false;
        refreshLeaderboardNames();
    }else if(tabs_->currentIndex()==0)read(0);
}
void SocialView::refreshLeaderboardNames(){
    const auto& page=pages_[3];
    if(!leaderboardNameReader_||leaderboardNamesInFlight_||!isVisible()||tabs_->currentIndex()!=3||
       !identity_.valid()||page.busy||!page.leaderboardPeriod||page.miners.isEmpty())return;
    social::Snapshot snapshot;
    snapshot.leaderboardPeriod=page.leaderboardPeriod;
    snapshot.miners=page.miners;
    const auto generation=page.generation;
    const auto request=++leaderboardNameGeneration_;
    const auto index=page.filter->currentIndex();
    leaderboardNamesInFlight_=true;
    const QPointer<SocialView> weak(this);
    resolveLeaderboardNames(std::move(snapshot),[weak,request,generation,index](social::Snapshot named,QString error){
        if(!weak||weak->leaderboardNameGeneration_!=request)return;
        weak->leaderboardNamesInFlight_=false;
        auto& current=weak->pages_[3];
        if(error==social::leaderboardNameAnchorChanged&&current.generation==generation){
            current.leaderboardSaved=true;
            weak->read(3);
            return;
        }
        if(!error.isEmpty()||current.generation!=generation||current.leaderboardPeriod!=named.leaderboardPeriod)return;
        const auto changed=std::mismatch(current.miners.cbegin(),current.miners.cend(),named.miners.cbegin(),named.miners.cend(),
            [](const auto& a,const auto& b){return a.id==b.id&&a.name==b.name;});
        if(changed.first==current.miners.cend()&&changed.second==named.miners.cend())return;
        current.miners=std::move(named.miners);
        weak->updateCachedLeaderboardNames(current.miners,static_cast<social::Window>(index));
        if(auto& cache=weak->leaderboardCache_.at(index);cache&&cache->leaderboardPeriod==current.leaderboardPeriod){
            // Me can show a continuation page without the cached first page.
            if(current.leaderboardRankOffset==0&&cache->miners.size()<=current.miners.size()){
                cache->miners=current.miners.first(cache->miners.size());
                weak->saveLeaderboard(*cache);
            }
        }
        weak->renderMiners();
    });
}
void SocialView::refreshExpiredLeaderboardWindow(qint64 now){
    auto& p=pages_[3];if(!isVisible()||tabs_->currentIndex()!=3||!p.loaded||!p.leaderboardPeriod||!p.leaderboardPeriod->utcStart)return;
    const auto index=p.filter->currentIndex();
    const auto end=social::leaderboardWindowEnd(static_cast<social::Window>(index),*p.leaderboardPeriod->utcStart);
    if(!end||now/1000<*end||now-p.utcRefreshAttemptMs<60000)return;
    p.utcRefreshAttemptMs=now;
    leaderboardCache_.at(index).reset();
    selectLeaderboardWindow(index,false);
}
void SocialView::read(int i,bool more){
    if(i<0||i>=int(pages_.size()))return;
    auto& p=pages_[i];const int total=i==3?p.miners.size():p.entries.size();
    // The conversation goes back past what the screen holds (it then lets its newest rows go), and comes forward again.
    const bool forward=i==0&&more&&p.forward;
    if(!identity_.valid()||!services_.read||p.busy||(more&&!forward&&(p.nextCursor.isEmpty()||(i!=0&&total>=LoadedLimit))))return;
    if(i==3&&!more&&leaderboardWaiters_.at(p.filter->currentIndex()).isEmpty())
        leaderboardRefreshPending_.at(p.filter->currentIndex())=false;
    p.busy=true;const auto generation=++p.generation;
    // Disabling the ranking refresh button moves its focus to the next tab stop, the header.
    // The busy guard already prevents a second request.
    if(i!=3)p.refresh->setEnabled(false);
    p.more->setEnabled(false);
    if(i==3 && p.leaderboardSaved)pageState(i,"saved","Saved ranking · updating…", "Last verified "+stamp(p.observedUtc));
    else pageState(i,"loading",more?"Loading more "+QString(nouns[i])+"…":i==3&&p.loaded?"Updating ranking…":"Loading "+QString(nouns[i])+"…");
    const social::ReadRequest request{static_cast<social::Section>(i),identity_,i==3?static_cast<social::Window>(p.filter->currentIndex()):social::Window::AllTime,forward?p.entries.last().id:more?p.nextCursor:QString{},more?(i==0?100:qMin(100,LoadedLimit-total)):100,i==0?channel_:QString{},i==0?drafts_.readMarks:QMap<QString,qint64>{},forward};
    const QPointer<SocialView> weak(this);
    const auto receive=[weak,i,generation,request,more,forward](social::Snapshot data,QString error,bool namesVerified=false){
        if(!weak)return;auto& p=weak->pages_[i];if(p.generation!=generation||!p.busy||weak->identity_!=request.identity)return;
        p.busy=false;p.refresh->setEnabled(true);
        if(i==3&&weak->leaderboardRefreshPending_.at(static_cast<int>(request.window))){
            QTimer::singleShot(0,weak,[weak,generation]{
                if(weak&&weak->pages_[3].generation==generation)weak->read(3);
            });
        }
        // The channel being read was deleted meanwhile (an owner removed it while this page showed it): the node
        // answers for another one. The page moves there and says why, as Discord does, instead of refusing the answer
        // and staying on a channel nobody can read or write any more.
        if(error.isEmpty()&&i==0&&!more&&!request.channel.isEmpty()&&data.channel!=request.channel&&data.channels&&weak->channel_==request.channel){
            bool still=false,there=false;for(const auto& one:*data.channels){still|=one.id==request.channel;there|=one.id==data.channel;}
            auto moved=request;moved.channel=data.channel;
            if(!still&&there&&social::validate(data,moved).isEmpty()){
                QString name;for(const auto& one:std::as_const(weak->channelData_))if(one.id==request.channel)name=one.name;
                weak->renderChannels(data);weak->selectChannel();
                weak->pages_[0].sendNotice=QString::fromUtf8("#%1 was deleted \u00b7 you are now in another channel").arg(name.isEmpty()?request.channel:name);weak->updateChatSend();return;}}
        if(error.isEmpty()&&(i!=3||more))error=social::validate(data,request);
        if(error.isEmpty()&&i==0&&!data.chatHistoryGeneration.isEmpty()){
            if(more&&p.chatHistoryGeneration!=data.chatHistoryGeneration)error="Chat history source changed; refresh before loading older messages.";
            if(p.chatHistoryGeneration==data.chatHistoryGeneration){QMap<QString,const social::Entry*> prior;for(const auto& entry:p.entries)prior.insert(entry.id,&entry);
                for(const auto& entry:data.entries)if(prior.contains(entry.id)){const auto& old=*prior[entry.id];if(old.authorId!=entry.authorId||(old.body!=entry.body&&!entry.edited)||old.createdUtc!=entry.createdUtc||old.bbcode!=entry.bbcode){error="Chat history contains a conflicting immutable message ID.";break;}}
            }
        }
         if(error.isEmpty()&&more){QSet<QString> ids;if(i==3){if(p.leaderboardPeriod!=data.leaderboardPeriod)error="Leaderboard anchor or UTC interval changed; refresh the ranking.";for(const auto& item:p.miners)ids.insert(item.id);for(const auto& item:data.miners)if(ids.contains(item.id))error="Page overlaps loaded miner identities.";}
            else{for(const auto& item:p.entries)ids.insert(item.id);for(const auto& item:data.entries)if(ids.contains(item.id))error="Page overlaps loaded records.";}
            if(i!=0&&(i==3?p.miners.size()+data.miners.size():p.entries.size()+data.entries.size())>LoadedLimit)error="Loaded data limit reached. Refine the filter or refresh.";}
        if(!error.isEmpty()){
            if(i==0){p.canSend=p.canReact=false;p.sendWhy=error;weak->access_.reset();weak->updateChatSend();}
            // Alex, 22 Dec 2026: a node that answers late is no error to read. The ranking stays, and asks again by itself.
            const bool late=error.startsWith("Core RPC read failed (1):")||error.startsWith("Core RPC read failed (2):")||
                            error.startsWith("Core RPC read failed (4):")||error.startsWith("Core RPC read failed (7):")||
                            error.startsWith("Core RPC read failed (5):"); // 5: our own limit of time was reached
            const bool again=late&&i==3&&!more;
            if(again){const auto why=QString("The node is busy and answers late. Horizon asks again by itself.");
                if(p.leaderboardSaved)weak->pageState(i,"saved","Saved ranking · updating…","Last verified "+stamp(p.observedUtc)+". "+why);
                else weak->pageState(i,"loading",p.loaded?"Updating ranking…":"Loading "+QString(nouns[i])+"…",why);}
            else if(late)weak->pageState(i,"error",QString("The node is busy · ")+(p.loaded?"what was loaded is kept":"use Refresh in a moment"),error);
            else if(i==3 && p.leaderboardSaved)weak->pageState(i,"saved","Saved ranking · refresh unavailable", "Last verified "+stamp(p.observedUtc)+". "+error);
            else weak->pageState(i,"error","Unable to load "+QString(nouns[i])+" · "+(error.startsWith("Core RPC")?QString("the node could not answer"):error.left(130))+(p.loaded?" · previous snapshot retained":" · retry available"),error);
            if(i==0&&weak->chatSaved_)weak->pageState(0,"saved",QString::fromUtf8("Saved messages \u00b7 the node does not answer yet"),error);
            else if(!p.loaded){p.empty->setText("Unable to load "+QString(nouns[i])+". Use Refresh to retry.");p.dataSlot->setCurrentIndex(1);}
            if(again){
                const int tries=weak->leaderboardStartupRetries_;if(tries<2)++weak->leaderboardStartupRetries_;
                const int delay=tries==0?2500:tries==1?8000:30000;
                if(!p.loaded)p.empty->setText("Waiting for verified ranking. Retrying automatically.");
                QTimer::singleShot(delay,weak,[weak,generation]{
                    if(weak&&weak->isVisible()&&weak->tabs_->currentIndex()==3&&
                       weak->pages_[3].generation==generation)weak->read(3);
                });
            }
            weak->filter(i);return;}
        if(i==3&&!more)weak->leaderboardStartupRetries_=0;
        if(i==3&&more&&namesVerified)weak->updateCachedLeaderboardNames(data.miners,request.window);
        p.leaderboardSaved=false;p.cameForward=forward;
        weak->present(i,data,more);
    };
    if(i==3&&!more)fetchLeaderboard(request,receive);
    else if(i==3)services_.read(request,[weak,request,receive,generation](social::Snapshot snapshot,QString error){
        if(!weak||weak->identity_!=request.identity)return;
        if(error.isEmpty())error=social::validate(snapshot,request);
        if(!error.isEmpty()){receive({},std::move(error));return;}
        weak->resolveLeaderboardNames(std::move(snapshot),[weak,receive,request,generation](social::Snapshot named,QString error){
            if(!weak||weak->identity_!=request.identity||weak->pages_[3].generation!=generation)return;
            if(error==social::leaderboardNameAnchorChanged){receive({},std::move(error));return;}
            if(!error.isEmpty())weak->reuseLeaderboardNames(named);
            receive(std::move(named),{},error.isEmpty());
        });
    });
    else services_.read(request,receive);
}
void SocialView::present(int i,const social::Snapshot& received,bool append,qint64 rankOffset){
    std::optional<social::Snapshot> named;if(i!=3){named=received;
        if(i==0&&!append){auto people=social::People::from(*named,identity_.subject,ownCodes_);if(!(people==persons_)){persons_=std::move(people);loadKnownSigners();shareNames();tellOwnMiners();}}
        nameFromChain(*named);}
    const auto& data=named?*named:received;
    if(data.access){const auto error=social::validateAccess(*data.access,identity_);
        if(error.isEmpty())access_=data.access;else access_.reset();}
    if(i==0)chatSaved_=false;
    if(i==0){pages_[0].canSend=data.chatSend&&data.chatSend->allowed;pages_[0].canReact=data.chatReact?data.chatReact->allowed:pages_[0].canSend;pages_[0].reactWhy=data.chatReact?data.chatReact->reason:QString{};pages_[0].sendWhy=data.chatSend?data.chatSend->reason:QString{};if(!append)chatDirectory(data);updateChatSend();}
    auto& p=pages_[i];const bool continuous=i==0&&!data.chatHistoryGeneration.isEmpty()&&p.chatHistoryGeneration==data.chatHistoryGeneration;
    const auto previousCursor=p.nextCursor;const bool historyChanged=i==0&&p.loaded&&!data.chatHistoryGeneration.isEmpty()&&p.chatHistoryGeneration!=data.chatHistoryGeneration;
    const bool cameForward=i==0&&append&&p.cameForward;p.cameForward=false;
    // The history changed, or the reader comes back to the latest messages from far back: what was on screen is let go.
    if(historyChanged||(i==0&&!append&&p.rejoin)){static_cast<SocialChatList*>(p.list)->resetConversation();firstNewId_.clear();p.entries.clear();p.away=p.rejoin=false;}if(i==0)p.chatHistoryGeneration=data.chatHistoryGeneration;
    p.loaded=true;p.observedUtc=data.observedUtc;p.nextCursor=cameForward?previousCursor:data.nextCursor;
     if(i==3){p.leaderboardPeriod=data.leaderboardPeriod;
         const auto window=static_cast<social::Window>(p.filter->currentIndex());
         const auto supported=data.leaderboardWindows.isEmpty()?QVector<social::Window>{social::Window::AllTime,social::Window::Day}:data.leaderboardWindows;
         const QStringList periodIds{"total","today","week","month","hour"};for(int n=0;n<5;++n)if(auto* button=findChild<QPushButton*>("pgn-social-period-"+periodIds[n]))button->setVisible(supported.contains(static_cast<social::Window>(n)));
         static_cast<LeaderboardTable*>(p.ranking)->showLargestGap(data.largestGapSupported);if(ranges_)ranges_->layoutColumns();
         if(data.leaderboardPeriod&&data.leaderboardPeriod->utcStart){const auto start=QDateTime::fromSecsSinceEpoch(*data.leaderboardPeriod->utcStart,Qt::UTC);const auto end=QDateTime::fromSecsSinceEpoch(social::leaderboardWindowEnd(window,*data.leaderboardPeriod->utcStart).value(),Qt::UTC);const auto format=window==social::Window::Hour?QString("yyyy-MM-dd HH:mm"):QString("yyyy-MM-dd");p.windowInfo->setText(start.toString(format)+" → "+end.toString(format)+" · UTC");p.windowInfo->setToolTip("Fixed interval ["+utcDateText(start.toSecsSinceEpoch())+", "+utcDateText(end.toSecsSinceEpoch())+"). Canonical block-header time, not physical execution time. Reports and largest gap: disclosure; audits: first PASSED; validated volume: current qualification episode. Anchor: "+data.leaderboardPeriod->anchor);}
         else{p.windowInfo->clear();p.windowInfo->setToolTip({});}
         if(append)p.miners+=data.miners;else{p.miners=data.miners;p.leaderboardRankOffset=rankOffset;}
         renderMiners();refreshRankedRanges();}
    else{if(i==0&&p.loaded&&!append&&!p.entries.isEmpty()&&!p.away){
            QSet<QString> old;for(const auto& entry:p.entries)old.insert(entry.id);const auto& tail=p.entries.last();bool fresh=false,own=false;
            QString firstFresh;QDateTime firstFreshTime;
            for(const auto& entry:data.entries)if(!old.contains(entry.id)){fresh=true;
                const bool newer=entry.createdUtc>tail.createdUtc||(entry.createdUtc==tail.createdUtc&&entry.id>tail.id),mine=persons_.same(entry.authorId,identity_.subject);
                own|=mine&&newer;
                if(newer&&!mine&&(firstFresh.isEmpty()||entry.createdUtc<firstFreshTime)){firstFresh=entry.id;firstFreshTime=entry.createdUtc;}}
            if(fresh){auto* chat=static_cast<SocialChatList*>(p.list);
                // Reading history: mark where the new messages begin.
                if(!own&&!chat->followingLatest()&&firstNewId_.isEmpty())firstNewId_=firstFresh;
                chat->newMessages(own);}
        }if(continuous&&!append){
            auto merged=p.entries;QSet<QString> ids;for(const auto& entry:merged)ids.insert(entry.id);for(const auto& entry:data.entries)if(!ids.contains(entry.id))merged.append(entry);
            auto* chat=static_cast<SocialChatList*>(p.list);
            // Far back, the rows on screen stay as they are: the latest page waits for the reader to come down.
            if(!p.away&&(merged.size()<=LoadedLimit||chat->followingLatest())){const bool older=!p.entries.isEmpty()&&(data.entries.isEmpty()||p.entries.first().createdUtc<data.entries.first().createdUtc||(p.entries.first().createdUtc==data.entries.first().createdUtc&&p.entries.first().id<data.entries.first().id));p.entries=std::move(merged);if(older)p.nextCursor=previousCursor;}
            else p.nextCursor=previousCursor; // Keep the reader's bounded window; Jump latest requests the current page.
            QMap<QString,QString> labels;
            for(const auto& entry:data.entries)labels.insert(entry.authorId,entry.author);
            if(data.participants)for(const auto& member:*data.participants)labels.insert(member.id,member.name);
            for(auto& entry:p.entries){
                const auto name=labels.constFind(entry.authorId);
                if(name!=labels.cend())entry.author=name.value();
            }
        }else if(append)p.entries+=data.entries;else if(i==0&&p.away)p.nextCursor=previousCursor;else p.entries=data.entries;
        // A message its author corrected takes its new text.
        if(i==0&&!append){QHash<QString,const social::Entry*> fresh;for(const auto& e:data.entries)if(e.edited)fresh.insert(e.id,&e);
            if(!fresh.isEmpty())for(auto& e:p.entries)if(const auto it=fresh.constFind(e.id);it!=fresh.cend()){e.body=(*it)->body;e.edited=true;}}
        // Reactions and link previews follow what the node says now, for the messages of the page it sent; what the reader just asked
        // stays shown until the node says the same.
        if(i==0&&!append){QHash<QString,const social::Entry*> now;for(const auto& e:data.entries)now.insert(e.id,&e);
            for(auto& e:p.entries)if(const auto it=now.constFind(e.id);it!=now.cend()){e.reactions=(*it)->reactions;e.preview=(*it)->preview;}}
        if(i==0&&!reactionsWanted_.isEmpty()){const auto at=QDateTime::currentMSecsSinceEpoch();
            for(auto it=reactionsWanted_.begin();it!=reactionsWanted_.end();)if(it->second<at)it=reactionsWanted_.erase(it);else ++it;
            // Once the node says what the reader asked, the node speaks alone again: if a moderator then takes the
            // reaction down, it leaves this page at once instead of staying until the few seconds have passed.
            if(!append){QHash<QString,const social::Entry*> said;for(const auto& e:data.entries)said.insert(e.id,&e);
                for(auto it=reactionsWanted_.begin();it!=reactionsWanted_.end();){const int cut=int(it.key().indexOf(QChar('\n')));const auto entry=cut>0?said.constFind(it.key().left(cut)):said.cend();bool agreed=false;
                    if(entry!=said.cend()){bool mine=false;if((*entry)->reactions)for(const auto& r:*(*entry)->reactions)if(r.id==it.key().mid(cut+1))mine=r.selected;agreed=mine==it->first;}
                    if(agreed)it=reactionsWanted_.erase(it);else ++it;}}
            for(auto& e:p.entries)showWanted(e);}
        // Messages already on screen follow the decisions too: one removed, or written by someone since banned, leaves;
        // a name takes the colour of its role, a pin shows.
        if(i==0&&data.governance){const auto& rules=*data.governance;const auto room=data.channel;
            p.entries.erase(std::remove_if(p.entries.begin(),p.entries.end(),[&](const social::Entry& e){return !rules.shows(e.id,e.authorId,room,e.createdUtc.toMSecsSinceEpoch());}),p.entries.end());
            for(auto& entry:p.entries){
                entry.nameColor=persons_.color(entry.authorId);if(entry.nameColor.isEmpty())entry.nameColor=rules.nameColor(entry.authorId);
                if(const auto name=persons_.name(entry.authorId);!name.isEmpty())entry.author=name;
                entry.pinned=rules.pinned(room,entry.id);
            }
        }
        std::stable_sort(p.entries.begin(),p.entries.end(),[i](const auto& a,const auto& b){const auto x=i==2&&a.lastActivity.isValid()?a.lastActivity:a.createdUtc,y=i==2&&b.lastActivity.isValid()?b.lastActivity:b.createdUtc;return x==y?a.id<b.id:i==0?x<y:x>y;});
        if(i==0&&p.entries.size()>LoadedLimit){
            // An older page came: the newest rows are let go, and the reader is now away from the latest messages.
            if(append&&!cameForward){p.entries.remove(LoadedLimit,p.entries.size()-LoadedLimit);p.away=true;}
            else{p.entries.remove(0,p.entries.size()-LoadedLimit);p.nextCursor=p.entries.first().id;}}
        if(cameForward){
            // Nothing came: this node no longer holds what follows these rows. The latest page takes their place.
            if(data.entries.isEmpty()){p.rejoin=true;QTimer::singleShot(0,this,[this]{if(pages_[0].rejoin)read(0);});}
            else{p.away=data.newerRemain;static_cast<SocialChatList*>(p.list)->holdPosition();}}
        if(i==0)showAway();
        if(i==0){const QSet<QString> removed(data.removedContent.begin(),data.removedContent.end()),pinned(data.pinnedContent.begin(),data.pinnedContent.end());p.entries.erase(std::remove_if(p.entries.begin(),p.entries.end(),[&](const auto& e){return removed.contains(e.id);}),p.entries.end());for(auto& e:p.entries)e.pinned=pinned.contains(e.id);}
        if(i==0&&!append){
            // A message sent from here leaves the waiting rows once the node shows it.
            for(auto& waiting:pendingMessages_)if(!waiting.publishedId.isEmpty()&&waiting.channel==currentChannel())++waiting.seenReads;
            pendingMessages_=social::unsettled(pendingMessages_,p.entries,identity_.subject,currentChannel());
            // What is on screen has been read.
            if(readingLatest()&&!p.entries.isEmpty()){qint64 latest=0;for(const auto& e:p.entries)latest=qMax(latest,e.createdUtc.toMSecsSinceEpoch());markRead(currentChannel(),latest);}
            if(!p.away)rememberChat();
        }
        renderList(i);if(i==0)static_cast<SocialChatList*>(p.list)->goLive();if((p.detail||p.thread)&&!p.selectedId.isEmpty()){if(i==2&&!append){++p.threadGeneration;p.threadBusy=false;}showDetail(i,true);}}
    p.refresh->setEnabled(identity_.valid()&&bool(services_.read));
    const int total=i==3?p.miners.size():p.entries.size();p.more->setEnabled(!p.nextCursor.isEmpty()&&(i==0||total<LoadedLimit));if(i)p.more->setVisible(!p.nextCursor.isEmpty()&&total<LoadedLimit);
    // The return to the latest messages was asked while another page was on its way.
    if(i==0&&p.rejoin&&!p.busy)QTimer::singleShot(0,this,[this]{if(pages_[0].rejoin&&!pages_[0].busy)read(0);});
    if(i==0&&data.connection){const auto& state=*data.connection;network_->setText(state.networkLabel);network_->setToolTip(safeTip(identity_.genesis));pageState(i,state.connectedPeers?"loaded":"ready",state.connectedPeers?QString("Connected · %1 peer%2").arg(state.connectedPeers).arg(state.connectedPeers==1?"":"s"):"Waiting for a peer connection");}
    else if(i==3 && p.leaderboardSaved)pageState(i,"saved","Saved ranking · "+stamp(data.observedUtc));
    // The node hands the ranking out by validated positions: before its last page, another order only ranks what is here.
    else if(i==3&&p.leaderboardRankOffset>0)pageState(i,"loaded",QString::fromUtf8("Miners %1 to %2 by positions \u00b7 updated %3").arg(p.leaderboardRankOffset+1).arg(p.leaderboardRankOffset+total).arg(data.observedUtc.toLocalTime().toString("HH:mm")));
    else if(i==3&&!p.nextCursor.isEmpty())pageState(i,"loaded",QString::fromUtf8("Ranks among the %1 loaded \u00b7 updated %2").arg(total==1?QString("1 miner"):QString("%1 miners").arg(total)).arg(data.observedUtc.toLocalTime().toString("HH:mm")));
    else pageState(i,total?"loaded":"empty",(total||i==3?"Updated ":"Empty snapshot · ")+data.observedUtc.toLocalTime().toString("HH:mm"));
}
void SocialView::renderMiners(){
    renderMembers(); // the same rows say who is mining
    auto& p=pages_[3];auto values=p.miners;const auto decimal=[](const QString& a,const QString& b){return a.size()!=b.size()?(a.size()<b.size()?-1:1):QString::compare(a,b);};
    const auto counter=[](const social::Miner& m,int col)->const social::Counter&{switch(col){case 1:return m.validatedSearchPositions;case 2:return m.ticketsReported;case 3:return m.ticketsValidated;case 4:return m.validatedAudits;case 11:return m.largestRecordedGap;default:return m.lastActivityHeight;}};
    std::stable_sort(values.begin(),values.end(),[this,&decimal,&counter](const auto& a,const auto& b){int compare=0;
        if(sortColumn_==0)compare=QString::compare(a.name,b.name,Qt::CaseInsensitive);
        else{const auto& x=counter(a,sortColumn_).value;const auto& y=counter(b,sortColumn_).value;if(bool(x)!=bool(y))return bool(x);if(x)compare=decimal(*x,*y);}
        return compare?(sortDescending_?compare>0:compare<0):a.id<b.id;});
    p.ranking->horizontalHeader()->setSortIndicator(sortColumn_,sortDescending_?Qt::DescendingOrder:Qt::AscendingOrder);
    static_cast<LeaderboardTable*>(p.ranking)->beginReading();
    p.ranking->setRowCount(values.size());
    // The sheet under a row compares the miner with the loaded rows and, when
    // already cached, with the other periods. Nothing is fetched for it.
    social::MinerProfileContext profileContext{p.miners,p.leaderboardPeriod,{}};
    for(const auto window:{social::Window::Day,social::Window::Week,social::Window::Month}){
        const auto index=static_cast<size_t>(window);
        if(static_cast<int>(index)==p.filter->currentIndex()||!leaderboardCache_[index])continue;
        const QString label=window==social::Window::Day?"Today":window==social::Window::Week?"This week":"This month";
        profileContext.otherPeriods.append({label,leaderboardCache_[index]->miners});
    }
    QHash<QString,social::MinerProfile> profiles;sheetPeople_={};
    for(int row=0;row<values.size();++row){const auto& m=values[row];
        const bool own=ownLeaderboardRow(m);
        for(int metric=0;metric<7;++metric){const int col=metric==6?11:metric;const auto raw=col?counter(m,col).value.value_or(QString::fromUtf8("—")):m.name;auto* item=new QTableWidgetItem(col?social::leaderboardNumber(raw):raw);if(!col){item->setData(Qt::UserRole,m.id);item->setData(AuthorIdRole,m.socialMemberId);item->setData(LeaderboardFaceRole,m.profileScript.isEmpty()?m.id:m.profileScript);}if(col)item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);item->setData(LeaderboardOwnRole,own);
            const qint64 rank=row+1+(sortColumn_==1&&sortDescending_?p.leaderboardRankOffset:0);  // the node only orders by positions
            item->setData(LeaderboardRankRole,rank);
            if(!col){auto profile=social::minerProfile(m,rank,own,profileContext);if(m.id==careerOf_){profile.career=career_;profile.careerSpan=careerSpan_;}{auto line=minerSheetRow(m,profile,services_.publicNameLink&&m.publicIdentity);line.insert("face",profile.faceSubject);sheetPeople_.append(line);}profiles.insert(m.id,std::move(profile));}
            QString info;if(!col)info=QString(own?"You\n":"")+"Miner identity: "+m.id+"\nGenesis: "+(p.leaderboardSaved?leaderboardCacheGenesis_:identity_.genesis);
            else{const auto& source=counter(m,col).provenance;
                const bool present=bool(counter(m,col).value);
                info=present?"Exact value: "+raw+"\n"+source.source+"\nObserved: "+stamp(source.observedUtc)+"\nGenesis: "+source.genesis:col==11?"Unavailable: "+m.largestGapReason:"Unavailable: no authenticated value supplied. No zero inferred.";}
            if(col==11&&m.largestGapMerit){
                const auto merit=m.largestGapMerit->hundredths;
                const auto label=QString("M%1.%2").arg(merit/100).arg(merit%100,2,10,QChar('0'));
                item->setText(item->text()+QString::fromUtf8(" · ")+label);
                item->setData(LeaderboardMeritRole,merit);
                item->setData(LeaderboardMeritAbove40Role,m.largestGapMerit->above40);
                info.prepend("Merit: "+label+"\n");
            }
            item->setToolTip(safeTip(info));item->setData(Qt::AccessibleDescriptionRole,info);p.ranking->setItem(row,col,item);}
        for(int col=6;col<11;++col){const auto& counted=m.rosettes[col-6];const auto raw=counted.value.value_or(QString::fromUtf8("—"));auto* item=new QTableWidgetItem(raw);item->setTextAlignment(Qt::AlignCenter);item->setData(LeaderboardOwnRole,own);
          if(counted.value&&raw!=QLatin1String("0"))item->setData(LeaderboardInkRole,leaderboardRosetteInk(col-6)); // coloured as in the Top 100 (Alex)
          const QString scope="Recorded discoveries from validated reports; not coin payments. Unique disclosed gaps per operator; only disclosed records (V1 best list limited to100/report). Q is independent of G/S/B/R.";
          const QString info=counted.value?("Exact recorded count: "+raw+"\n"+scope+"\n"+counted.provenance.source+"\nGenesis: "+counted.provenance.genesis):("Unavailable: "+m.rosetteReasons[col-6]+"\n"+scope);
          item->setToolTip(safeTip(info));item->setData(Qt::AccessibleDescriptionRole,info);p.ranking->setItem(row,col,item);}}
    auto* table=static_cast<LeaderboardTable*>(p.ranking);
    table->setProfiles(std::move(profiles),bool(services_.publicNameLink));
    filter(3);table->refreshExpandedProfile();readCareer();showCompared();presentSheet();
    // The same period, sort, search and page, read from the node: only then does a new order mean that somebody was passed.
    table->endReading(QString("%1|%2|%3|%4|%5").arg(p.filter->currentIndex()).arg(sortColumn_).arg(p.leaderboardRankOffset).arg(p.leaderboardSaved||!p.loaded).arg(p.search->text()),
                      sortColumn_,p.loaded&&!p.leaderboardSaved&&sortDescending_&&sortColumn_);
}
void SocialView::profileAction(const QString& action,const QString& id){
    const auto& rows=pages_[3].miners;
    const auto miner=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==id;});
    if(miner==rows.end())return;
    if(action.startsWith("block:")){if(careerBlock_)careerBlock_(action.mid(6));return;}
    if(action.startsWith("span:")){careerSpan_=action.mid(5).toInt();static_cast<LeaderboardTable*>(pages_[3].ranking)->setCareer(id,career_,{},careerSpan_);return;}
    if(action=="alone"){compareWith({});return;}
    if(action=="compare"){
        auto* table=static_cast<LeaderboardTable*>(pages_[3].ranking);auto* menu=new QMenu(this);menu->setObjectName("pgn-social-compare");menu->setAttribute(Qt::WA_DeleteOnClose);
        auto* none=menu->addAction("Nobody",this,[this]{compareWith({});});none->setCheckable(true);none->setChecked(careerWith_.isEmpty());menu->addSeparator();
        for(const auto& row:rows)if(row.id!=id){
            const auto golds=row.rosettes[1].value.value_or("0");
            auto* entry=menu->addAction(QString(SocialDisplayName(row.id,row.name)).replace('&',"&&")+(golds=="0"?QString::fromUtf8(" · no Gold yet"):QString::fromUtf8(" · %1 Golds").arg(social::profileNumber(golds))),this,[this,with=row.id]{compareWith(with);});
            entry->setCheckable(true);entry->setChecked(row.id==careerWith_);entry->setEnabled(golds!="0");}
        menu->setMinimumWidth(table->placeOf("compare").width());menu->popup(table->viewport()->mapToGlobal(table->placeOf("compare").bottomLeft()+QPoint(0,3)));return;}
    if(MinerDetail::handles(action)){MinerDetail::show(this,*miner,social::minerProfile(*miner,0,ownLeaderboardRow(*miner),{rows,pages_[3].leaderboardPeriod,{}}),action,career_,careerOther_,rows,careerWith_,careerBlock_);return;}
    if(action=="copy-id"){QApplication::clipboard()->setText(id);pageState(3,pages_[3].state,"Miner ID copied");return;}
    if(action=="link"){
        if(services_.publicNameLink&&miner->publicIdentity)services_.publicNameLink(identity_,miner->publicIdentity->signingScripts);
        return;
    }
    const auto name=SocialDisplayName(miner->socialMemberId.isEmpty()?miner->id:miner->socialMemberId,miner->name);
    if(action=="messages"){tabs_->setCurrentIndex(0);pages_[0].search->setText(name);pages_[0].search->setFocus();return;}
    if(action=="mention"){
        tabs_->setCurrentIndex(0);auto* draft=pages_[0].draft;
        if(!draft->isEnabled())return;
        auto cursor=draft->textCursor();cursor.movePosition(QTextCursor::End);
        const auto before=draft->toPlainText();
        cursor.insertText((before.isEmpty()||before.back().isSpace()?QString{}:QString(" "))+"@"+name+" ");
        draft->setTextCursor(cursor);draft->setFocus();
    }
}
void SocialView::formatChat(QString tag){auto* editor=static_cast<SocialComposeEdit*>(pages_[0].draft);if(editor->isEnabled())editor->toggle(tag);}
void SocialView::formatDraft(int i,QString tag){
    if(i==0){formatChat(std::move(tag));return;}
    auto* draft=pages_[i].draft;if(!draft->isEnabled())return;
    auto cursor=draft->textCursor();const auto selected=cursor.selectedText().replace(QChar(0x2029),'\n');
    const QString open=social::bbcode::opening(tag),close="[/"+tag+"]";
    const int limit=i==2&&pages_[2].replyMode?4000:social::draftLimit(i);if(draft->toPlainText().size()+open.size()+close.size()>limit){pages_[i].saved->setText("Formatting exceeds the draft source limit");return;}
    const int start=cursor.selectionStart();cursor.beginEditBlock();cursor.insertText(open+selected+close);cursor.endEditBlock();
    cursor.setPosition(start+open.size());if(!selected.isEmpty())cursor.setPosition(start+open.size()+selected.size(),QTextCursor::KeepAnchor);draft->setTextCursor(cursor);
    draft->setFocus();
}

void SocialView::chatDirectory(const social::Snapshot& data){
    QString selfName;if(data.participants)for(const auto& person:*data.participants)if(person.id==identity_.subject){selfName=person.name;break;}
    selfName_=selfName;account_->setText(SocialDisplayName(persons_.of(identity_.subject),selfName));
    accountFace_->setSubject(persons_.of(identity_.subject),selfName);
    const auto oldDraft=chatDraftKey();
    bool protectLegacy=false;
    // An unscoped draft may predate channel-aware storage, or have been
    // typed before the first reply. Keep it in place, even when there is
    // also a separate draft for this room. Nothing is migrated on read.
    if(channel_.isEmpty()&&legacyDraftChannel_.isEmpty()&&!drafts_.sections[0].body.isEmpty()){
        legacyDraftChannel_=data.channel;
        legacyAutoOnly_=drafts_.chats.contains(data.channel);
        protectLegacy=!data.channel.isEmpty()&&(legacyAutoOnly_||drafts_.chats.size()>=16);
    }
    channelTitle_->setProperty("channelId",data.channel);channelTitle_->setText("Conversation");channelDescription_->clear();
    if(protectLegacy||chatDraftKey()!=oldDraft)loadEditor(0);
    renderChannels(data);
    channels_->setToolTip(data.channels?"Only channels supplied by the authenticated service.":"Channel directory unavailable.");
    rules_=data.governance;people_=data.people;
    SocialFaces::shared().set(data.faces,rules_,persons_.heads());
    if(accessDialog_)if(auto* dialog=dynamic_cast<SocialAccessDialog*>(accessDialog_.data()))dialog->setRules(rules_,people_,persons_.heads());
    chatParticipants_=data.participants;renderMembers();
    settleComputers();
}
void SocialView::setOwnComputers(QStringList linked,QStringList left){
    linkedComputers_=std::move(linked);leftComputers_=std::move(left);
    settleComputers();
}
// Only what the shared decisions do not say yet is signed: asked again, after a restart or a refusal, it changes nothing.
void SocialView::settleComputers(){
    namespace gov=social::gov;
    if(computersSaying_||!rules_||!services_.govern||!identity_.valid())return;
    const auto me=identity_.subject;
    const auto standing=[&](const QString& other){const auto* said=rules_->link(me,other);return said&&said->standing;};
    QJsonArray words;
    for(const auto& other:linkedComputers_)if(other!=me&&gov::memberText(other)&&!standing(other))words.append(gov::ops::same(other));
    for(const auto& other:leftComputers_)if(!linkedComputers_.contains(other)&&gov::memberText(other)&&standing(other))words.append(gov::ops::notSame(other));
    const auto now=QDateTime::currentDateTimeUtc();
    if(words.isEmpty()||(computersAgain_.isValid()&&now<computersAgain_))return;
    computersSaying_=true;computersAgain_=now.addSecs(60);
    const QPointer<SocialView> weak(this);
    services_.govern({identity_,QUuid::createUuid().toString(QUuid::WithoutBraces),words,false},[weak](social::GovernResult result){
        if(!weak)return;
        weak->computersSaying_=false;
        if(result.accepted)weak->read(0);
    });
}
void SocialView::nameFromChain(social::Snapshot& data){
    // The node names a person by their own signing script when the display registry has no name for it. The owners of the
    // chat are known by their mining script: the ranking names it (Alex, 24 Dec 2026: "Miner a432...57e6" for three owners).
    loadKnownSigners();const auto miners=signingMiners();
    const auto name=[this,&miners](const QString& script,QString& shown){
        if(const auto known=persons_.name(script);!known.isEmpty()){shown=known;return;}
        if(script.isEmpty()||(!shown.isEmpty()&&shown!=script))return;
        auto found=miners.constFind(script);if(found==miners.cend())found=miners.constFind(persons_.of(script));   // another code of the same person
        if(found!=miners.cend()&&!social::unnamedMiner(found->name,found->id))shown=found->name.left(160);};
    for(auto& entry:data.entries){name(entry.authorId,entry.author);for(auto& reply:entry.replies)name(reply.authorId,reply.author);}
    if(data.participants)for(auto& person:*data.participants)name(person.id,person.name);
    for(auto& person:data.people)name(person.id,person.name);
}
void SocialView::renderMembers(){
    social::MembersInput in;
    in.self=identity_.subject;
    in.aliases=persons_.heads();
    if(chatParticipants_)in.participants=*chatParticipants_;
    if(rules_){
        in.roles.append({"@owner","Owners",social::gov::Top,{},false});
        for(const auto& role:rules_->roles)in.roles.append({role.id,role.name,role.position,{},false});
        QSet<QString> present;
        for(const auto& person:in.participants)present.insert(person.id);
        for(auto person:people_){
            if(present.contains(person.id)||rules_->banned(person.id))continue;
            if(!rules_->owner(person.id)&&rules_->rolesOf(person.id).isEmpty())continue;
            person.presence.clear();
            person.lastMessageMs=0;
            present.insert(person.id);
            in.participants.append(person);
        }
        for(auto& person:in.participants){
            person.roleIds.clear();
            if(rules_->banned(person.id))continue;
            if(rules_->owner(person.id))person.roleIds<<"@owner";
            for(const auto& role:rules_->rolesOf(person.id))person.roleIds<<role.id;
            const auto shade=persons_.color(person.id);in.colors.insert(person.id,shade.isEmpty()?rules_->nameColor(person.id):shade);
        }
    }
    for(auto& person:in.participants){
        if(const auto known=persons_.name(person.id);!known.isEmpty())person.name=known;
        if(rules_&&rules_->owner(person.id))person.name=social::bareName(person.name);
    }
    const auto rows=social::memberRows(in);const int people=social::memberCount(rows);
    memberCount_->setText(chatParticipants_||people?QString::fromUtf8("Members \u00b7 %1").arg(people):QString("Members unavailable"));
    if(rows==memberRows_&&members_->count()==rows.size())return; // nothing moved: keep the rows, the hover and the selection
    const auto selected=members_->currentItem()?members_->currentItem()->data(Qt::UserRole).toString():QString{};
    QSignalBlocker guard(members_);members_->clear();memberRows_=rows;
    for(const auto& row:rows){
        if(row.heading){auto* heading=new QListWidgetItem(QString::fromUtf8("%1 \u2014 %2").arg(row.title).arg(row.count),members_);heading->setFlags(Qt::NoItemFlags);continue;}
        const auto name=SocialDisplayName(row.id,row.name);auto* item=new QListWidgetItem(name+(row.status.isEmpty()?QString{}:"\n"+row.status),members_);
        item->setData(Qt::UserRole,row.id);item->setData(MemberSelfRole,row.self);item->setData(MemberColorRole,row.color);
        item->setToolTip(safeTip(name+"\n"+row.id+(row.status.isEmpty()?QString{}:"\n"+row.status)));
        if(row.id==selected&&!selected.isEmpty())members_->setCurrentItem(item);
    }
}
// ---- A long conversation, as in Discord (Alex, 23 Dec 2026). The screen holds five hundred messages; going back past
// them lets the newest go, coming down again reads them back, and one button returns to the latest messages. ----
void SocialView::readNewer(){auto& p=pages_[0];if(!p.away||p.busy||p.rejoin||p.entries.isEmpty())return;p.forward=true;read(0,true);p.forward=false;}
void SocialView::rejoinLatest(){auto& p=pages_[0];if(!p.away)return;p.rejoin=true;if(!p.busy)read(0);}
void SocialView::showAway(){auto& p=pages_[0];static_cast<SocialChatList*>(p.list)->setAway(p.away);if(p.newer)p.newer->setVisible(p.away);}
bool SocialView::readingLatest()const{return meritThread_<0&&isVisible()&&tabs_->currentIndex()==0&&static_cast<SocialChatList*>(pages_[0].list)->followingLatest();}
int SocialView::unreadTotal()const{return unreadTotal_;}
void SocialView::markRead(const QString& channel,qint64 ms){
    if(channel.isEmpty()||ms<=drafts_.readMarks.value(channel,-1)||loadFailed_)return;
    if(!drafts_.readMarks.contains(channel)&&drafts_.readMarks.size()>=64)return;
    drafts_.readMarks[channel]=ms;dirty_=true;if(!autosave_.isActive())autosave_.start();
}
void SocialView::renderChannels(const social::Snapshot& data,bool saved){
    QSignalBlocker guard(channels_);channelData_=data.channels.value_or(QVector<social::Channel>{});
    // Keep the rows when the directory is the same: only names and counts change.
    int rows=0;
    bool same=true;
    for(const auto& channel:channelData_){
        const auto* existing=channels_->item(rows);
        if(!existing||existing->data(Qt::UserRole).toString()!=channel.id)same=false;
        rows+=channel.id=="records-golds"?4:1;
    }
    if(!same||rows!=channels_->count()){
        channels_->clear();
        for(const auto& channel:channelData_){
            auto* item=new QListWidgetItem(channels_);
            item->setData(Qt::UserRole,channel.id);
            if(channel.id!="records-golds")continue;
            for(int i=0;i<int(social::MeritWindows.size());++i){
                const auto title=social::meritPeriodLabel(social::MeritWindows[i]);
                auto* child=new QListWidgetItem(title,channels_);
                child->setData(ChannelNameRole,title);
                child->setData(ChannelRecordWindowRole,i);
            }
        }
    }
    const bool reading=readingLatest();const qint64 now=QDateTime::currentMSecsSinceEpoch();int total=0;
    for(int row=0,rail=0;row<channelData_.size();++row){
        const auto& channel=channelData_[row];auto* item=channels_->item(rail++);
        const bool records=channel.id=="records-golds";
        // A channel seen for the first time shows what was said there in the last day as new; before 10 Dec 2026 it
        // started read, so a message posted just before Horizon started was never shown (Robert in lounge, Alex).
        if(!saved&&!drafts_.readMarks.contains(channel.id))markRead(channel.id,now-FirstVisitNewWindowMs);
        const bool current=channel.id==data.channel;const int unread=saved||(current&&reading)?0:channel.unread;total+=unread;
        const QString text="#  "+channel.name;if(item->text()!=text)item->setText(text);
        const QString category=row&&channelData_[row-1].category==channel.category?QString{}:channel.category;
        if(item->data(ChannelCategoryRole).toString()!=category)item->setData(ChannelCategoryRole,category);
        if(item->data(ChannelNameRole).toString()!=channel.name)item->setData(ChannelNameRole,channel.name);
        if(item->data(ChannelUnreadRole).toInt()!=unread)item->setData(ChannelUnreadRole,unread);
        item->setToolTip(safeTip(unread>0?QString("%1 · %2 new").arg(channel.description).arg(SocialUnreadLabel(unread)):channel.description));
        if(current){
            auto* selected=records&&meritThread_>=0?channels_->item(rail+meritThread_):item;
            if(channels_->currentItem()!=selected)channels_->setCurrentItem(selected);
            channelTitle_->setText("# "+channel.name);channelDescription_->setText(channel.description);
        }
        if(records)rail+=3;
    }
    showMeritSurface();
    updateMeritRail();
    if(!saved&&total!=unreadTotal_){unreadTotal_=total;if(unreadTotalChanged)unreadTotalChanged(total);}
}
void SocialView::replyToMessage(const QString& id){
    if(!replyBar_)return;
    const social::Entry* original=nullptr;for(const auto& entry:pages_[0].entries)if(entry.id==id&&!id.isEmpty()){original=&entry;break;}
    if(!original){chatReplyId_.clear();replyBar_->hide();return;}
    chatReplyId_=id;const auto text="Replying to "+SocialDisplayName(persons_.of(original->authorId),original->author)+QString::fromUtf8("  \u00b7  ")+social::timelineExcerpt(original->body,120);
    replyFace_->setSubject(persons_.of(original->authorId),original->author);replyLabel_->setText(text);replyLabel_->setToolTip(safeTip(text));replyBar_->show();if(pages_[0].draft->isEnabled())pages_[0].draft->setFocus(Qt::OtherFocusReason);
}
// The link being written: when it is one of a listed site, a line above the box says that its preview will be added
// when the message is sent. Nothing is asked of any site here: a link that is written and never sent is known to
// nobody. The page is asked only once the message is posted (askLinkPreview). No line for any other link, for a link
// whose preview was refused, or when previews are turned off.
void SocialView::linkChanged(){
    if(!linkBar_)return;auto& p=pages_[0];const QString source=static_cast<SocialComposeEdit*>(p.draft)->wireSource();
    const QString first=social::preview::firstLink(source);if(first.isEmpty()||first!=linkDropped_)linkDropped_.clear();
    const bool wanted=linkPreviews_&&services_.linkPreview&&identity_.valid()&&!first.isEmpty()&&first!=linkDropped_&&link_page::trusted(first);
    if(!wanted){link_.reset();showLink();return;}
    if(link_&&link_->url==first)return;
    const auto job=std::make_shared<LinkJob>();job->url=first;link_=job;showLink();
}
void SocialView::showLink(){
    if(!linkBar_)return;
    if(!link_){linkBar_->hide();return;}
    // The site is named as the address really names it, worked out here: no page has been read, and none will be
    // before the message is sent.
    linkLabel_->setText(QString("A preview of %1 will be added when you send.").arg(social::preview::host(link_->url)));
    linkLabel_->setToolTip(safeTip(link_->url+QString("\nWhen you send, Horizon reads this page to build the preview: the site then sees your internet address. Nothing is read before you send.")));linkBar_->show();
}
void SocialView::setLinkPreviews(bool on){
    linkPreviews_=on;QSettings().setValue("social/linkPreviews",on);
    if(on){linkChanged();return;}
    // Turned off: what waited for its message is forgotten, a page being read is cut at once, and one that still
    // answers is not sent.
    link_.reset();linkJobs_.clear();++linkEpoch_;if(services_.linkPreviewStop)services_.linkPreviewStop();showLink();
}
// The message that shows the link is posted: only now is its page asked, so the site sees this computer's address
// for a link that was really sent and never for one that was only written. The preview then follows the message.
void SocialView::askLinkPreview(const QString& url,const QString& channel,const QString& messageId){
    if(!linkPreviews_||!services_.linkPreview||messageId.isEmpty()||!identity_.valid()||!link_page::trusted(url))return;
    const QPointer<SocialView> weak(this);const auto identity=identity_;const int epoch=linkEpoch_;const auto told=std::make_shared<bool>(false);
    services_.linkPreview(url,[weak,url,channel,messageId,identity,epoch,told](std::optional<social::LinkPreview> found){
        if(*told)return;*told=true;
        if(!weak||weak->linkEpoch_!=epoch||weak->identity_!=identity||!found||found->url!=url)return;
        weak->sendLinkPreview(channel,messageId,*found);});
}
// The preview follows its message: a signed message of the same member that answers it (social_link_preview.h).
void SocialView::sendLinkPreview(const QString& channel,const QString& messageId,const social::LinkPreview& found){
    if(!services_.sendChat||messageId.isEmpty()||!identity_.valid())return;const QString text=social::preview::encode(found);if(text.isEmpty())return;
    const QPointer<SocialView> weak(this);const auto identity=identity_;
    services_.sendChat({identity_,channel,QUuid::createUuid().toString(QUuid::WithoutBraces),text,{messageId},true},[weak,identity](social::SendResult result){
        if(!weak||weak->identity_!=identity)return;
        if(result.outcome==social::SendOutcome::Accepted||result.outcome==social::SendOutcome::Posted)weak->read(0);});
}
// A link never opens on a single click: the reader sees the whole address and the site first.
void SocialView::confirmLink(const QString& url){
    if(!social::bbcode::webUrl(url))return;
    for(auto* open:window()->findChildren<QMessageBox*>("pgn-social-link-confirm"))open->close();
    auto* box=new QMessageBox(QMessageBox::NoIcon,"Open link",QString("Open this link in your browser?\n\nIt leaves Horizon.\n\nSite: %1\n\n%2").arg(QUrl(url).host(),url.left(400)),QMessageBox::NoButton,window());
    box->setObjectName("pgn-social-link-confirm");box->setTextFormat(Qt::PlainText);box->setAttribute(Qt::WA_DeleteOnClose);
    auto* open=box->addButton("Open in browser",QMessageBox::AcceptRole);auto* copy=box->addButton("Copy link",QMessageBox::ActionRole);
    box->setDefaultButton(box->addButton(QMessageBox::Cancel));open->setProperty("pgnRole","act");SocialDressQuestion(box);
    const QPointer<SocialView> weak(this);
    connect(open,&QPushButton::clicked,box,[weak,url]{if(weak&&weak->openLink)weak->openLink(QUrl(url));else QDesktopServices::openUrl(QUrl(url));});
    connect(copy,&QPushButton::clicked,box,[url]{QApplication::clipboard()->setText(url);});
    box->open();
}
QString SocialView::currentChannel()const{return channel_.isEmpty()?channelTitle_->property("channelId").toString():channel_;}
QString SocialView::chatDraftKey()const{
    const auto room=currentChannel();
    // An explicit choice can still open a distinct, already keyed draft.
    if(room==legacyDraftChannel_&&(channel_.isEmpty()||!legacyAutoOnly_))return {};
    return room;
}
void SocialView::updateChatSend(){
    auto& p=pages_[0];if(!p.send)return;static_cast<SocialChatList*>(p.list)->setCanEdit(bool(services_.sendChat)&&p.canSend);static_cast<SocialChatList*>(p.list)->setCanReact(bool(services_.sendChat)&&p.canReact);auto* editor=static_cast<SocialComposeEdit*>(p.draft);const auto source=editor->wireSource();const QString channel=currentChannel();
    if(editor->isReadOnly()){
        const QString note=drafts_.chats.contains(channel)
            ?"Older draft · copy it or select this channel to open its own draft."
            :"Older draft · copy it or free one of the 16 channel drafts to edit.";
        p.send->setEnabled(false);p.reason->setText(note);p.reason->setToolTip(note);return;
    }
    const bool connected=bool(services_.sendChat)&&p.canSend&&identity_.valid()&&!channel.isEmpty()&&!loadFailed_;
    // Sending never blocks the box: the message is already in the conversation, the next one can be written.
    const auto error=editor->wireError();p.send->setEnabled(connected&&!source.trimmed().isEmpty()&&error.isEmpty());
    QString reason="Sending unavailable · no authenticated send service connected.";
    if(services_.sendChat){reason=!p.sendWhy.isEmpty()?p.sendWhy:"Sending unavailable · authenticated availability required.";
        if(connected)reason=p.sendNotice.isEmpty()?"Enter to send · Shift+Enter for a new line":p.sendNotice;}
    if(!identity_.valid()&&nodeState_==NodeState::Starting)reason="Sending opens once the node has started.";
    if(!identity_.valid()&&nodeState_==NodeState::Silent)reason="Sending opens again once the node answers.";
    if(!identity_.valid()&&nodeState_==NodeState::Absent)reason="Sending unavailable · the node is not running.";
    if(!error.isEmpty())reason=error;
    p.reason->setText(reason.left(256));p.reason->setToolTip(safeTip(reason));
}
void SocialView::sendChat(){
    auto& p=pages_[0];if(!p.send->isEnabled()||!services_.sendChat)return;
    // Writing from far back in the conversation comes back to its latest messages, where the message will show.
    rejoinLatest();
    auto* editor=static_cast<SocialComposeEdit*>(p.draft);
    const QString source=editor->wireSource(),channel=currentChannel();
    const QString hash=QString::fromLatin1(QCryptographicHash::hash(source.toUtf8(),QCryptographicHash::Sha256).toHex());
    // A message that failed is retried as the same operation, and so is one
    // saved before a restart. Anything else is new, even with the same words:
    // saying "ok" twice is two messages.
    QString requestId;
    for(const auto& waiting:pendingMessages_)if(waiting.channel==channel&&waiting.delivery==social::Delivery::Failed&&waiting.bbcode==source){requestId=waiting.requestId;break;}
    if(requestId.isEmpty()){
        const auto saved=drafts_.chatOperations.value(channel);
        const bool shown=std::any_of(pendingMessages_.cbegin(),pendingMessages_.cend(),[&](const auto& waiting){return waiting.requestId==saved.requestId;});
        if(saved.sourceHash==hash&&!saved.requestId.isEmpty()&&!shown)requestId=saved.requestId;
    }
    if(requestId.isEmpty())requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(!drafts_.chatOperations.contains(channel)&&drafts_.chatOperations.size()>=16){p.sendNotice="Too many messages are waiting. Try again in a moment.";updateChatSend();return;}
    drafts_.chatOperations[channel]={requestId,hash};
    dirty_=true;if(!saveDrafts()){p.sendNotice="Not sent · the message could not be saved on this computer.";updateChatSend();return;}
    // A retry answers what the first attempt answered.
    QStringList parents;if(!chatReplyId_.isEmpty())parents={chatReplyId_};
    else for(const auto& waiting:pendingMessages_)if(waiting.requestId==requestId){parents=waiting.parents;break;}
    const social::SendRequest request{identity_,channel,requestId,source,parents};const auto epoch=sendEpoch_;
    if(window()->focusWidget()==p.send)p.draft->setFocus(Qt::OtherFocusReason);
    // Show it at once, marked as on its way, and free the box for the next message.
    auto row=std::find_if(pendingMessages_.begin(),pendingMessages_.end(),[&](const auto& waiting){return waiting.requestId==requestId;});
    if(row==pendingMessages_.end()){pendingMessages_.append(social::PendingMessage{});row=pendingMessages_.end()-1;}
    row->requestId=requestId;row->channel=channel;row->bbcode=source;row->createdUtc=QDateTime::currentDateTimeUtc();
    row->delivery=social::Delivery::Sending;row->note.clear();row->publishedId.clear();row->seenReads=0;row->parents=parents;replyToMessage({});
    // The link of this message is remembered until the message is posted: its page is asked then, not before. A
    // message sent again after the cross was clicked goes without a preview.
    linkTimer_.stop();linkChanged();
    if(link_&&social::preview::holds(source,link_->url)){if(linkJobs_.size()>=16)linkJobs_.clear();linkJobs_.insert(requestId,link_);}
    else linkJobs_.remove(requestId);
    link_.reset();linkDropped_.clear();showLink();
    p.draft->clear();p.draft->setCurrentCharFormat(QTextCharFormat());p.sendNotice.clear();
    static_cast<SocialChatList*>(p.list)->followPublished();renderChat();updateChatSend();
    const QPointer<SocialView> weak(this);const auto completed=std::make_shared<bool>(false);
    services_.sendChat(request,[weak,request,epoch,completed](social::SendResult result){
        if(!weak||*completed||weak->sendEpoch_!=epoch||weak->identity_!=request.identity)return;auto& page=weak->pages_[0];
        const auto waiting=[&]{return std::find_if(weak->pendingMessages_.begin(),weak->pendingMessages_.end(),[&](const auto& item){return item.requestId==request.requestId;});};
        const auto failed=[&](const QString& note){
            if(const auto row=waiting();row!=weak->pendingMessages_.end()){row->delivery=social::Delivery::Failed;row->note=note;}
            // Hand the words back for a retry, unless something else is already being written.
            auto* editor=static_cast<SocialComposeEdit*>(page.draft);
            if(editor->isEnabled()&&editor->wireSource().isEmpty()&&weak->currentChannel()==request.channel){editor->setWireSource(request.bbcode);weak->draftChanged(0);}
            if(weak->currentChannel()==request.channel)page.sendNotice=note;weak->renderChat();
        };
        if(result.outcome==social::SendOutcome::Waiting&&result.identity==request.identity&&result.channel==request.channel&&result.requestId==request.requestId){
            // Still on its way, not refused: the row stays as it is and the box stays free (Alex, 22 Dec 2026).
            if(const auto row=waiting();row!=weak->pendingMessages_.end()){row->note=result.reason.left(120);weak->renderChat();}
            return;}
        *completed=true;
        if(result.identity!=request.identity||result.channel!=request.channel||result.requestId!=request.requestId){
            failed("Not sent · the answer did not match this message.");
            page.canSend=false;page.sendWhy="Send response scope mismatch · message kept.";weak->updateChatSend();return;}
        if((result.outcome==social::SendOutcome::Accepted||result.outcome==social::SendOutcome::Posted)&&!result.messageId.isEmpty()&&result.messageId.size()<=256){
            if(weak->drafts_.chatOperations.value(request.channel).requestId==request.requestId)weak->drafts_.chatOperations.remove(request.channel);
            if(const auto row=waiting();row!=weak->pendingMessages_.end()){row->delivery=social::Delivery::Published;row->publishedId=result.messageId;row->note.clear();row->seenReads=0;}
            if(const auto job=weak->linkJobs_.take(request.requestId))weak->askLinkPreview(job->url,request.channel,result.messageId);
            weak->dirty_=true;weak->saveDrafts();if(weak->currentChannel()==request.channel)page.sendNotice.clear();
            if(page.send->hasFocus()||page.draft->hasFocus())page.draft->setFocus();
            weak->renderChat();++page.generation;page.busy=false;weak->read(0);
        }else{
            failed(result.outcome==social::SendOutcome::Rejected?"Not sent · "+result.reason.left(150):"Not confirmed yet · Enter tries again. "+result.reason.left(100));
            if(weak->currentChannel()==request.channel)weak->pageState(0,"error",page.sendNotice);
            if(result.reason.contains("401")){page.canSend=false;page.sendWhy="Not sent · "+result.reason.left(150);}}
        weak->updateChatSend();
    });
}
void SocialView::selectChannel(){
    auto* item=channels_->currentItem();if(!item)return;
    const auto window=item->data(ChannelRecordWindowRole);
    const int thread=window.isValid()?window.toInt():-1;
    const QString chosen=thread>=0?QStringLiteral("records-golds"):item->data(Qt::UserRole).toString();
    if(chosen.isEmpty()||(chosen==channel_&&thread==meritThread_))return;
    if(currentChannel()=="records-golds"||chosen=="records-golds"){
        ++searchAsked_;
        seekId_.clear();seekChannel_.clear();
        static_cast<SocialChatList*>(pages_[0].list)->resetConversation();
        pages_[0].search->clear();
    }
    meritThread_=thread;
    if(thread>=0)meritUnread_[thread].clear();
    updateMeritRail();
    if(chosen==channel_){
        showMeritSurface();renderChat();
        return;
    }
    if(dirty_)saveDrafts();static_cast<SocialChatList*>(pages_[0].list)->resetConversation();firstNewId_.clear();replyToMessage({});channel_=chosen;auto& p=pages_[0];p.canReact=false;p.canSend=p.sending=false;p.sendNotice.clear();++p.generation;p.loaded=p.busy=false;p.entries.clear();p.list->clear();p.nextCursor.clear();p.away=p.forward=p.cameForward=p.rejoin=false;showAway();members_->clear();memberRows_.clear();chatParticipants_.reset();memberCount_->setText("Participants loading…");
    p.chatHistoryGeneration.clear();channelTitle_->setProperty("channelId",chosen);channelTitle_->setText(item->text());loadEditor(0);
    // The preview shown above the box was for the draft of the channel just left: this channel's own draft is read anew.
    link_.reset();linkDropped_.clear();showLink();linkTimer_.start();showMeritSurface();renderChat();showSavedChat();read(0);
}
void SocialView::openAccess(QString member,QString channel){
    if(auto* open=dynamic_cast<SocialAccessDialog*>(accessDialog_.data())){
        if(!member.isEmpty())open->openMember(member);else if(!channel.isEmpty())open->openChannel(channel);
        open->raise();open->activateWindow();return;}
    // A window of its own, child of Horizon's window and not of this tab: it wears the house's style, not the chat's.
    auto* dialog=new SocialAccessDialog(identity_,rules_,people_,services_,channel,member,window(),persons_.heads());dialog->setAttribute(Qt::WA_DeleteOnClose);accessDialog_=dialog;
    const QPointer<SocialView> weak(this);dialog->decided=[weak]{if(weak)weak->read(0);};dialog->show();
}
// ---- Deciding from the chat itself. The same rule that judges the network says what is offered here. ----
QString SocialView::refusedDecision(const QJsonObject& decision)const{
    namespace gov=social::gov;
    if(!rules_||!services_.govern||!identity_.valid())return "Not connected to the chat.";
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if(rules_->muted(identity_.subject,now))return "You are timed out.";
    if(const auto shape=gov::opError(decision);!shape.isEmpty())return shape;
    return gov::refusal(*rules_,identity_.subject,decision,qMax(now,rules_->latest+1));
}
void SocialView::confirm(const QString& title,const QString& body,const QString& act,std::function<void()> yes){
    auto* box=new QMessageBox(QMessageBox::NoIcon,title,body,QMessageBox::NoButton,window());box->setObjectName("pgn-social-confirm");box->setTextFormat(Qt::PlainText);box->setAttribute(Qt::WA_DeleteOnClose);
    // What takes something away is red; the colours are set once the buttons are there, so that each gets its own.
    auto* go=box->addButton(act,QMessageBox::AcceptRole);go->setObjectName("pgn-social-confirm-yes");go->setProperty("pgnRole",act.startsWith("Delete")||act.startsWith("Remove")?"danger":"act");
    box->setDefaultButton(box->addButton(QMessageBox::Cancel));SocialDressQuestion(box);connect(go,&QPushButton::clicked,box,[yes=std::move(yes)]{yes();});box->open();
}
void SocialView::askText(const QString& title,const QString& label,const QString& value,int limit,std::function<void(QString)> done){
    // What is asked is written in the window, over the field; the button says what it does.
    auto* box=new QInputDialog(window());box->setObjectName("pgn-social-ask");box->setWindowTitle(title);box->setInputMode(QInputDialog::TextInput);box->setTextValue(value);box->setAttribute(Qt::WA_DeleteOnClose);
    box->setLabelText(QString("<div style='font-size:16px;font-weight:600;color:#e8fffb;'>%1</div><div style='font-size:12px;color:#9db6b9;margin-top:6px;'>%2</div>").arg(title.toHtmlEscaped(),label.toHtmlEscaped()));
    box->setOkButtonText(title.startsWith("New")?QString("Create"):QString("Save"));
    if(auto* buttons=box->findChild<QDialogButtonBox*>())if(auto* go=buttons->button(QDialogButtonBox::Ok)){go->setObjectName("pgn-social-ask-go");go->setProperty("pgnRole","act");}
    box->setStyleSheet(SocialQuestionStyle());if(auto* line=box->findChild<QLineEdit*>())line->setMaxLength(limit);
    connect(box,&QInputDialog::textValueSelected,this,[done=std::move(done)](const QString& text){if(!text.trimmed().isEmpty())done(text.trimmed());});box->open();
}
// Signed by the wallet, then judged by every Horizon. Nothing is shown as done before this node has read it back.
// rehearse: first ask, without signing, what of other members' work could not be kept, and let the reader choose.
// The outline of the Refresh button names what is on its way; it never stays lit by a node that does not answer.
void SocialView::workingOn(const QString& what){
    working_=what;const auto turn=++workingTurn_;const QPointer<SocialView> weak(this);
    QTimer::singleShot(45000,this,[weak,turn]{if(weak)weak->workingDone(turn);});
}
void SocialView::workingDone(quint64 turn){if(turn==workingTurn_)working_.clear();}
void SocialView::decide(QJsonArray decisions,QString doing,bool rehearse){
    if(!services_.govern||decisions.isEmpty()||!identity_.valid())return;
    const QPointer<SocialView> weak(this);const auto identity=identity_;
    pageState(0,"loading",doing+QString::fromUtf8("\u2026"));workingOn(doing+QString::fromUtf8("\u2026"));const auto turn=workingTurn_;
    services_.govern({identity_,QUuid::createUuid().toString(QUuid::WithoutBraces),decisions,rehearse},[weak,identity,decisions,doing,rehearse,turn](social::GovernResult result){
        if(weak)weak->workingDone(turn);
        if(!weak||weak->identity_!=identity)return;
        if(!result.accepted){weak->pageState(0,"denied","Refused · "+result.reason.left(200),result.reason);return;}
        if(!rehearse){weak->pageState(0,"ready",doing+" · done");weak->read(0);return;}
        if(result.lost.isEmpty()){weak->decide(decisions,doing);return;}
        auto lost=result.lost.mid(0,10);if(result.lost.size()>10)lost<<QString("and %1 more").arg(result.lost.size()-10);
        weak->pageState(0,"ready",{});
        weak->confirm("Some decisions cannot be kept","This takes a right away from someone. What that member decided with it is normally kept under your name, but you may not decide the following yourself, so it would be undone:\n\n- "+lost.join("\n- ")+"\n\nContinue?",
                      "Continue",[weak,decisions,doing]{if(weak)weak->decide(decisions,doing);});
    });
}
// One's own message, corrected: the new text is signed like any message and takes the place of the old one in every
// Horizon of this version. Older Horizons show it as a reply to the original.
void SocialView::editMessage(const QString& id,const QString& text,const QString& channel){
    // Where the message is, as in Discord (Alex, 23 Dec 2026): its text becomes a field, with the two ways out under it.
    if(id.isEmpty()||channel!=currentChannel()||!services_.sendChat)return;
    endEdit();chatEditId_=id;chatEditOriginal_=text;chatEditText_=text;
    const int lines=int(text.count(QChar('\n')))+1+int(text.size())/80;
    chatEditHeight_=qBound(52,lines*20+20,196)+24;
    renderChat();
}
// What the reader just asked for a reaction, put on a message as the node will say it a moment later.
void SocialView::showWanted(social::Entry& entry)const{
    for(auto it=reactionsWanted_.cbegin();it!=reactionsWanted_.cend();++it){
        const int cut=it.key().indexOf(QChar('\n'));if(cut<0||it.key().left(cut)!=entry.id)continue;
        const QString emoji=it.key().mid(cut+1);const bool on=it->first;auto list=entry.reactions.value_or(QVector<social::Reaction>{});int found=-1;
        for(int n=0;n<list.size();++n)if(list[n].id==emoji)found=n;
        if(found>=0&&list[found].selected==on)continue;
        if(on){if(found>=0){list[found].selected=true;list[found].count=QString::number(list[found].count.value_or("0").toInt()+1);list[found].label=list[found].label.isEmpty()?QString("You"):"You, "+list[found].label;}
            else if(list.size()<social::ChatReactionKinds)list.append({emoji,"You",QString("1"),true});}
        else if(found>=0){const int left=list[found].count.value_or("1").toInt()-1;if(left<=0)list.remove(found);else{list[found].selected=false;list[found].count=QString::number(left);if(list[found].label.startsWith("You, "))list[found].label.remove(0,5);}}
        if(list.isEmpty())entry.reactions.reset();else entry.reactions=list;}
}
// A reaction shows at once and is signed a moment later, with those that follow: a click and its opposite sign
// nothing, and a run of reactions is one signed message beside the channel instead of one each. The relays keep a
// bounded number of messages for all channels together; this is how reactions take few of those places.
void SocialView::react(const QString& id,const QString& emoji,bool on){
    auto& p=pages_[0];if(id.isEmpty()||id.startsWith("pending:")||id.startsWith("card:")||!services_.sendChat||!social::chatReactionText(emoji)||!SocialMessageDelegate::reactionKnown(emoji))return;
    // A click on a reaction where the reader may not react: nothing changes, and the reason is said.
    if(!p.canReact){if(!p.reactWhy.isEmpty())pageState(0,"denied",p.reactWhy);return;}
    social::Entry* entry=nullptr;for(auto& e:p.entries)if(e.id==id)entry=&e;if(!entry)return;
    bool mine=false;int kinds=0;if(entry->reactions){kinds=entry->reactions->size();for(const auto& r:*entry->reactions)if(r.id==emoji)mine=r.selected;}
    if(mine==on)return;
    // A reaction a moderator just took down from this member would not be counted by anyone for a minute: say so now,
    // instead of showing it for a few seconds and letting it vanish.
    if(on&&rules_&&rules_->reactionRemoved(id,identity_.subject,emoji,QDateTime::currentMSecsSinceEpoch())){pageState(0,"denied",QString::fromUtf8("A moderator removed this reaction of yours \u00b7 you can put it back in a minute"));return;}
    if(on&&!mine&&kinds>=social::ChatReactionKinds){bool known=false;for(const auto& r:*entry->reactions)known|=r.id==emoji;if(!known){pageState(0,"denied",QString::fromUtf8("This message already has %1 different reactions").arg(social::ChatReactionKinds));return;}}
    const QString key=id+QChar('\n')+emoji;reactionsWanted_.insert(key,{on,QDateTime::currentMSecsSinceEpoch()+20000});showWanted(*entry);renderChat();
    const auto room=currentChannel();int count=0;
    {auto& waiting=reactionsToSend_[room];bool undone=false;
     for(int n=0;n<waiting.size();++n)if(waiting[n].message==id&&waiting[n].emoji==emoji){waiting.remove(n);undone=true;break;}   // the opposite of what waits: nothing to sign
     if(!undone)waiting.append({id,emoji,on});count=int(waiting.size());}
    if(count==0)reactionsToSend_.remove(room);
    const auto now=QDateTime::currentMSecsSinceEpoch();if(reactSince_==0)reactSince_=now;
    if(reactionsToSend_.isEmpty()){reactTimer_.stop();reactSince_=0;}
    else if(count>=social::ChatReactionMarks||now-reactSince_>=4000)flushReactions();
    else reactTimer_.start();
}
void SocialView::flushReactions(){
    reactTimer_.stop();reactSince_=0;const auto all=reactionsToSend_;reactionsToSend_.clear();
    if(!services_.sendChat||!identity_.valid())return;
    for(auto it=all.cbegin();it!=all.cend();++it){
        if(it->isEmpty())continue;
        const QPointer<SocialView> weak(this);const auto identity=identity_;const auto marks=*it;
        services_.sendChat({identity_,it.key(),QUuid::createUuid().toString(QUuid::WithoutBraces),social::chatReactionsText(marks),{},true},[weak,identity,marks](social::SendResult result){
            if(!weak||weak->identity_!=identity||result.outcome==social::SendOutcome::Waiting)return;
            if(result.outcome==social::SendOutcome::Rejected||result.outcome==social::SendOutcome::Uncertain){
                // Not sent: every message shows again what it showed before the click, also one the node's latest
                // page no longer covers (it would otherwise keep the reaction, on this page alone, until the channel is read again).
                for(const auto& mark:marks){const QString key=mark.message+QChar('\n')+mark.emoji;weak->reactionsWanted_.insert(key,{!mark.on,0});
                    for(auto& e:weak->pages_[0].entries)if(e.id==mark.message)weak->showWanted(e);
                    weak->reactionsWanted_.remove(key);}
                weak->renderChat();
                weak->pageState(0,"denied",QString::fromUtf8("Reaction not sent \u00b7 ")+result.reason.left(160),result.reason);}
            weak->read(0);});}
}
void SocialView::toggleReaction(const QString& id,const QString& emoji){
    for(const auto& e:std::as_const(pages_[0].entries))if(e.id==id){bool mine=false;if(e.reactions)for(const auto& r:*e.reactions)if(r.id==emoji)mine=r.selected;react(id,emoji,!mine);return;}
}
void SocialView::pickReaction(const QString& id,const QRect& spot){
    if(id.isEmpty()||!services_.sendChat||!pages_[0].canReact)return;
    auto* picker=static_cast<SocialEmojiPicker*>(findChild<QFrame*>("pgn-social-emoji-picker"));if(!picker)picker=new SocialEmojiPicker(this);
    picker->picked=[this,id](const QString& text){react(id,text.trimmed(),true);};
    picker->openNear(pages_[0].list->viewport(),spot);
}
// Leaves the correction without saving it.
void SocialView::endEdit(){
    if(chatEditId_.isEmpty())return;
    chatEditId_.clear();chatEditOriginal_.clear();chatEditText_.clear();chatEditHeight_=0;renderChat();
    if(pages_[0].draft->isEnabled())pages_[0].draft->setFocus(Qt::OtherFocusReason);
}
// The corrected text is signed like any message and takes the place of the old one in every Horizon of this version.
// Older Horizons show it as a reply to the original.
void SocialView::saveEdit(){
    if(chatEditId_.isEmpty()||!services_.sendChat)return;
    const QString next=chatEditText_.trimmed(),id=chatEditId_,was=chatEditOriginal_.trimmed(),room=currentChannel();
    if(next.size()>3900){pageState(0,"denied",QString::fromUtf8("Not saved \u00b7 the message is too long"));return;}
    endEdit();if(next.isEmpty()||next==was)return;
    const QPointer<SocialView> weak(this);const auto identity=identity_;pageState(0,"loading",QString::fromUtf8("Saving your edit\u2026"));
    services_.sendChat({identity_,room,QUuid::createUuid().toString(QUuid::WithoutBraces),social::chatEditMark()+next,{id}},[weak,identity](social::SendResult result){
        if(!weak||weak->identity_!=identity||result.outcome==social::SendOutcome::Waiting)return;
        if(result.outcome==social::SendOutcome::Rejected||result.outcome==social::SendOutcome::Uncertain){weak->pageState(0,"denied",QString::fromUtf8("Edit not saved \u00b7 ")+result.reason.left(160),result.reason);return;}
        weak->pageState(0,"ready","Message edited");weak->read(0);});
}
namespace {
// The field of a correction: Enter saves, Shift+Enter makes a new line, Escape leaves.
class InlineEdit final:public SocialComposeEdit {
public:
    std::function<void()> save,cancel;
protected:
    void keyPressEvent(QKeyEvent* event)override{
        if(event->key()==Qt::Key_Escape){if(cancel)cancel();return;}
        if((event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter)&&!(event->modifiers()&Qt::ShiftModifier)){if(save)save();return;}
        SocialComposeEdit::keyPressEvent(event);
    }
};
}
// Puts the field over the row being corrected, and takes it away when the correction is over. The delegate keeps the
// room for it (TimelineRow::editing) and the list moves it with its row.
void SocialView::placeEdit(){
    auto* list=pages_[0].list;QListWidgetItem* row=nullptr;
    if(!chatEditId_.isEmpty())for(int i=0;i<list->count();++i)if(list->item(i)->data(Qt::UserRole).toString()==chatEditId_){row=list->item(i);break;}
    if(editHost_&&(!row||list->itemWidget(row)!=editHost_)){
        for(int i=0;i<list->count();++i)if(list->itemWidget(list->item(i))==editHost_){list->removeItemWidget(list->item(i));break;}
        editHost_.clear();
    }
    if(!row||editHost_)return;
    int top=34;
    if(auto* delegate=dynamic_cast<SocialMessageDelegate*>(list->itemDelegate())){
        QStyleOptionViewItem option;option.rect=list->visualItemRect(row);
        top=delegate->bodyOrigin(option,list->model()->index(list->row(row),0)).y()-option.rect.top();}
    // Nothing of its own behind the field: the picture and the name of the author stay drawn by the row under it.
    auto* host=new QWidget;host->setObjectName("pgn-social-inline-edit-host");host->setStyleSheet("QWidget#pgn-social-inline-edit-host{background:transparent;}");
    auto* box=new QVBoxLayout(host);box->setContentsMargins(SocialMessageMetrics::TextLeft-9,qMax(0,top-6),SocialMessageMetrics::Right,2);box->setSpacing(1);
    auto* field=new InlineEdit;field->setObjectName("pgn-social-inline-edit");field->setAccessibleName("Edit your message");field->setFrameShape(QFrame::NoFrame);
    field->setStyleSheet(SocialDark::qss("QPlainTextEdit{background:@Surface;color:@Text;border:1px solid @BorderStrong;border-radius:8px;padding:4px 7px;selection-background-color:@Selected;selection-color:@Text;}QPlainTextEdit:focus{border-color:@Accent;}"));
    {QFont face("Segoe UI");face.setPixelSize(SocialMessageMetrics::BodyPixels);field->setFont(face);field->document()->setDefaultFont(face);}   // the font of the message it stands for
    field->setWireSource(chatEditText_);
    auto* hint=new QLabel;hint->setObjectName("pgn-social-inline-edit-hint");hint->setTextFormat(Qt::RichText);hint->setFixedHeight(18);
    const QString link=QStringLiteral("<a href=\"%2\" style=\"color:%1;text-decoration:none;\">%2</a>").arg(SocialDark::css(SocialDark::Link));
    hint->setText("escape to "+link.arg("cancel")+QString::fromUtf8(" \u00b7 enter to ")+link.arg("save"));
    hint->setStyleSheet(SocialDark::qss("QLabel{color:@TextMuted;font:12px \"Segoe UI\";background:transparent;}"));
    box->addWidget(field,1);box->addWidget(hint);
    connect(field,&QPlainTextEdit::textChanged,this,[this,field]{chatEditText_=field->wireSource();});
    // Not at once: both ways out take the field away, and they are called from inside it.
    const auto later=[this](bool save){QTimer::singleShot(0,this,[this,save]{if(save)saveEdit();else endEdit();});};
    field->save=[later]{later(true);};field->cancel=[later]{later(false);};
    connect(hint,&QLabel::linkActivated,this,[later](const QString& chosen){later(chosen=="save");});
    editHost_=host;list->setItemWidget(row,host);
    auto cursor=field->textCursor();cursor.movePosition(QTextCursor::End);field->setTextCursor(cursor);field->setFocus(Qt::OtherFocusReason);
}
// The member's own profile picture. The file is only named here: the service reads it, cuts it to a square and
// reduces it away from the interface, then signs and sends it. Every computer of this identity then shows it.
void SocialView::publishProfilePicture(QByteArray jpeg, bool remove, std::function<void(bool, QString)> done) {
    if(!identity_.valid() || !services_.setFace){
        done(false, "Connect to Social to change your profile picture.");
        return;
    }
    const QPointer<SocialView> weak(this);
    const auto identity=identity_;
    services_.setFace({identity,QUuid::createUuid().toString(QUuid::WithoutBraces),{},remove,std::move(jpeg)},
        [weak,identity,done=std::move(done)](social::FaceResult result){
            if(!weak||weak->identity_!=identity){done(false,"The chat connection changed.");return;}
            if(result.accepted){
                if(result.faces)SocialFaces::shared().set(result.faces,weak->rules_,weak->persons_.heads());
                weak->read(0);
            }
            done(result.accepted,result.reason);
        });
}
// What may be done about a member, in a menu: only what this identity may decide, as in Discord.
void SocialView::memberActions(QMenu* menu,const QString& member,const QString& name){
    namespace gov=social::gov;
    if(!rules_||!gov::memberText(member))return;
    const auto rules=rules_;const auto me=identity_.subject;const auto now=QDateTime::currentMSecsSinceEpoch();const auto who=name.left(40);
    if(member!=me&&!rules->owner(member)){
        if(refusedDecision(gov::ops::timeout(member,now,now+60000)).isEmpty()){
            if(rules->muted(member,now)){auto* end=menu->addAction("End timeout");connect(end,&QAction::triggered,this,[this,member,who]{decide({social::gov::ops::lift(member,false)},"Ending the timeout of "+who);});}
            else{auto* quiet=menu->addMenu("Time out "+who);quiet->setObjectName("pgn-social-timeout-menu");
                for(const auto& choice:QList<QPair<QString,qint64>>{{"60 seconds",60},{"5 minutes",300},{"10 minutes",600},{"1 hour",3600},{"1 day",86400},{"1 week",604800}}){
                    auto* entry=quiet->addAction(choice.first);const qint64 length=choice.second*1000;
                    connect(entry,&QAction::triggered,this,[this,member,who,length]{const auto at=QDateTime::currentMSecsSinceEpoch();decide({social::gov::ops::timeout(member,at,at+length)},"Timing out "+who);});}}
        }
        if(rules->bans.contains(member)){if(refusedDecision(gov::ops::lift(member,true)).isEmpty()){auto* lift=menu->addAction("Lift ban");connect(lift,&QAction::triggered,this,[this,member,who]{decide({social::gov::ops::lift(member,true)},"Lifting the ban of "+who);});}}
        else if(refusedDecision(gov::ops::ban(member,{},now)).isEmpty()){auto* ban=menu->addAction("Ban "+who+QString::fromUtf8("\u2026"));ban->setObjectName("pgn-social-ban-member");
            connect(ban,&QAction::triggered,this,[this,member,who]{auto* box=SocialBanQuestion(window(),who,[this,member,who](bool purge){
                    const auto at=QDateTime::currentMSecsSinceEpoch();QJsonArray decisions{social::gov::ops::ban(member,{},at)};if(purge)decisions.append(social::gov::ops::wipe(member,at));decide(decisions,"Banning "+who);});
                box->setStyleSheet(SocialQuestionStyle());box->open();});}
        if(rules->wipes.contains(member)&&refusedDecision(gov::ops::restore(member)).isEmpty()){auto* back=menu->addAction("Restore their deleted messages");connect(back,&QAction::triggered,this,[this,member,who]{decide({social::gov::ops::restore(member)},"Restoring the messages of "+who);});}
    }
    if(!rules->owner(member)){
        QMenu* held=nullptr;
        for(const auto& role:rules->orderedRoles()){
            if(role.id=="everyone")continue;const bool has=rules->grants.value(member).contains(role.id);
            const auto decision=has?gov::ops::revoke(member,role.id):gov::ops::grant(member,role.id);if(!refusedDecision(decision).isEmpty())continue;
            if(!held){held=menu->addMenu("Roles");held->setObjectName("pgn-social-roles-menu");}
            auto* entry=held->addAction(role.name);entry->setCheckable(true);entry->setChecked(has);
            const auto label=(has?"Taking the role ":"Giving the role ")+role.name;
            connect(entry,&QAction::triggered,this,[this,decision,label,has]{decide({decision},label,has);});
        }
    }
    const auto removal=socialPortraitRemoval(*rules,me,member,now);
    if(removal&&(removal->own?bool(services_.setFace):bool(services_.govern))){
        auto* down=menu->addAction("Remove profile picture");down->setObjectName("pgn-social-remove-face");
        const auto caption=SocialDisplayName(member,name).left(60);
        connect(down,&QAction::triggered,this,[this,member,caption,removal,me]{
            confirm("Profile picture","Remove the profile picture of "+caption+"?","Remove",
                [this,member,caption,removal,me]{
                    if(!rules_||me!=identity_.subject||
                       socialPortraitRemoval(*rules_,me,member,QDateTime::currentMSecsSinceEpoch())!=removal)return;
                    if(removal->own)publishProfilePicture({},true,[](bool,const QString&){});
                    else decide({gov::ops::removeFace(removal->signer,removal->published)},"Removing the profile picture of "+caption);
                });
        });
    }else if(member!=me&&rules_->faceless.contains(member)&&refusedDecision(gov::ops::allowFace(member)).isEmpty()){
            auto* back=menu->addAction("Show their profile picture again");
            connect(back,&QAction::triggered,this,[this,member,name]{decide({social::gov::ops::allowFace(member)},"Showing again the profile picture of "+SocialDisplayName(member,name).left(60));});
    }
    auto* settings=menu->addAction(QString::fromUtf8("Member settings\u2026"));connect(settings,&QAction::triggered,this,[this,member]{openAccess(member);});
}
// The rail's menu: creating, renaming, ordering and deleting channels and categories, for who may; for everyone
// else, what it always offered.
void SocialView::channelMenu(const QPoint& pos){
    namespace gov=social::gov;
    auto* item=channels_->itemAt(pos);if(item&&item->data(ChannelRecordWindowRole).isValid())return;
    const QString id=item?item->data(Qt::UserRole).toString():QString{};
    auto* menu=SocialMenu(this);menu->setObjectName("pgn-social-channel-menu");menu->setProperty("socialSurface",true);menu->setToolTipsVisible(true);
    const auto rules=rules_;const bool manager=rules&&services_.govern&&identity_.valid()&&rules->has(identity_.subject,gov::perm::Channels)&&!rules->muted(identity_.subject,QDateTime::currentMSecsSinceEpoch());
    const bool known=rules&&rules->rooms.contains(id);const auto room=known?rules->rooms.value(id):gov::Room{};
    const auto offer=[&](QMenu* where,const QString& text,const QString& no,std::function<void()> run){auto* entry=where->addAction(text);entry->setEnabled(no.isEmpty());entry->setToolTip(no.isEmpty()?QString{}:safeTip(no));connect(entry,&QAction::triggered,this,std::move(run));return entry;};
    if(manager){
        const auto category=known&&!gov::looseRoom(*rules,room)?room.category:QString{};
        offer(menu,QString::fromUtf8("New channel\u2026"),rules->rooms.size()>=gov::MaxRooms?QString("There are already as many channels as the chat allows."):QString{},[this,category]{askText("New channel","Name of the channel",{},32,[this,category](QString name){
            if(!rules_)return;const auto fresh=social::gov::newRoom(*rules_,name,category);if(fresh.id.isEmpty()){pageState(0,"denied","Refused · choose another name");return;}decide({social::gov::ops::room(fresh)},"Creating #"+name);});});
        offer(menu,QString::fromUtf8("New category\u2026"),rules->categories.size()>=gov::MaxCategories?QString("There are already as many categories as the chat allows."):QString{},[this]{askText("New category","Name of the category",{},32,[this](QString name){
            if(!rules_)return;const auto fresh=social::gov::newCategory(*rules_,name);if(fresh.id.isEmpty()){pageState(0,"denied","Refused · choose another name");return;}decide({social::gov::ops::category(fresh)},"Creating the category "+name);});});
        if(known){
            menu->addSeparator();
            offer(menu,QString::fromUtf8("Rename\u2026"),{},[this,room]{askText("Rename channel","Name of the channel",room.name,32,[this,room](QString name){auto next=room;next.name=name;decide({social::gov::ops::room(next)},"Renaming to #"+name);});});
            offer(menu,QString::fromUtf8("Edit topic\u2026"),{},[this,room]{askText("Channel topic","What this channel is for",room.topic,120,[this,room](QString topic){auto next=room;next.topic=topic;decide({social::gov::ops::room(next)},"Saving the topic");});});
            const auto up=gov::moveRoom(*rules,id,-1),down=gov::moveRoom(*rules,id,1);
            offer(menu,"Move up",up.isEmpty()?QString("Already the first."):QString{},[this,up]{decide(up,"Moving the channel");});
            offer(menu,"Move down",down.isEmpty()?QString("Already the last."):QString{},[this,down]{decide(down,"Moving the channel");});
            if(!rules->categories.isEmpty()){auto* to=menu->addMenu("Move to");to->setObjectName("pgn-social-move-menu");
                const auto place=[&](const QString& text,const QString& target){offer(to,text,target==category?QString("It is already there."):QString{},[this,room,target]{if(!rules_)return;auto next=room;next.category=target;next.position=social::gov::newRoom(*rules_,room.name,target).position;decide({social::gov::ops::room(next)},"Moving the channel");});};
                place("No category",{});for(const auto& each:rules->orderedCategories())place(each.name,each.id);}
            if(!room.feed)offer(menu,QString::fromUtf8("Who writes and reacts here\u2026"),{},[this,id]{openAccess({},id);});
            if(!category.isEmpty()){const auto group=rules->categories.value(category);auto* sub=menu->addMenu("Category "+group.name.left(24));sub->setObjectName("pgn-social-category-menu");
                offer(sub,QString::fromUtf8("Rename\u2026"),{},[this,group]{askText("Rename category","Name of the category",group.name,32,[this,group](QString name){auto next=group;next.name=name;decide({social::gov::ops::category(next)},"Renaming the category");});});
                const auto earlier=gov::moveCategory(*rules,category,-1),later=gov::moveCategory(*rules,category,1);
                offer(sub,"Move up",earlier.isEmpty()?QString("Already the first."):QString{},[this,earlier]{decide(earlier,"Moving the category");});
                offer(sub,"Move down",later.isEmpty()?QString("Already the last."):QString{},[this,later]{decide(later,"Moving the category");});
                offer(sub,QString::fromUtf8("Delete category\u2026"),{},[this,group]{confirm("Delete category","Delete the category \""+group.name+"\"?\n\nIts channels are kept: they go back above the categories.","Delete category",[this,group]{decide({social::gov::ops::removeCategory(group.id)},"Deleting the category");});});}
            menu->addSeparator();
            offer(menu,QString::fromUtf8("Delete channel\u2026"),refusedDecision(gov::ops::removeRoom(id)),[this,room]{confirm("Delete channel","Delete the channel #"+room.name+"?\n\nIt leaves the list of every Horizon of this version. Its messages are not erased from the machines that already hold them, and older Horizons keep showing the channel.",
                "Delete channel",[this,room]{decide({social::gov::ops::removeRoom(room.id)},"Deleting #"+room.name);});});
        }
        menu->addSeparator();
    }
    if(!id.isEmpty()){auto* copy=menu->addAction("Copy channel ID");connect(copy,&QAction::triggered,this,[id]{QApplication::clipboard()->setText(id);});}
    auto* settings=menu->addAction(QString::fromUtf8("Chat settings\u2026"));connect(settings,&QAction::triggered,this,[this]{openAccess();});
    connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);menu->popup(channels_->viewport()->mapToGlobal(pos.x()<0?QPoint(20,20):pos));
}
void SocialView::contextMenu(int i,const QPoint& pos,bool reading,QString post){
    auto& p=pages_[i];QString content,id,member,parent;bool replyTarget=false;QWidget* target=p.list?static_cast<QWidget*>(p.list):static_cast<QWidget*>(p.ranking);QPoint point=pos;
    if(i==3){auto* item=p.ranking->itemAt(pos);if(!item)item=p.ranking->currentItem();if(!item)return;const int row=item->row();content=p.ranking->item(row,0)->text();id=p.ranking->item(row,0)->data(Qt::UserRole).toString();member=p.ranking->item(row,0)->data(AuthorIdRole).toString();}
    else if(i==2&&reading){target=p.thread;id=p.selectedId;const auto selected=post.isEmpty()?p.thread->selectedPost():post;for(const auto& entry:p.entries)if(entry.id==id){content=entry.body;member=entry.authorId;if(!selected.isEmpty()&&selected!=id)for(const auto& reply:entry.replies)if(reply.id==selected){parent=id;id=reply.id;content=reply.body;member=reply.authorId;replyTarget=true;}}}
    else{auto* item=reading?p.list->currentItem():p.list->itemAt(pos);if(!item)item=p.list->currentItem();if(!item)return;id=item->data(Qt::UserRole).toString();content=item->data(BodyRole).toString();member=item->data(AuthorIdRole).toString();if(reading)target=p.detail;}
    auto* menu=SocialMenu(this);menu->setObjectName("pgn-social-context-"+QString::number(i));menu->setProperty("socialSurface",true);
    if(i==0&&id.startsWith("card:")){ // a fact from the chain: nothing to answer, moderate or remove
        const auto words=p.list->currentItem()?p.list->currentItem()->text():QString{};auto* copy=menu->addAction("Copy text");connect(copy,&QAction::triggered,this,[words]{QApplication::clipboard()->setText(words);});
        connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);if(point.x()<0||point.y()<0)point={24,24};menu->popup(target->mapToGlobal(point));return;}
    if(i==0&&!reading&&!id.startsWith("pending:")){
        auto* reply=menu->addAction("Reply");connect(reply,&QAction::triggered,this,[this,id]{replyToMessage(id);});
        if(services_.sendChat&&p.canReact){auto* add=menu->addAction(QString::fromUtf8("Add reaction\u2026"));add->setObjectName("pgn-social-add-reaction");
            connect(add,&QAction::triggered,this,[this,id]{auto* list=pages_[0].list;for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id){pickReaction(id,list->visualItemRect(list->item(r)).adjusted(0,0,-40,0));break;}});}
        const auto name=p.list->currentItem()&&p.list->currentItem()->data(Qt::UserRole).toString()==id?p.list->currentItem()->data(AuthorRole).toString():QString{};
        QString author=name;if(author.isEmpty())for(int row=0;row<p.list->count();++row)if(p.list->item(row)->data(Qt::UserRole).toString()==id){author=p.list->item(row)->data(AuthorRole).toString();break;}
        if(!author.isEmpty()&&member!=identity_.subject){SocialFaces::shared().watch(menu);auto* mention=menu->addAction(SocialFaceIcon(member,author),"Mention "+author.left(40));connect(mention,&QAction::triggered,this,[this,author]{auto* editor=pages_[0].draft;if(!editor->isEnabled())return;editor->insertPlainText("@"+author+" ");editor->setFocus(Qt::OtherFocusReason);});}
        menu->addSeparator();}
    auto* copy=menu->addAction(i==3?"Copy miner name":"Copy text");connect(copy,&QAction::triggered,this,[content]{QApplication::clipboard()->setText(content);});
    auto* copyId=menu->addAction(i==3?"Copy public miner ID":"Copy message ID");connect(copyId,&QAction::triggered,this,[id]{QApplication::clipboard()->setText(id);});
    if(i==3){QStringList keys;for(const auto& miner:p.miners)if(miner.id==id&&miner.publicIdentity){keys=miner.publicIdentity->signingScripts;break;}auto* link=menu->addAction("Link this Native identity to my Social key...");link->setEnabled(bool(services_.publicNameLink)&&!keys.isEmpty());connect(link,&QAction::triggered,this,[this,keys]{if(services_.publicNameLink)services_.publicNameLink(identity_,keys);});}
    if(i==0&&!reading&&rules_&&!id.startsWith("pending:")){
        namespace gov=social::gov;const auto rules=rules_;const auto me=identity_.subject;const auto room=currentChannel();
        menu->addSeparator();
        // A right click on a reaction: someone placed above its author, with "Manage messages", may take it down. The
        // member may react again later; what they sign in the minute that follows is taken down too: a node accepts a
        // message dated up to a minute ahead, so a shorter time would leave up a reaction whose author's clock runs ahead.
        if(const auto emoji=pos.x()<0?QString{}:static_cast<SocialChatList*>(p.list)->reactionUnder(pos);!emoji.isEmpty()){
            QStringList who,names;for(const auto& e:std::as_const(p.entries))if(e.id==id&&e.reactions)for(const auto& r:*e.reactions)if(r.id==emoji){who=r.who;names=r.names;}
            const auto until=QDateTime::currentMSecsSinceEpoch()+60000;QMenu* list=nullptr;
            for(int n=0;n<who.size();++n){
                const auto down=gov::ops::removeReaction(id,who[n],emoji,until);if(who[n]==me||!refusedDecision(down).isEmpty())continue;
                if(!list){list=menu->addMenu("Remove the reaction of");list->setObjectName("pgn-social-remove-reaction");list->setStyleSheet(SocialMenuStyle());}
                const auto name=SocialDisplayName(who[n],names.value(n)).left(40);auto* entry=list->addAction(name);entry->setData(who[n]);
                connect(entry,&QAction::triggered,this,[this,down,name]{decide({down},"Removing the reaction of "+name);});}
            if(list)menu->addSeparator();}
        const bool pinned=rules->pinned(room,id);const auto pin=gov::ops::pin(room,id,!pinned);
        if(refusedDecision(pin).isEmpty()){auto* entry=menu->addAction(pinned?"Unpin message":"Pin message");entry->setObjectName("pgn-social-pin-message");connect(entry,&QAction::triggered,this,[this,pin,pinned]{decide({pin},pinned?"Unpinning the message":"Pinning the message");});}
        // One's own message, or the message of someone placed below with "Manage messages": what every Horizon will honour.
        const bool mine=member==me;
        if(mine&&services_.sendChat&&pages_[0].canSend){auto* entry=menu->addAction(QString::fromUtf8("Edit message\u2026"));entry->setObjectName("pgn-social-edit-message");
            connect(entry,&QAction::triggered,this,[this,id,content,room]{editMessage(id,content,room);});}
        const bool may=mine||rules->owner(me)||(!rules->owner(member)&&rules->level(me,gov::perm::Messages)>rules->rank(member));
        if(may&&refusedDecision(gov::ops::removeMessage(id)).isEmpty()){auto* entry=menu->addAction(QString::fromUtf8("Delete message\u2026"));entry->setObjectName("pgn-social-delete-message");
            connect(entry,&QAction::triggered,this,[this,id,mine]{confirm("Delete message",QString(mine?"Delete your message?":"Delete this message?")+"\n\nEvery Horizon of this version stops showing it. It cannot be erased from the machines that already received it, and older Horizons keep showing it.",
                "Delete",[this,id]{decide({social::gov::ops::removeMessage(id)},"Deleting the message");});});}
        if(!member.isEmpty()){menu->addSeparator();QString shown;for(int row=0;row<p.list->count();++row)if(p.list->item(row)->data(Qt::UserRole).toString()==id){shown=p.list->item(row)->data(AuthorRole).toString();break;}
            memberActions(menu,member,shown.isEmpty()?SocialDisplayName(member):shown);}
    }
    else if(!member.isEmpty()){menu->addSeparator();auto* memberAction=menu->addAction("Roles & member actions…");connect(memberAction,&QAction::triggered,this,[this,member]{openAccess(member);});}
    QVector<QPair<QPointer<QAction>,std::shared_ptr<social::AccessRequest>>> focusedActions;
    if(i>0&&i<3){menu->addSeparator();for(const auto action:{social::AccessAction::RemoveContent,social::AccessAction::PinContent}){
        social::AccessRequest r;r.identity=identity_;r.community=access_?access_->community:QString{};r.revision=access_?access_->revision:QString{};r.sessionReference=access_?access_->session.reference:QString{};r.channel=i==0?channelTitle_->property("channelId").toString():QString{};r.action=action;r.target=id;
        r.parent=parent;r.scope=static_cast<social::AccessScope>(i+1);const QString noun=i==0?"message":i==1?"publication":replyTarget?"reply":"topic";auto* entry=menu->addAction((action==social::AccessAction::RemoveContent?"Remove ":"Pin ")+noun);const auto error=social::unavailable(access_?&*access_:nullptr,r,bool(services_.manage));entry->setEnabled(error.isEmpty());entry->setToolTip(safeTip(error));const auto current=std::make_shared<social::AccessRequest>(r);focusedActions.append({entry,current});connect(entry,&QAction::triggered,this,[this,current]{manageContext(*current);});}
        if(!services_.manage){auto* reason=menu->addAction("Moderation unavailable · service not connected");reason->setEnabled(false);}
    }
    menu->setToolTipsVisible(true);connect(menu,&QMenu::aboutToHide,menu,&QObject::deleteLater);
    if(point.x()<0||point.y()<0)point={24,24};menu->popup(target->mapToGlobal(point));
}
void SocialView::manageContext(social::AccessRequest r){
    const auto error=social::unavailable(access_?&*access_:nullptr,r,bool(services_.manage));if(!error.isEmpty()){pageState(tabs_->currentIndex(),"denied","Denied · "+error);return;}
    r.requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);const QPointer<SocialView> weak(this);const int section=tabs_->currentIndex();const auto generation=pages_[section].generation,threadGeneration=pages_[section].threadGeneration;
    const auto completed=std::make_shared<bool>(false);services_.manage(r,[weak,r,section,generation,threadGeneration,completed](social::AccessResult result){if(!weak||*completed||weak->identity_!=r.identity||weak->pages_[section].generation!=generation||(section==2&&weak->pages_[section].threadGeneration!=threadGeneration))return;*completed=true;
        if(!social::matchingResult(result,r)){weak->pageState(section,"denied","Denied · response scope mismatch");return;}
        if(result.outcome==social::AccessOutcome::Accepted){weak->access_.reset();weak->pageState(section,"ready","Accepted by service");weak->refresh();}
        else weak->pageState(section,"denied","Denied · "+result.reason.left(256));});
}

// The row under the message box never asks for more room than the box has: on a narrow page a long counter squeezed
// "Save draft" and "Clear" until their letters were cut. The button then says "Save" (its tip keeps the whole name).
void SocialView::fitChatActions(){
    auto& p=pages_[0];if(!chatActions_||!chatEditor_||!p.save||chatEditor_->width()<=0)return;
    // What is compared is the width the row would like (its size hint), not its least width: the style sheet gives
    // these buttons a least width of almost nothing ("min-width:0" replaces the 84 set in the code once the page is
    // shown), so the least width of the row never said that the letters were being cut. The row is always measured
    // as if the button had its whole name, so the answer depends on the width of the box alone, without going back
    // and forth.
    const QString wide="Save draft",narrow="Save";const auto metrics=p.save->fontMetrics();
    const int asked=chatActions_->sizeHint().width()+(p.save->text()==narrow?metrics.horizontalAdvance(wide)-metrics.horizontalAdvance(narrow):0);
    const auto& want=asked<=chatEditor_->width()?wide:narrow;
    if(p.save->text()!=want){p.save->setText(want);p.save->setToolTip(want==narrow?wide:QString{});}
}
bool SocialView::eventFilter(QObject* object,QEvent* event){
    if(object==chatEditor_&&event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{fitChatActions();});
    if(object==pages_[0].draft&&event->type()==QEvent::InputMethod)chatPreedit_=!static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
    if(object==pages_[0].draft&&event->type()==QEvent::KeyPress){auto* key=static_cast<QKeyEvent*>(event);if((key->key()==Qt::Key_Return||key->key()==Qt::Key_Enter)&&!chatPreedit_&&!(key->modifiers()&(Qt::ShiftModifier|Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))){if(pages_[0].send->isEnabled())sendChat();return true;}
        // Arrow up in an empty box: correct one's last message, as in Discord.
        if(key->key()==Qt::Key_Up&&key->modifiers()==Qt::NoModifier&&chatEditId_.isEmpty()&&services_.sendChat&&pages_[0].canSend&&static_cast<SocialComposeEdit*>(pages_[0].draft)->wireSource().isEmpty()){
            const auto& entries=pages_[0].entries;for(int n=entries.size()-1;n>=0;--n)if(entries[n].authorId==identity_.subject){editMessage(entries[n].id,entries[n].body,currentChannel());static_cast<SocialChatList*>(pages_[0].list)->showMessage(entries[n].id);return true;}}}
    if(pages_[2].list&&object==pages_[2].list->viewport()&&event->type()==QEvent::MouseButtonRelease){auto* mouse=static_cast<QMouseEvent*>(event);if(mouse->button()==Qt::LeftButton&&mouse->position().x()>=pages_[2].list->viewport()->width()-34){const auto pos=mouse->position().toPoint();if(auto* item=pages_[2].list->itemAt(pos)){pages_[2].list->setCurrentItem(item);contextMenu(2,pos);return true;}}}
    return QWidget::eventFilter(object,event);
}
}
