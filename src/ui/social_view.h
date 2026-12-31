#pragma once
#include "social/social_ranked_range.h"
#include "social/social_data.h"
#include "social/social_miner_career.h"
#include "social/social_drafts.h"
#include "social/social_chat_cache.h"
#include <QUrl>
#include "social/social_timeline.h"
#include "social/social_members.h"
#include "social/social_people.h"
#include "social/social_chain_cards.h"
#include "social/social_merit_records.h"
#include <QSet>
#include "social/social_leaderboard_names.h"
#include <QWidget>
#include <QTimer>
#include <QHash>
#include <QMap>
#include <QPointer>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <QJsonArray>
class QLabel;class QLineEdit;class QPlainTextEdit;class QPushButton;class QTabWidget;
class QListWidget;class QTextBrowser;class QTableWidget;class QComboBox;class QStackedWidget;
class QDialog;class QMenu;class QHBoxLayout;
namespace pgn::ui {
class SocialFaceBadge;
class MinerSheet;class SocialLinksWidget;class SocialNewsWidget;class LocalPage;
class SocialMeritPage;
class ForumThread;class RankedRangesTable;
class SocialView final:public QWidget {
public:
    explicit SocialView(QString draftPath,social::Services services={},QWidget* parent=nullptr);
    ~SocialView()override;
    void setIdentity(social::Identity identity);
    void setPages(LocalPage* news, LocalPage* links); // drawn by the web component; the view takes them in charge
    void setNewsLinkOpener(std::function<void(const social::news::Link&)> open){services_.openNewsLink=std::move(open);}
    void setLeaderboardCacheScope(QString directory, QString genesis);
    // Recent Golds and the canonical Golds needed for the merit record windows.
    void setChainGolds(QVector<social::ChainGold> golds);
    // Robert's best ranges since a time (0: the whole chain); nothing when this Horizon does not read the blocks itself.
    void setRankedRangeReader(std::function<std::optional<QVector<social::RankedRange>>(qint64)> reader);
    // The same ranges read beside the interface and answered later; false: the reading failed, what is shown stays.
    // When set, it is used instead of the reader above.
    using RankedRangeAnswer=std::function<void(std::optional<QVector<social::RankedRange>>,bool)>;
    void setRankedRangeAsyncReader(std::function<void(qint64,RankedRangeAnswer)> reader);
    void refreshRankedRanges();
    void setLeaderboardNameReader(social::LeaderboardNameReader reader);
    void setLeaderboardTipReader(std::function<QString()> reader);
    // The Golds of a miner on the chain of this computer; nothing on a Light Miner or while the chain is being read.
    using MinerCareerReader=std::function<void(const QString& id,const QStringList& scripts,std::function<void(std::optional<social::MinerCareer>)>)>;
    void readCareer();   // of the miner whose sheet is open, if any
    void setMinerCareerReader(MinerCareerReader reader,std::function<void(const QString& hash)> openBlock);
    // The sheet drawn by the page of the mockup, over the open row; the Golds it counts come one a block. The view takes
    // the surface in charge. Without a web component the table draws the sheet itself.
    using MinedGoldsReader=std::function<void(int above,std::function<void(std::optional<social::MinedGolds>)>)>;
    void setMinerSheet(MinerSheet* sheet,MinedGoldsReader reader);
    void setLeaderboardOwnerReader(std::function<void(std::function<void(QString,QString)>)> reader);
    // The address this Horizon mines with: its leaderboard row is marked "You".
    void setOwnMiningAddress(const QString& address);
    // Every chat code this computer has written with: they are one person here, shown on one line.
    void setOwnCodes(QSet<QString> codes){ownCodes_=std::move(codes);}
    QString ownName()const{return selfName_;}
    QString ownSubject()const{return identity_.subject;}
    // The profiles of the computers this person linked, and of those removed since: this one says so under its signature.
    void setOwnComputers(QStringList linked,QStringList left);
    // The person behind a code, given whole or by its last characters (the nodes announce no more); empty when unknown.
    QString personOf(const QString& end)const;
    QString ownPerson()const{return persons_.of(identity_.subject);}
    // Called with this person's rows each time today's leaderboard arrives (the Mining band).
    void setOwnMinersListener(std::function<void(QVector<social::Miner>)> listener);
    // The identities of this person's miners in every period read, with each address they signed with. Today's ranking alone
    // forgets a linked computer that has not mined since midnight. Empty until the ranking of all time is read.
    QStringList ownMinerIdentities()const;
    // The tickets and rosettes of this person in one period of the ranking; empty while it is not read whole.
    QJsonObject ownTotals(social::Window window)const;
    void refreshPublicNames();
    void refresh();void selectSection(social::Section section);bool saveDrafts();
    void refreshExpiredLeaderboardWindow(qint64 nowMs=QDateTime::currentMSecsSinceEpoch());
    // What the node this Horizon reads is doing while no social service answers yet: the chat then says that it is
    // starting, or that it is not running, instead of "not connected" (Alex, 23 Dec 2026). Unknown keeps the plain text.
    enum class NodeState{Unknown,Starting,Silent,Absent};  // Silent: it runs and does not answer
    void setNodeState(NodeState state,QString why={});
private:
    // The chat kept between two openings (social_chat_cache.h): shown until the node answers, read and written beside
    // the interface, one write at a time and at most every 30 s, only when its content changed.
    social::ChatCache chatCache_;bool chatSaved_{};QString savedChannel_;NodeState nodeState_{NodeState::Unknown};QString nodeWhy_;
    QTimer chatCacheTimer_;qint64 chatCacheWrittenMs_{};quint64 chatCacheLoad_{};
    struct ChatCacheWriter;std::shared_ptr<ChatCacheWriter> chatCacheWriter_;
    // The drafts' file: one write at a time, and a save asked earlier never lands after a later one.
    struct DraftWriter;std::shared_ptr<DraftWriter> draftWriter_;void saveDraftsAside();QString writeDrafts();
    void readNewer();void rejoinLatest();void showAway();
    // Enter in the search box: the whole history of the channel kept on this computer is searched, and a message
    // found there is shown in its conversation, the older pages being read until it appears.
    void searchHistory();void showHistoryHits(const social::ChatSearchResult& found);void goToMessage(const QString& id);
    QString seekId_,seekChannel_;int seekPages_{},searchAsked_{};static constexpr int SeekPages=80;
    void loadChatCache(const QString& subject);void showSavedChat();void rememberChat();void writeChatCache(bool closing=false);QString savedChatStatus()const;
    struct Page{
        QLabel *counter{},*saved{},*reason{},*empty{},*count{},*composeContext{},*windowInfo{};
        QLineEdit *title{},*reference{},*search{};
        QComboBox *filter{},*category{};
        QWidget *titleRow{},*categoryRow{};
        QPlainTextEdit* draft{};
        QPushButton *refresh{},*more{},*send{},*save{},*reply{};
        QListWidget* list{};QTextBrowser *detail{},*preview{};QTableWidget* ranking{};
        ForumThread* thread{};QLabel *threadTitle{},*threadState{};QPushButton* moreReplies{};
        QStackedWidget *journey{},*dataSlot{};
        QVector<social::Entry> entries;QVector<social::Miner> miners;
        QDateTime observedUtc;QString selectedId,nextCursor,state{"offline"},statusText,chatHistoryGeneration;
        bool loaded{},busy{},asked{},replyMode{},leaderboardSaved{};quint64 generation{};
        // Chat, a long conversation (Alex, 23 Dec 2026: as in Discord). away: the rows on screen stop before the
        // latest message, because the reader went back past what the screen holds and the newest rows were let go.
        // forward: the page asked for is the one after the rows shown; cameForward: the page being shown is that one.
        // rejoin: the next latest page takes the place of everything on screen.
        bool away{},forward{},cameForward{},rejoin{};QPushButton* newer{};
        std::optional<social::LeaderboardPeriod> leaderboardPeriod;
        qint64 leaderboardRankOffset{};
        qint64 utcRefreshAttemptMs{};
        bool threadBusy{};quint64 threadGeneration{};
        bool canSend{},canReact{},sending{};QString sendWhy,sendNotice,reactWhy;   // reactWhy: why the reader may not react here, said when they try
    };
    social::Services services_;social::Identity identity_;social::DraftStore store_;social::Drafts drafts_;
    quint64 sendEpoch_{};
    QMap<QString,social::Drafts> pending_;
    std::array<std::optional<social::Snapshot>,5> leaderboardCache_;
    std::array<QVector<social::Services::Reply>,5> leaderboardWaiters_;
    std::array<qint64,5> leaderboardWarmAfter_{};
    std::array<quint64,5> leaderboardRequestGeneration_{};
    QVector<social::Window> leaderboardWindows_;
    QTimer leaderboardWarmTimer_;
    QTimer leaderboardNamesTimer_;
    social::LeaderboardNameReader leaderboardNameReader_;
    std::function<void(std::function<void(QString,QString)>)> leaderboardOwnerReader_;
    quint64 leaderboardJumpGeneration_{};
    std::array<bool,5> leaderboardRefreshPending_{};
    MinerCareerReader careerReader_;std::function<void(const QString&)> careerBlock_;
    QString careerOf_,careerWith_;std::shared_ptr<const social::MinerCareer> career_,careerOther_;int careerSpan_{7};
    void compareWith(const QString& id);void showCompared();
    MinerSheet* sheet_{};MinedGoldsReader chainReader_;social::MinedGolds chain_;int chainSent_{};bool chainAsked_{},chainAgain_{},sheetQuiet_{},sheetDialog_{};
    QJsonArray sheetPeople_;QHash<QString,QString> sheetOwners_;QString sheetDrawn_;QRect sheetAt_,sheetSeen_;
    void readChain();void presentSheet();void followSheet();void sheetCommand(const QJsonObject& command);
    std::function<QString()> leaderboardTipReader_;
    quint64 leaderboardNameGeneration_{};
    quint64 leaderboardNameEpoch_{};
    bool leaderboardNamesInFlight_{};
    quint64 leaderboardIdentityGeneration_{};
    QString leaderboardCacheDirectory_, leaderboardCacheGenesis_;
    QString ownMiningScript_;
    std::function<void(QVector<social::Miner>)> ownMinersListener_;
    void tellOwnMiners();
    bool ownLeaderboardRow(const social::Miner& miner)const;
    bool leaderboardWarmInFlight_{};
    int leaderboardStartupRetries_{};
    qint64 leaderboardCacheRevision_{};
    std::array<Page,4> pages_;QTabWidget* tabs_{};QLabel *account_{},*network_{},*status_{};SocialFaceBadge* accountFace_{};QTimer autosave_;
    SocialNewsWidget* news_{};SocialLinksWidget* links_{};QWidget* contextBar_{};
    bool dirty_{},loadFailed_{},loadingDraft_{},chatPreedit_{};QString loadError_,replyId_,replyPostId_;
    int sortColumn_{3};bool sortDescending_{true};
    QListWidget *channels_{},*members_{},*forumCategories_{};QWidget* membersPane_{};QLabel *channelTitle_{},*channelDescription_{},*memberCount_{};
    QTextBrowser* chatPreview_{};QStackedWidget* chatEditor_{};QHBoxLayout* chatActions_{};QPushButton* previewChat_{};
    QVector<social::PendingMessage> pendingMessages_; // sent from here, not yet shown by the node
    QString selfName_;
    // A decision or a profile picture on its way: named in the outline of the Refresh button, as every read is.
    QString working_;quint64 workingTurn_{};void workingOn(const QString& what);void workingDone(quint64 turn);
    QString currentChannel()const;
    QString chatDraftKey()const;
    QString legacyDraftChannel_;
    bool legacyAutoOnly_=false;
    bool readingLatest()const;      // the conversation is on screen, at its latest message
    void markRead(const QString& channel,qint64 ms);
    void renderChannels(const social::Snapshot&,bool saved=false);
public:
    // Answer a loaded chat message: the next message sent names it as its parent. Empty cancels.
    void replyToMessage(const QString& id);
    // Whether Horizon reads the page of a link the member has sent, to send its preview after the message.
    void setLinkPreviews(bool on);bool linkPreviews()const{return linkPreviews_;}
    // Reactions under a chat message: add or take back one's own, choose one in the emoji picker.
    void react(const QString& id,const QString& emoji,bool on);void toggleReaction(const QString& id,const QString& emoji);void pickReaction(const QString& id,const QRect& spot);
    // Signs now the reactions the reader chose a moment ago (they wait a little, to travel together).
    void flushReactions();
    // Opens a web address once the reader agreed. Tests replace it; the default is the system browser.
    std::function<void(const QUrl&)> openLink;
    // Messages waiting: every channel, except the one on screen at its latest message.
    int unreadTotal()const;
    std::function<void(int)> unreadTotalChanged;
private:
    int unreadTotal_{};
    std::optional<QVector<social::Participant>> chatParticipants_;QVector<social::MemberRow> memberRows_;
    void renderMembers();           // people of the channel and miners at work, from data already loaded
    void nameFromChain(social::Snapshot& snapshot);   // a person the node names only by their script takes the name of their miner
    void shareNames();
    social::People persons_;  // who is one person under several codes
    QStringList linkedComputers_,leftComputers_;bool computersSaying_{};QDateTime computersAgain_;
    void settleComputers();
    QSet<QString> ownCodes_;
    social::ChainCards chainCards_;  // what the chain did while this Horizon watched (light mode)
    std::function<std::optional<QVector<social::RankedRange>>(qint64)> rankedRangeReader_;RankedRangesTable* ranges_{};QWidget *rankingRows_{},*rangeRows_{};QLabel* rangesNote_{};
    void loadKnownSigners();QHash<QString,social::Miner> signingMiners()const;void showRankedRanges(bool shown);
    // One reading at a time; a request made meanwhile is read again once it ends, with the period then chosen.
    std::function<void(qint64,RankedRangeAnswer)> rankedRangeAsyncReader_;bool rangesBusy_{},rangesAgain_{},rangesAsked_{},rangesRead_{};
    void presentRankedRanges(const std::optional<QVector<social::RankedRange>>& found);
    std::optional<QVector<social::ChainGold>> chainGolds_;QVector<social::ChainCard> chainCardsFromChain_;
    SocialMeritPage* meritPage_{};
    QLabel* meritInterval_{};
    QWidget* chatComposer_{};
    std::array<social::MeritPeriod,3> meritPeriods_;
    std::array<QSet<QString>,3> meritUnread_;
    QHash<QString,QPair<QString,QString>> meritNames_;
    bool meritExpanded_{true},meritLoaded_{};
    int meritThread_{-1};
    void refreshMeritRecords();
    void showMeritSurface();
    void updateMeritRail();
    void expandMerit(bool expanded);
    void openMeritThread(int thread);
    void rebuildChainCards();
    QWidget* replyBar_{};SocialFaceBadge* replyFace_{};QLabel* replyLabel_{};QString chatReplyId_;
    // The preview of a link. While the message is written nothing is asked of the site: a line above the box only
    // says that a preview will be added. Once the message is posted its page is asked, and the preview is sent after
    // the message as a message that answers it. `linkEpoch_` moves when previews are turned off: a page that
    // answers after that is not sent.
    struct LinkJob { QString url; };
    QWidget* linkBar_{};QLabel* linkLabel_{};QTimer linkTimer_;
    std::shared_ptr<LinkJob> link_;QString linkDropped_;QHash<QString,std::shared_ptr<LinkJob>> linkJobs_;bool linkPreviews_{true};int linkEpoch_{};
    void linkChanged();void showLink();void askLinkPreview(const QString& url,const QString& channel,const QString& messageId);
    void sendLinkPreview(const QString& channel,const QString& messageId,const social::LinkPreview& found);
    QHash<QString,QPair<bool,qint64>> reactionsWanted_;   // message + emoji -> what the reader just asked, shown until the node says the same (or a few seconds pass)
    void showWanted(social::Entry& entry)const;
    QHash<QString,QVector<social::ReactionMark>> reactionsToSend_;QTimer reactTimer_;qint64 reactSince_{};   // by channel: chosen and not signed yet; since when the oldest waits
    QString chatEditId_,chatEditOriginal_,chatEditText_;int chatEditHeight_{};   // one's own message being corrected where it is: its text before, its text now, the room kept
    QPointer<QWidget> editHost_;                                                // the field of that correction, over its row
    void confirmLink(const QString& url);
    QString firstNewId_; // first message that arrived while the reader was in the history
    QString channel_;QVector<social::Channel> channelData_;std::optional<social::AccessSnapshot> access_;
    QPointer<QDialog> accessDialog_;
    // Who may do what in the chat, as the last reading computed it from the signed decisions, and everyone it names.
    std::shared_ptr<const social::gov::State> rules_;QVector<social::Participant> people_;
    QString refusedDecision(const QJsonObject& decision)const;   // why every Horizon would refuse it from this identity
    void decide(QJsonArray decisions,QString doing,bool rehearse=false);
    void memberActions(QMenu* menu,const QString& member,const QString& name);
    void channelMenu(const QPoint& pos);
public:
    // The member's own profile picture, from the profile menu: choose a file, or remove the picture.
    void publishProfilePicture(QByteArray jpeg, bool remove, std::function<void(bool, QString)> done);
private:
    void editMessage(const QString& id,const QString& text,const QString& channel);
    void endEdit();
    void saveEdit();
    void placeEdit();
    void askText(const QString& title,const QString& label,const QString& value,int limit,std::function<void(QString)> done);
    void confirm(const QString& title,const QString& body,const QString& act,std::function<void()> yes);
    QWidget* makeComposer(int index);
    void chatDirectory(const social::Snapshot& snapshot);void selectChannel();void previewChat();void formatChat(QString tag);
    void formatDraft(int index,QString tag);void replyToPost(QString post,QString quote={});void readThread();void reactToPost(QString post,QString reaction);social::AccessRequest postRequest(QString post,social::AccessAction action,QString reaction={})const;
    void openAccess(QString member={},QString channel={});void contextMenu(int index,const QPoint& pos,bool reading=false,QString post={});void manageContext(social::AccessRequest request);
    void draftChanged(int index);void loadEditor(int index);
    void updateChatSend();void sendChat();void fitChatActions();
    void openRead(int index);void openComposer(int index,bool reply=false);void back(int index);void previewPublication(int index=1);
    void showDetail(int index,bool preserveScroll=false);void filter(int index);void renderMiners();void renderList(int index);void renderChat();
    void profileAction(const QString& action,const QString& id);
    void selectLeaderboardWindow(int window,bool restoreSaved=true);
    bool restoreLeaderboard();
    QString chainCardsFile() const;void restoreChainCards();void saveChainCards();
    // Alex 20 Dec 2026, 22:55: a Gold card names its miner from the start, not only after the ranking is read again.
    QHash<QString,QPair<QString,QString>> knownSigners_;QString knownSignersGenesis_;bool askedSigners_{};
    // The names file is written beside the interface, one write at a time; names learnt meanwhile go with the next one.
    std::shared_ptr<std::atomic_bool> namesWriting_{std::make_shared<std::atomic_bool>(false)};bool namesUnsaved_{};
    void fetchLeaderboard(const social::ReadRequest& request,social::Services::Reply reply,bool retryExpired=true);
    void resolveLeaderboardNames(social::Snapshot snapshot, social::Services::Reply reply);
    void reuseLeaderboardNames(social::Snapshot& snapshot) const;
    void updateCachedLeaderboardNames(const QVector<social::Miner>& rows, social::Window window);
    void saveLeaderboard(const social::Snapshot& snapshot);
    void warmLeaderboard();
    void refreshLeaderboardNames();
    bool revealLeaderboardOperator(const QString& id);
    void jumpToOwnLeaderboardRow();
    void scanLeaderboardForOwner(const QString& id,social::ReadRequest request,quint64 generation);
    void read(int index,bool more=false);void present(int index,const social::Snapshot& snapshot,bool append,qint64 rankOffset=0);
    void updateAccess();void updateStatus();void pageState(int index,QString state,QString message,QString detail={});
    bool event(QEvent* event)override;
    bool eventFilter(QObject* object,QEvent* event)override;
};
}
