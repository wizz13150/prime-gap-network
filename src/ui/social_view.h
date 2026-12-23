#pragma once
#include "social/social_ranked_range.h"
#include "social/social_data.h"
#include "social/social_drafts.h"
#include <QUrl>
#include "social/social_timeline.h"
#include "social/social_members.h"
#include "social/social_chain_cards.h"
#include "social/social_leaderboard_names.h"
#include <QWidget>
#include <QTimer>
#include <QHash>
#include <QMap>
#include <QPointer>
#include <array>
#include <functional>
#include <memory>
#include <QJsonArray>
class QLabel;class QLineEdit;class QPlainTextEdit;class QPushButton;class QTabWidget;
class QListWidget;class QTextBrowser;class QTableWidget;class QComboBox;class QStackedWidget;
class QDialog;class QMenu;
namespace pgn::ui {
class ForumThread;class RankedRangesTable;
class SocialView final:public QWidget {
public:
    explicit SocialView(QString draftPath,social::Services services={},QWidget* parent=nullptr);
    ~SocialView()override;
    void setIdentity(social::Identity identity);
    void setLeaderboardCacheScope(QString directory, QString genesis);
    // Every Gold of the chain, read from the blocks by a full node: the cards then come from the chain alone.
    void setChainGolds(QVector<social::ChainGold> golds);
    // Robert's best ranges since a time (0: the whole chain); nothing when this Horizon does not read the blocks itself.
    void setRankedRangeReader(std::function<std::optional<QVector<social::RankedRange>>(qint64)> reader);
    void refreshRankedRanges();
    void setLeaderboardNameReader(social::LeaderboardNameReader reader);
    void setLeaderboardTipReader(std::function<QString()> reader);
    void setLeaderboardOwnerReader(std::function<void(std::function<void(QString,QString)>)> reader);
    // The address this Horizon mines with: its leaderboard row is marked "You".
    void setOwnMiningAddress(const QString& address);
    // Called with this person's rows each time today's leaderboard arrives (the Mining band).
    void setOwnMinersListener(std::function<void(QVector<social::Miner>)> listener);
    void refreshPublicNames();
    void refresh();void selectSection(social::Section section);bool saveDrafts();
    void refreshExpiredLeaderboardWindow(qint64 nowMs=QDateTime::currentMSecsSinceEpoch());
private:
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
        std::optional<social::LeaderboardPeriod> leaderboardPeriod;
        qint64 leaderboardRankOffset{};
        qint64 utcRefreshAttemptMs{};
        bool threadBusy{};quint64 threadGeneration{};
        bool canSend{},sending{};QString sendWhy,sendNotice;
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
    std::function<QString()> leaderboardTipReader_;
    quint64 leaderboardNameGeneration_{};
    quint64 leaderboardNameEpoch_{};
    bool leaderboardNamesInFlight_{};
    quint64 leaderboardIdentityGeneration_{};
    QString leaderboardCacheDirectory_, leaderboardCacheGenesis_;
    QString ownMiningScript_;
    std::function<void(QVector<social::Miner>)> ownMinersListener_;
    bool ownLeaderboardRow(const social::Miner& miner)const;
    bool leaderboardWarmInFlight_{};
    int leaderboardStartupRetries_{};
    qint64 leaderboardCacheRevision_{};
    std::array<Page,4> pages_;QTabWidget* tabs_{};QLabel *account_{},*network_{},*status_{};QTimer autosave_;
    bool dirty_{},loadFailed_{},loadingDraft_{},chatPreedit_{};QString loadError_,replyId_,replyPostId_;
    int sortColumn_{1};bool sortDescending_{true};
    QListWidget *channels_{},*members_{},*forumCategories_{};QWidget* membersPane_{};QLabel *channelTitle_{},*channelDescription_{},*memberCount_{};
    QTextBrowser* chatPreview_{};QStackedWidget* chatEditor_{};QPushButton* previewChat_{};
    QVector<social::PendingMessage> pendingMessages_; // sent from here, not yet shown by the node
    QString selfName_;
    QString currentChannel()const;
    QString chatDraftKey()const;
    QString legacyDraftChannel_;
    bool legacyAutoOnly_=false;
    bool readingLatest()const;      // the conversation is on screen, at its latest message
    void markRead(const QString& channel,qint64 ms);
    void renderChannels(const social::Snapshot&);
public:
    // Answer a loaded chat message: the next message sent names it as its parent. Empty cancels.
    void replyToMessage(const QString& id);
    // Opens a web address once the reader agreed. Tests replace it; the default is the system browser.
    std::function<void(const QUrl&)> openLink;
    // Messages waiting: every channel, except the one on screen at its latest message.
    int unreadTotal()const;
    std::function<void(int)> unreadTotalChanged;
private:
    int unreadTotal_{};
    std::optional<QVector<social::Participant>> chatParticipants_;QVector<social::MemberRow> memberRows_;
    void renderMembers();           // people of the channel and miners at work, from data already loaded
    social::ChainCards chainCards_;  // what the chain did while this Horizon watched (light mode)
    std::function<std::optional<QVector<social::RankedRange>>(qint64)> rankedRangeReader_;RankedRangesTable* ranges_{};QWidget *rankingRows_{},*rangeRows_{};QLabel* rangesNote_{};
    void loadKnownSigners();QHash<QString,social::Miner> signingMiners()const;void showRankedRanges(bool shown);
    std::optional<QVector<social::ChainGold>> chainGolds_;QVector<social::ChainCard> chainCardsFromChain_;
    void rebuildChainCards();
    QWidget* replyBar_{};QLabel* replyLabel_{};QString chatReplyId_;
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
    void chooseFace(bool remove=false);
private:
    void publishFace(const QString& file,bool remove);
    void editMessage(const QString& id,const QString& text,const QString& channel);
    void askText(const QString& title,const QString& label,const QString& value,int limit,std::function<void(QString)> done);
    void confirm(const QString& title,const QString& body,const QString& act,std::function<void()> yes);
    QWidget* makeComposer(int index);
    void chatDirectory(const social::Snapshot& snapshot);void selectChannel();void previewChat();void formatChat(QString tag);
    void formatDraft(int index,QString tag);void replyToPost(QString post,QString quote={});void readThread();void reactToPost(QString post,QString reaction);social::AccessRequest postRequest(QString post,social::AccessAction action,QString reaction={})const;
    void openAccess(QString member={},QString channel={});void contextMenu(int index,const QPoint& pos,bool reading=false,QString post={});void manageContext(social::AccessRequest request);
    void draftChanged(int index);void loadEditor(int index);
    void updateChatSend();void sendChat();
    void openRead(int index);void openComposer(int index,bool reply=false);void back(int index);void previewPublication(int index=1);
    void showDetail(int index,bool preserveScroll=false);void filter(int index);void renderMiners();void renderList(int index);void renderChat();
    void profileAction(const QString& action,const QString& id);
    void selectLeaderboardWindow(int window,bool restoreSaved=true);
    bool restoreLeaderboard();
    QString chainCardsFile() const;void restoreChainCards();void saveChainCards();
    // Alex 20 Dec 2026, 22:55: a Gold card names its miner from the start, not only after the ranking is read again.
    QHash<QString,QPair<QString,QString>> knownSigners_;QString knownSignersGenesis_;bool askedSigners_{};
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
    bool eventFilter(QObject* object,QEvent* event)override;
};
}
