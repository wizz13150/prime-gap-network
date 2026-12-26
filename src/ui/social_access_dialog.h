#pragma once
#include "social/social_data.h"
#include <QDialog>
class QMessageBox;
#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QVector>
#include <functional>
#include <memory>
class QVBoxLayout;class QLabel;class QLineEdit;class QListWidget;class QListWidgetItem;class QPushButton;class QComboBox;class QTabWidget;
class QStackedWidget;class QTableWidget;class QToolButton;class QCheckBox;class QWidget;class QFrame;
namespace pgn::ui {
class SocialFaceBadge;
// The settings of the chat: roles, members, channels, sanctions, and the log of what was decided.
//
// Organised like the server settings of Discord (a list of pages on the left; a role opens on Display, Permissions
// and Members), drawn with Horizon's own controls. The window decides nothing by itself: every change is a decision
// signed by the wallet, judged again by every Horizon (social_governance.h). A control is offered only when the
// same rule that judges the network says this identity may use it, and nothing shows as done before this node has
// read the decision back.
class SocialAccessDialog final:public QDialog {
public:
    using Rules=std::shared_ptr<const social::gov::State>;
    SocialAccessDialog(social::Identity identity,Rules rules,QVector<social::Participant> people,social::Services services,
        QString channel,QString member,QWidget* parent=nullptr,QHash<QString,QString> aliases={});
    // What the chat just read: the window follows it while it is open, without touching what is being typed.
    void setRules(Rules rules,QVector<social::Participant> people,QHash<QString,QString> aliases={});
    void openMember(const QString& id);
    void openChannel(const QString& id);
    // Called once a decision was read back, so that the chat reads again at once.
    std::function<void()> decided;
private:
    social::Identity identity_;Rules rules_;QVector<social::Participant> people_;social::Services services_;
    QHash<QString,QString> names_;mutable QHash<QString,QString> shown_;QSet<QString> added_;QStringList all_,codes_;
    QHash<QString,QString> aliases_,shownAs_;   // a code and the person it speaks for; a code and the one its line carries
    QPushButton* working_{};   // the amber outline of a read in progress, while a decision is signed and applied
    bool busy_{},settling_{};quint64 generation_{};Rules settledFrom_;QString roleExpected_,roomExpected_;
    QListWidget* nav_{};QStackedWidget* pages_{};QLabel *status_{},*standing_{},*partial_{};
    // Roles
    QListWidget *roles_{},*roleMembers_{};QPushButton *createRole_{},*roleUp_{},*roleDown_{},*saveRole_{},*discardRole_{},*deleteRole_{};
    QLineEdit *roleName_{},*roleMemberSearch_{};QVector<QToolButton*> swatches_;QCheckBox* hoist_{};QHash<QString,QCheckBox*> permissions_;
    QVector<QPushButton*> profiles_;QTabWidget* roleTabs_{};QLabel *roleNote_{},*roleTitle_{};QFrame* roleDanger_{};
    QString role_,roleColor_;bool roleDirty_{},roleLoading_{};QSet<QString> roleHolders_;
    // Members
    QListWidget *members_{},*memberRoles_{};QLineEdit *memberSearch_{},*addMember_{},*banReason_{};QPushButton *addMemberButton_{},*copyMember_{},*applyRoles_{},*timeout_{},*endTimeout_{},*ban_{},*unban_{};
    QComboBox* timeoutFor_{};QLabel *memberName_{},*memberId_{},*memberState_{},*memberNote_{};QWidget* memberCard_{};SocialFaceBadge* memberFace_{};
    QPushButton* removePortrait_{};
    QString member_;bool memberRolesDirty_{};
    // Channels
    QListWidget *rooms_{},*writers_{},*reactors_{};QPushButton *newRoom_{},*newCategory_{},*roomUp_{},*roomDown_{},*saveRoom_{},*deleteRoom_{};
    QLineEdit *roomName_{},*roomTopic_{};QComboBox* roomCategory_{};QCheckBox *restricted_{},*reactRestricted_{};QLabel *roomNote_{},*roomTitle_{},*topicLabel_{},*categoryLabel_{},*writersLabel_{},*reactorsLabel_{};
    QString room_;bool roomDirty_{},roomLoading_{};
    // Sanctions and log
    QTableWidget *sanctions_{},*log_{};QPushButton* lift_{};
    // Taking back one's own removal of a message, from its line in the log.
    QPushButton* restoreMessage_{};
    // Taking a slip back: a deleted role or channel, the messages removed with a ban.
    QPushButton *restoreRole_{},*restoreRoom_{},*restoreMessages_{};
    // An owner who renewed their chat code says which one was theirs.
    QFrame* ownerVote_{};QComboBox* ownerVoteFrom_{};QVBoxLayout* ownerVoteRows_{};QString ownerVoteShape_;
    QFrame* ownerRenew_{};QLineEdit* ownerOld_{};QComboBox* ownerUntil_{};QPushButton* ownerHeir_{};QLabel* ownerFormers_{};
    void restoreMenu(bool channels);
    QString name(const QString& id)const;
    QString refused(const QJsonObject& decision)const;
    void say(const QString& text,bool problem=false);
    void ask(const QString& title,const QString& body,const QString& act,std::function<void()> yes,bool danger=false);
    void decide(QJsonArray decisions,QString doing,bool preview=true);
    void settled();
    QStringList everyone()const;void gather();
    QWidget* rolesPage();QWidget* membersPage();QWidget* channelsPage();QWidget* sanctionsPage();QWidget* logPage();
    void refresh();
    void fillRoles();void loadRole();void checkRole();void saveRole();void moveRole(int direction);void removeRole();void fillRoleMembers();
    QJsonObject roleDecision(int position=-1)const;
    void fillMembers();void loadMember();void applyRoles();void sanction(const QString& kind);
    void fillRooms();void loadRoom();void checkRoom();void saveRoom();void moveRoom(int direction);void removeRoom();
    QJsonObject roomDecision()const;
    void fillSanctions();void fillLog();void checkLog();
};
// The question asked before a ban, as in Discord: a confirmation, and a box to tick to delete the member's messages
// too. `yes` gets whether the box is ticked. The caller styles and opens it.
QMessageBox* SocialBanQuestion(QWidget* parent,const QString& who,std::function<void(bool purge)> yes);
}
