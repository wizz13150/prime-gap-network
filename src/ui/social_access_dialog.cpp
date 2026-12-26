#include "ui/social_access_dialog.h"
#include "social/social_members.h"
#include "ui/social_face_moderation.h"
#include "ui/social_light_style.h"
#include "social/social_governance.h"
#include "ui/social_dark.h"
#include "ui/loading_outline.h"
#include "ui/social_presentation.h"
#include "ui/social_face_cache.h"
#include <QStyledItemDelegate>
#include "ui/wallet_style.h"
#include "ui/render/pill_switch.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
namespace pgn::ui {
namespace {
namespace gov=social::gov;
constexpr int IdRole=Qt::UserRole;
// Role colours that read well on Horizon's dark base. The first is the yellow of the "OG" example.
const char* const Swatches[]{"#f2c94c","#e8a33d","#ff8a65","#ff6474","#e879c7","#b79cff","#7fb6ff","#5fd4e8","#4db6ac","#69efc5","#9ad66b"};
// Horizon's own controls: the wallet page's buttons and tabs, tab 02's fields, tables and scroll bars, the cards of
// the Network index window, the danger zone of the settings.
QString sheet(){
    return WalletAccountStyle()+QStringLiteral(R"QSS(
QDialog#pgn-social-access-dialog{background:#020f15;}
QLabel{font:13px 'Segoe UI';color:#9fc4c4;background:transparent;border:0;}
QLabel[pgnRole="title"]{font:600 16px 'Segoe UI';color:#e8fffb;}
QLabel[pgnRole="section"]{font:600 12px 'Segoe UI';color:#8fc9c4;}
QLabel[pgnRole="value"]{color:#e8fffb;}
QLabel[pgnRole="note"]{font:12px 'Segoe UI';color:#9fc4c4;}
QLabel[pgnRole="problem"]{font:12px 'Segoe UI';color:#ffbd69;}
QFrame[pgnCard="true"]{background:#061b22;border:1px solid #17434d;border-radius:10px;}
QFrame[pgnDanger="true"]{background:#1f0a10;border:1px solid #ff6474;border-radius:8px;}
QFrame[pgnDanger="true"] QLabel[pgnRole="section"]{color:#ff8a96;}
QPushButton[pgn_danger="true"]{color:#ff8a96;border-color:#ff6474;}
QPushButton[pgn_danger="true"]:hover{background:#2a0f16;border-color:#ff8a96;}
QPushButton[pgn_danger="true"]:disabled{color:#6f9296;border-color:#17434d;background:transparent;}
QPushButton[pgn_small="true"]{min-height:28px;padding:0 10px;}
QLineEdit,QComboBox{min-height:28px;background:#041418;color:#e8fffb;border:1px solid #1d4b52;border-radius:8px;padding:0 9px;font:13px 'Segoe UI';selection-background-color:#0d4948;}
QLineEdit:focus,QComboBox:focus{border-color:#4bc9b0;}
QLineEdit:disabled,QComboBox:disabled{color:#6f9296;border-color:#17434d;}
QComboBox::drop-down{border:0;width:22px;}
QComboBox QAbstractItemView{background:#061b22;color:#e8fffb;border:1px solid #256573;selection-background-color:#0d4948;outline:0;}
QListWidget{background:#061b22;color:#e8fffb;border:1px solid #17434d;border-radius:10px;padding:4px;font:13px 'Segoe UI';outline:0;}
QListWidget::item{padding:6px 8px;border-radius:6px;}
QListWidget::item:hover{background:#0a2830;}
QListWidget::item:selected{background:#0d4948;color:#ffffff;}
QListWidget::item:disabled{color:#6f9296;}
QListWidget#pgn-social-settings-nav{background:transparent;border:0;padding:0;font:600 13px 'Segoe UI';}
QListWidget#pgn-social-settings-nav::item{padding:8px 10px;color:#9fc4c4;}
QListWidget#pgn-social-settings-nav::item:selected{background:#0d4948;color:#ffffff;}
QTableWidget{background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;border:1px solid #17434d;border-radius:10px;font:13px 'Segoe UI';outline:0;}
QTableWidget::item{padding:2px 8px;}
QTableWidget::item:selected{background:#1c525b;color:#ffffff;border:0;}
QHeaderView{background:#0a2a30;border:0;}
QHeaderView::section{font:600 12px 'Segoe UI';color:#8fc9c4;background:#0a2a30;border:0;border-bottom:1px solid #17434d;padding:6px 8px;}
QScrollArea,QWidget#pgn-social-settings-scroll{background:transparent;border:0;}
QScrollBar:vertical{background:transparent;width:10px;margin:0;}
QScrollBar::handle:vertical{background:#1d4a54;border-radius:5px;min-height:28px;}
QScrollBar::handle:vertical:hover{background:#245e69;}
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}
QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}
QToolButton[pgnSwatch="true"]{border:2px solid #061b22;border-radius:13px;min-width:22px;min-height:22px;max-width:22px;max-height:22px;}
QToolButton[pgnSwatch="true"]:checked{border-color:#e8fffb;}
QToolButton[pgnSwatch="true"]:disabled{border-color:#061b22;}
QCheckBox,QToolButton{font:13px 'Segoe UI';}
QTabWidget::pane{border:0;background:transparent;}
QTabBar::tab{min-width:0;min-height:20px;padding:5px 16px;}
QStackedWidget,QDialog QTabWidget,QDialog QTabBar{background:transparent;}
QListWidget::indicator{width:14px;height:14px;border:1px solid #3e6973;border-radius:4px;background:#041418;}
QListWidget::indicator:checked{background:#69efc5;border-color:#9ef5dc;}
QListWidget::indicator:disabled{border-color:#1d4b52;}
QListWidget::indicator:checked:disabled{background:#2c7269;border-color:#2c7269;}
QMessageBox{background:#0b1d24;border:1px solid #2f5560;}
QMessageBox QLabel{color:#d8f1ee;}
)QSS");
}
QLabel* label(const QString& value,const char* role=nullptr){auto* out=new QLabel(value);out->setTextFormat(Qt::PlainText);out->setWordWrap(true);if(role)out->setProperty("pgnRole",role);return out;}
QFrame* panel(){auto* out=new QFrame;out->setProperty("pgnCard",true);return out;}
QPushButton* key(const QString& text,const char* name,bool small=false){auto* out=new QPushButton(text);out->setObjectName(name);out->setCursor(Qt::PointingHandCursor);out->setAutoDefault(false);if(small)out->setProperty("pgn_small",true);return out;}
QIcon dot(const QColor& color){
    QPixmap image(28,28);image.setDevicePixelRatio(2);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);p.setBrush(color);p.drawEllipse(QRectF(2,2,10,10));p.end();
    QIcon icon;for(const auto mode:{QIcon::Normal,QIcon::Selected,QIcon::Active,QIcon::Disabled})icon.addPixmap(image,mode);return icon;}
QString chosen(const QListWidget* list){return list->currentItem()?list->currentItem()->data(IdRole).toString():QString{};}
void choose(QListWidget* list,const QString& id){for(int row=0;row<list->count();++row)if(list->item(row)->data(IdRole).toString()==id){list->setCurrentRow(row);return;}}
// A table as on tab 02: no grid, alternating rows of 24, a 28 header.
QTableWidget* grid(const QStringList& headers,const char* name){
    auto* out=new QTableWidget(0,headers.size());out->setObjectName(name);out->setHorizontalHeaderLabels(headers);out->verticalHeader()->hide();out->verticalHeader()->setDefaultSectionSize(24);
    out->horizontalHeader()->setFixedHeight(28);out->horizontalHeader()->setStretchLastSection(true);out->horizontalHeader()->setHighlightSections(false);out->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
    out->setShowGrid(false);out->setAlternatingRowColors(true);out->setEditTriggers(QAbstractItemView::NoEditTriggers);out->setSelectionBehavior(QAbstractItemView::SelectRows);out->setSelectionMode(QAbstractItemView::SingleSelection);out->setWordWrap(false);
    return out;}
// Columns as wide as what they hold; the last one takes what is left. (Asking the last one its own width too left a
// blank, white end to the header when the page was filled while another page of the window was shown.)
void fit(QTableWidget* table){for(int c=0;c+1<table->columnCount();++c)table->resizeColumnToContents(c);}
// What people wrote is read as text in a tooltip too, never as markup.
void put(QTableWidget* table,int row,int column,const QString& value,const QString& tip={}){auto* item=new QTableWidgetItem(value);item->setToolTip(plainTip(tip.isEmpty()?value:tip));table->setItem(row,column,item);}
qint64 nowMs(){return QDateTime::currentMSecsSinceEpoch();}
QString when(qint64 ms){return QDateTime::fromMSecsSinceEpoch(ms).toString("d MMM HH:mm");}
QVBoxLayout* column(QWidget* parent,int margin=0,int spacing=8){auto* out=new QVBoxLayout(parent);out->setContentsMargins(margin,margin,margin,margin);out->setSpacing(spacing);return out;}
}

QMessageBox* SocialBanQuestion(QWidget* parent,const QString& who,std::function<void(bool purge)> yes){
    auto* box=new QMessageBox(QMessageBox::NoIcon,"Ban member","Ban "+who+"?\n\nThey can no longer write in the chat: every Horizon of this version hides what they send from now on, until the ban is lifted.",QMessageBox::NoButton,parent);
    box->setObjectName("pgn-social-confirm");SocialQuestionText(box);box->setAttribute(Qt::WA_DeleteOnClose);
    auto* purge=new PillSwitch;purge->setText("Also delete all the messages of "+who.left(40));purge->setObjectName("pgn-social-ban-purge");purge->setStyleSheet("font:13px 'Segoe UI';");box->setCheckBox(purge);
    auto* go=box->addButton("Ban",QMessageBox::AcceptRole);go->setObjectName("pgn-social-confirm-yes");go->setProperty("pgn_danger",true);go->setProperty("pgnRole","danger");
    box->setDefaultButton(box->addButton(QMessageBox::Cancel));
    QObject::connect(go,&QPushButton::clicked,box,[yes=std::move(yes),purge]{yes(purge->isChecked());});
    return box;
}
SocialAccessDialog::SocialAccessDialog(social::Identity identity,Rules rules,QVector<social::Participant> people,social::Services services,QString channel,QString member,QWidget* parent,QHash<QString,QString> aliases)
    :QDialog(parent),identity_(std::move(identity)),services_(std::move(services)){
    setObjectName("pgn-social-access-dialog");setWindowTitle("Chat settings");setStyleSheet(sheet());resize(1000,660);setMinimumSize(860,560);
    auto* root=new QHBoxLayout(this);root->setContentsMargins(16,12,16,12);root->setSpacing(16);
    auto* side=new QVBoxLayout;side->setSpacing(8);side->addWidget(label("Chat settings","title"));
    nav_=new QListWidget;nav_->setObjectName("pgn-social-settings-nav");nav_->setFixedWidth(184);nav_->setAccessibleName("Pages of the chat settings");
    nav_->addItems({"Roles","Members","Channels","Bans & timeouts","Activity log"});side->addWidget(nav_,1);
    standing_=label({},"note");standing_->setObjectName("pgn-social-settings-standing");standing_->setFixedWidth(184);side->addWidget(standing_);
    // Said when it is so: an owner's full copy of the rules has reached this Horizon in part only.
    partial_=label("The chat's rules are still arriving: an owner's full copy has not reached this Horizon whole yet. Roles, channels or bans may be missing here for a moment.","note");
    partial_->setObjectName("pgn-social-settings-partial");partial_->setFixedWidth(184);partial_->hide();side->addWidget(partial_);
    auto* about=label("Every change is signed by your wallet and checked again by every Horizon.","note");about->setFixedWidth(184);side->addWidget(about);
    root->addLayout(side);
    auto* body=new QVBoxLayout;body->setSpacing(10);pages_=new QStackedWidget;
    pages_->addWidget(rolesPage());pages_->addWidget(membersPage());pages_->addWidget(channelsPage());pages_->addWidget(sanctionsPage());pages_->addWidget(logPage());body->addWidget(pages_,1);
    auto* foot=new QHBoxLayout;status_=label({},"note");status_->setObjectName("pgn-social-access-status");foot->addWidget(status_,1);
    // A decision being signed, then applied, shows the outline of every read in progress in Horizon (loading_outline.h).
    working_=key("Working","pgn-social-settings-working",true);working_->setFocusPolicy(Qt::NoFocus);working_->setAttribute(Qt::WA_TransparentForMouseEvents);working_->hide();foot->addWidget(working_);
    new LoadingOutline(working_,[this]{return !busy_?QString{}:settling_?QString::fromUtf8("Applying\u2026"):QString::fromUtf8("Signing\u2026");});
    auto* close=key("Close","pgn-social-settings-close");foot->addWidget(close);connect(close,&QPushButton::clicked,this,&QDialog::close);body->addLayout(foot);
    root->addLayout(body,1);
    connect(nav_,&QListWidget::currentRowChanged,pages_,&QStackedWidget::setCurrentIndex);nav_->setCurrentRow(0);
    setRules(std::move(rules),std::move(people),std::move(aliases));
    if(!member.isEmpty())openMember(member);else if(!channel.isEmpty())openChannel(channel);
}
void SocialAccessDialog::setRules(Rules rules,QVector<social::Participant> people,QHash<QString,QString> aliases){
    aliases_=std::move(aliases);
    const bool moved=settling_&&rules&&rules!=settledFrom_;
    rules_=rules?std::move(rules):std::make_shared<const gov::State>(gov::defaults({}));people_=std::move(people);
    names_.clear();shown_.clear();for(const auto& person:people_)names_.insert(person.id,person.name);
    if(partial_)partial_->setVisible(rules_->incomplete);
    if(moved)settled();else refresh();
}
void SocialAccessDialog::openMember(const QString& id){
    if(!gov::memberText(id))return;
    if(!names_.contains(id))added_.insert(id);
    gather();member_=shownAs_.value(id,id);memberRolesDirty_=false;nav_->setCurrentRow(1);fillMembers();
}
void SocialAccessDialog::openChannel(const QString& id){
    if(!rules_->rooms.contains(id)||roomDirty_)return;
    room_="c:"+id;nav_->setCurrentRow(2);fillRooms();
}
QString SocialAccessDialog::name(const QString& id)const{
    auto it=shown_.constFind(id);if(it==shown_.cend()){
        const auto given=names_.value(id);it=shown_.insert(id,SocialDisplayName(id,rules_->owner(id)?social::bareName(given):given));}
    return *it;
}
QStringList SocialAccessDialog::everyone()const{return all_;}
// Everyone these settings may name: the owners, who wrote in the chat, who holds a role or a sanction, who was added here.
void SocialAccessDialog::gather(){
    QStringList out;QSet<QString> seen;const auto add=[&](const QString& id){if(!seen.contains(id)&&gov::memberText(id)){seen.insert(id);out<<id;}};
    for(const auto& owner:rules_->owners)add(owner);
    for(const auto& person:people_)add(person.id);
    for(auto it=rules_->grants.cbegin();it!=rules_->grants.cend();++it)add(it.key());
    for(auto it=rules_->bans.cbegin();it!=rules_->bans.cend();++it)add(it.key());
    for(auto it=rules_->mutes.cbegin();it!=rules_->mutes.cend();++it)add(it.key());
    for(auto it=rules_->wipes.cbegin();it!=rules_->wipes.cend();++it)add(it.key());
    for(const auto& id:added_)add(id);
    // Highest first, then by name: the order of the members column.
    QHash<QString,int> rank;for(const auto& id:out)rank.insert(id,rules_->rank(id));
    std::stable_sort(out.begin(),out.end(),[&](const QString& a,const QString& b){const int x=rank.value(a),y=rank.value(b);return x!=y?x>y:QString::compare(name(a),name(b),Qt::CaseInsensitive)<0;});
    // One person, one line, whatever the codes that speak for it: the line carries the code with the highest rank.
    codes_=out;all_.clear();shownAs_.clear();QHash<QString,QString> kept;
    for(const auto& id:out){const auto person=aliases_.value(id,id);if(!kept.contains(person)){kept.insert(person,id);all_<<id;}shownAs_.insert(id,kept.value(person));}
}
// Why the network would refuse this decision from this identity; empty when it would count. The interface offers
// nothing else than what this says.
QString SocialAccessDialog::refused(const QJsonObject& decision)const{
    if(!services_.govern)return "Read only: this Horizon is not connected to the chat yet.";
    const auto now=nowMs();
    if(rules_->muted(identity_.subject,now))return "You are timed out.";
    if(const auto shape=gov::opError(decision);!shape.isEmpty())return shape;
    return gov::refusal(*rules_,identity_.subject,decision,qMax(now,rules_->latest+1));
}
void SocialAccessDialog::say(const QString& text,bool problem){
    status_->setText(text.left(300));status_->setToolTip(text);status_->setProperty("pgnRole",problem?"problem":"note");status_->style()->unpolish(status_);status_->style()->polish(status_);
}
void SocialAccessDialog::ask(const QString& title,const QString& body,const QString& act,std::function<void()> yes,bool danger){
    auto* box=new QMessageBox(QMessageBox::NoIcon,title,body,QMessageBox::NoButton,this);box->setObjectName("pgn-social-confirm");SocialQuestionText(box);box->setAttribute(Qt::WA_DeleteOnClose);
    auto* go=box->addButton(act,QMessageBox::AcceptRole);go->setObjectName("pgn-social-confirm-yes");go->setProperty(danger?"pgn_danger":"pgn_primary",true);
    box->setDefaultButton(box->addButton(QMessageBox::Cancel));
    connect(go,&QPushButton::clicked,box,[yes=std::move(yes)]{yes();});box->open();
}
// One or several decisions, signed together. First a rehearsal that signs nothing: it says whether every Horizon
// would accept them and what, of other members' work, could not be kept. Then the real thing; nothing shows as
// done before this node has read it back and applied it.
void SocialAccessDialog::decide(QJsonArray decisions,QString doing,bool preview){
    if(busy_||decisions.isEmpty())return;
    if(!services_.govern){say("Read only: this Horizon is not connected to the chat yet.",true);return;}
    busy_=true;say(doing+QString::fromUtf8("\u2026"));refresh();
    const QPointer<SocialAccessDialog> weak(this);const auto generation=++generation_;
    // A node that does not answer never locks the window.
    QTimer::singleShot(45000,this,[weak,generation]{if(!weak||weak->generation_!=generation||!weak->busy_||weak->settling_)return;weak->busy_=false;
        weak->say("Your node has not answered yet. Horizon keeps sending the decision; this window shows it once it is read back.",true);weak->refresh();});
    services_.govern({identity_,QUuid::createUuid().toString(QUuid::WithoutBraces),decisions,preview},[weak,generation,decisions,doing,preview](social::GovernResult result){
        if(!weak||weak->generation_!=generation)return;auto& d=*weak;d.busy_=false;
        if(!result.accepted){d.say("Refused: "+result.reason,true);d.refresh();return;}
        if(preview){
            if(result.lost.isEmpty()){d.decide(decisions,doing,false);return;}
            d.say({});d.refresh();
            auto lost=result.lost.mid(0,10);if(result.lost.size()>10)lost<<QString("and %1 more").arg(result.lost.size()-10);
            d.ask("Some decisions cannot be kept","This takes a right away from someone. What that member decided with it is normally kept under your name, but you may not decide the following yourself, so it would be undone:\n\n- "+lost.join("\n- ")+"\n\nContinue?",
                  "Continue",[weak,decisions,doing]{if(weak)weak->decide(decisions,doing,false);},true);
            return;
        }
        // Accepted by this node; the window stays as it is until the node has read it back and the new state arrives.
        d.busy_=true;d.settling_=true;d.settledFrom_=d.rules_;d.say("Signed and accepted by your node. Applying"+QString::fromUtf8("\u2026"));d.refresh();
        QTimer::singleShot(15000,weak.data(),[weak,generation]{if(weak&&weak->generation_==generation&&weak->settling_)weak->settled();});
        if(d.decided)d.decided();
    });
}
void SocialAccessDialog::settled(){
    settling_=false;busy_=false;settledFrom_.reset();roleDirty_=roomDirty_=memberRolesDirty_=false;
    if(!roleExpected_.isEmpty()&&rules_->roles.contains(roleExpected_))role_=roleExpected_;else if(role_=="@new")role_.clear();
    if(!roomExpected_.isEmpty())room_=roomExpected_;else if(room_.startsWith("@new"))room_.clear();
    roleExpected_.clear();roomExpected_.clear();banReason_->clear();
    say("Done. Every Horizon that reads the chat now applies it.");refresh();
}
void SocialAccessDialog::refresh(){if(working_)working_->setVisible(busy_);
    const auto me=identity_.subject;QString standing;
    if(rules_->owners.isEmpty())standing="No owner is written in this Horizon yet: nothing can be changed.";
    else if(rules_->owner(me))standing="You are an owner: every permission.";
    else if(const auto mine=rules_->rolesOf(me);!mine.isEmpty())standing="Your highest role: "+mine.first().name+".";
    else standing="You have no role: these settings are read only for you.";
    standing_->setText(standing);
    // The log of decisions is for those who moderate (Alex, 22 Dec 2026).
    bool staff=rules_->owner(me);for(const auto& permission:gov::catalog())staff|=rules_->has(me,permission.id);
    nav_->item(4)->setHidden(!staff);if(!staff&&nav_->currentRow()==4)nav_->setCurrentRow(0);
    gather();fillRoles();fillMembers();fillRooms();fillSanctions();fillLog();
}

// ---------------------------------------------------------------- Roles
QWidget* SocialAccessDialog::rolesPage(){
    auto* page=new QWidget;auto* row=new QHBoxLayout(page);row->setContentsMargins(0,0,0,0);row->setSpacing(12);
    auto* left=new QVBoxLayout;left->setSpacing(8);left->addWidget(label("ROLES, HIGHEST FIRST","section"));
    roles_=new QListWidget;roles_->setObjectName("pgn-social-role-list");roles_->setFixedWidth(230);roles_->setAccessibleName("Roles, highest first");left->addWidget(roles_,1);
    createRole_=key("Create role","pgn-social-create-role");left->addWidget(createRole_);
    auto* order=new QHBoxLayout;order->setSpacing(8);roleUp_=key("Move up","pgn-social-role-up",true);roleDown_=key("Move down","pgn-social-role-down",true);order->addWidget(roleUp_);order->addWidget(roleDown_);left->addLayout(order);
    restoreRole_=key(QString::fromUtf8("Restore a deleted role\u2026"),"pgn-social-restore-role",true);left->addWidget(restoreRole_);connect(restoreRole_,&QPushButton::clicked,this,[this]{restoreMenu(false);});
    row->addLayout(left);
    auto* editor=panel();auto* box=column(editor,14,10);roleTitle_=label({},"title");box->addWidget(roleTitle_);
    roleTabs_=new QTabWidget;roleTabs_->setObjectName("pgn-social-role-tabs");roleTabs_->setDocumentMode(true);roleTabs_->tabBar()->setDrawBase(false);box->addWidget(roleTabs_,1);
    // Display
    // In a scroll area: the Owners line adds two panels that do not fit the height of the window with the rest.
    auto* display=new QWidget;display->setObjectName("pgn-social-settings-scroll");auto* db=column(display,4,10);db->addSpacing(6);db->addWidget(label("ROLE NAME","section"));
    roleName_=new QLineEdit;roleName_->setObjectName("pgn-social-role-name");roleName_->setMaxLength(32);db->addWidget(roleName_);
    db->addWidget(label("ROLE COLOUR","section"));auto* colours=new QHBoxLayout;colours->setSpacing(8);
    const auto swatch=[&](const QString& colour,const QString& tip){auto* out=new QToolButton;out->setProperty("pgnSwatch",true);out->setProperty("pgnColor",colour);out->setCheckable(true);out->setCursor(Qt::PointingHandCursor);out->setToolTip(tip);
        out->setObjectName("pgn-social-role-colour-"+QString::number(swatches_.size()));out->setStyleSheet(QString("QToolButton{background:%1;}").arg(colour.isEmpty()?QString("#0a2830"):colour));
        if(colour.isEmpty())out->setText(QString::fromUtf8("\u2013"));
        connect(out,&QToolButton::clicked,this,[this,colour]{roleColor_=colour;for(auto* each:swatches_)each->setChecked(each->property("pgnColor").toString()==colour);roleDirty_=true;checkRole();});
        swatches_<<out;colours->addWidget(out);};
    swatch({},"No colour");for(const auto* colour:Swatches)swatch(QString::fromLatin1(colour),QString::fromLatin1(colour));
    colours->addStretch();db->addLayout(colours);
    db->addWidget(label("Members show the colour of their highest coloured role, in the conversation and in the members column.","note"));
    auto* apart=new PillSwitch;apart->setText("Show these members apart in the members column");apart->setObjectName("pgn-social-role-hoist");hoist_=apart;db->addWidget(apart,0,Qt::AlignLeft);
    // Owners only, on the Owners line: the code I wrote with before I renewed it.
    ownerRenew_=panel();ownerRenew_->setObjectName("pgn-social-owner-renew");auto* renew=column(ownerRenew_,12,8);renew->addWidget(label("YOU RENEWED YOUR CHAT CODE?","section"));
    renew->addWidget(label("Paste the chat identity you wrote with before, and say since when it must no longer be trusted. What it had decided until then stays in force under your name; what it signs afterwards counts for nothing. Choose an earlier moment if a copy of it was stolen.","note"));
    auto* heirRow=new QHBoxLayout;heirRow->setSpacing(8);ownerOld_=new QLineEdit;ownerOld_->setObjectName("pgn-social-owner-old");ownerOld_->setMaxLength(44);ownerOld_->setPlaceholderText(QString::fromUtf8("0014\u2026 (your former chat identity, 44 characters)"));heirRow->addWidget(ownerOld_,1);
    ownerUntil_=new QComboBox;ownerUntil_->setObjectName("pgn-social-owner-until");
    for(const auto& [text,back]:std::initializer_list<std::pair<const char*,qint64>>{{"Trusted until now",0},{"Until 1 hour ago",3600000},{"Until 1 day ago",86400000},{"Until 3 days ago",3*86400000LL},{"Until 7 days ago",7*86400000LL}})ownerUntil_->addItem(QString::fromLatin1(text),back);
    heirRow->addWidget(ownerUntil_);ownerHeir_=key("Take over its decisions","pgn-social-owner-heir",true);heirRow->addWidget(ownerHeir_);renew->addLayout(heirRow);
    ownerFormers_=label({},"note");ownerFormers_->setObjectName("pgn-social-owner-formers");renew->addWidget(ownerFormers_);db->addWidget(ownerRenew_);
    connect(ownerOld_,&QLineEdit::textChanged,this,[this]{checkRole();});
    connect(ownerHeir_,&QPushButton::clicked,this,[this]{const auto old=ownerOld_->text().trimmed().toLower();const auto back=ownerUntil_->currentData().toLongLong();
        ask("Former chat identity","Take over what "+old.left(8)+QString::fromUtf8("\u2026")+old.right(6)+" decided "+(back?QString("until ")+when(nowMs()-back):QString("until now"))+"?\n\nEvery Horizon then reads those decisions as yours, and ignores whatever that identity signs after that moment.",
            "Take over",[this,old,back]{ownerOld_->clear();decide({gov::ops::heir(old,nowMs()-back)},"Taking over your former identity",false);});});
    // Owners only: two owners out of three set aside the one whose miner was stolen.
    ownerVote_=panel();ownerVote_->setObjectName("pgn-social-owner-vote");auto* vote=column(ownerVote_,12,8);vote->addWidget(label("AN OWNER'S MINER WAS STOLEN?","section"));
    vote->addWidget(label("Two owners out of three can set the third aside. From the moment you choose, whatever that owner signs counts for nothing on every Horizon, even if the thief renews the chat code; what it had decided before stays in force. If you do not know when the theft happened, choose 7 days: nothing can then be slipped in with an older date. A vote can be withdrawn.","note"));
    ownerVoteFrom_=new QComboBox;ownerVoteFrom_->setObjectName("pgn-social-owner-vote-from");
    for(const auto& [text,back]:std::initializer_list<std::pair<const char*,qint64>>{{"Ignore what it signs from now on",0},{"From 1 hour ago",3600000},{"From 1 day ago",86400000},{"From 3 days ago",3*86400000LL},{"From 7 days ago",7*86400000LL}})ownerVoteFrom_->addItem(QString::fromLatin1(text),back);
    vote->addWidget(ownerVoteFrom_,0,Qt::AlignLeft);ownerVoteRows_=new QVBoxLayout;ownerVoteRows_->setSpacing(6);vote->addLayout(ownerVoteRows_);db->addWidget(ownerVote_);
    db->addStretch();
    roleDanger_=new QFrame;roleDanger_->setProperty("pgnDanger",true);auto* danger=column(roleDanger_,12,8);danger->addWidget(label("DELETE THIS ROLE","section"));
    danger->addWidget(label("Its members keep their other roles. What they decided with this role stays in force under your name, when you may decide it yourself.","note"));
    deleteRole_=key(QString::fromUtf8("Delete role\u2026"),"pgn-social-delete-role");deleteRole_->setProperty("pgn_danger",true);danger->addWidget(deleteRole_,0,Qt::AlignLeft);db->addWidget(roleDanger_);
    {auto* around=new QScrollArea;around->setObjectName("pgn-social-role-display-scroll");around->setWidgetResizable(true);around->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);around->setWidget(display);roleTabs_->addTab(around,"Display");}
    // Permissions
    auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);auto* inside=new QWidget;inside->setObjectName("pgn-social-settings-scroll");auto* pb=column(inside,4,8);pb->addSpacing(6);
    auto* ready=new QHBoxLayout;ready->setSpacing(8);ready->addWidget(label("Start from a profile:","note"));
    const auto profile=[&](const QString& text,const char* name,QStringList held){auto* out=key(text,name,true);profiles_<<out;ready->addWidget(out);
        connect(out,&QPushButton::clicked,this,[this,held]{for(auto it=permissions_.begin();it!=permissions_.end();++it)if(it.value()->isEnabled()||!held.contains(it.key())){QSignalBlocker guard(it.value());it.value()->setChecked(held.contains(it.key())&&it.value()->isEnabled());}roleDirty_=true;checkRole();});};
    profile("Administrator","pgn-social-profile-administrator",gov::administratorPermissions());profile("Moderator","pgn-social-profile-moderator",gov::moderatorPermissions());profile("Normal user","pgn-social-profile-user",gov::memberPermissions());
    ready->addStretch();pb->addLayout(ready);
    QString group;
    for(const auto& permission:gov::catalog()){
        if(permission.group!=group){group=permission.group;pb->addSpacing(4);pb->addWidget(label(group.toUpper(),"section"));}
        auto* line=new QHBoxLayout;line->setSpacing(12);auto* words=new QVBoxLayout;words->setSpacing(1);words->addWidget(label(permission.name,"value"));words->addWidget(label(permission.about,"note"));line->addLayout(words,1);
        auto* on=new PillSwitch;on->setText("Allow");on->setObjectName("pgn-social-permission-"+permission.id);on->setAccessibleName(permission.name);permissions_.insert(permission.id,on);line->addWidget(on,0,Qt::AlignTop);pb->addLayout(line);
        connect(on,&QCheckBox::toggled,this,[this]{if(roleLoading_)return;roleDirty_=true;checkRole();});
    }
    pb->addSpacing(4);pb->addWidget(label("Everyone reads every channel and removes their own messages. Who may write in a channel is chosen in Channels.","note"));pb->addStretch();
    scroll->setWidget(inside);roleTabs_->addTab(scroll,"Permissions");
    // Members
    auto* holders=new QWidget;auto* hb=column(holders,4,8);hb->addSpacing(6);roleMemberSearch_=new QLineEdit;roleMemberSearch_->setObjectName("pgn-social-role-member-search");roleMemberSearch_->setPlaceholderText("Search a member");roleMemberSearch_->setClearButtonEnabled(true);hb->addWidget(roleMemberSearch_);
    roleMembers_=new QListWidget;roleMembers_->setObjectName("pgn-social-role-members");roleMembers_->setAccessibleName("Members holding this role");hb->addWidget(roleMembers_,1);
    hb->addWidget(label("Tick the members who hold this role. Someone who never wrote in the chat is added from the Members page, with their identity.","note"));
    roleTabs_->addTab(holders,"Members");
    auto* bottom=new QHBoxLayout;bottom->setSpacing(8);roleNote_=label({},"note");roleNote_->setObjectName("pgn-social-role-note");bottom->addWidget(roleNote_,1);
    discardRole_=key("Discard","pgn-social-discard-role");saveRole_=key("Save changes","pgn-social-save-role");saveRole_->setProperty("pgn_primary",true);bottom->addWidget(discardRole_);bottom->addWidget(saveRole_);box->addLayout(bottom);
    row->addWidget(editor,1);
    connect(roles_,&QListWidget::currentRowChanged,this,[this]{const auto id=chosen(roles_);if(id.isEmpty()||id==role_)return;
        if(roleDirty_||role_=="@new"){QSignalBlocker guard(roles_);choose(roles_,role_);say("Save or discard your changes to this role first.",true);return;}
        role_=id;loadRole();});
    connect(roleName_,&QLineEdit::textEdited,this,[this]{roleDirty_=true;checkRole();});
    connect(hoist_,&QCheckBox::toggled,this,[this]{if(roleLoading_)return;roleDirty_=true;checkRole();});
    connect(roleMemberSearch_,&QLineEdit::textChanged,this,[this]{fillRoleMembers();});
    connect(roleMembers_,&QListWidget::itemChanged,this,[this](QListWidgetItem* item){const auto id=item->data(IdRole).toString();if(item->checkState()==Qt::Checked)roleHolders_.insert(id);else roleHolders_.remove(id);roleDirty_=true;checkRole();});
    connect(createRole_,&QPushButton::clicked,this,[this]{if(roleDirty_){say("Save or discard your changes to this role first.",true);return;}role_="@new";roleDirty_=false;roleTabs_->setCurrentIndex(0);fillRoles();roleName_->setFocus();roleName_->selectAll();});
    connect(discardRole_,&QPushButton::clicked,this,[this]{roleDirty_=false;if(role_=="@new")role_.clear();say({});fillRoles();});
    connect(saveRole_,&QPushButton::clicked,this,[this]{saveRole();});
    connect(deleteRole_,&QPushButton::clicked,this,[this]{removeRole();});
    connect(roleUp_,&QPushButton::clicked,this,[this]{moveRole(1);});connect(roleDown_,&QPushButton::clicked,this,[this]{moveRole(-1);});
    return page;
}
void SocialAccessDialog::fillRoles(){
    QHash<QString,int> holders;for(auto it=rules_->grants.cbegin();it!=rules_->grants.cend();++it)for(const auto& id:*it)++holders[id];
    const auto ordered=rules_->orderedRoles();
    if(role_.isEmpty()||(role_!="@new"&&role_!="@owners"&&!rules_->roles.contains(role_))){role_=ordered.isEmpty()?QString("@owners"):ordered.first().id;roleDirty_=false;}
    {QSignalBlocker guard(roles_);roles_->clear();
     auto* owners=new QListWidgetItem(dot(SocialDark::color(SocialDark::Gold)),"Owners",roles_);owners->setData(IdRole,"@owners");owners->setToolTip(QString("%1 owner%2, written in Horizon itself").arg(rules_->owners.size()).arg(QString(rules_->owners.size()==1?"":"s")));
     if(role_=="@new"){auto* fresh=new QListWidgetItem(dot(SocialDark::roleColor(roleColor_,SocialDark::TextMuted)),"New role",roles_);fresh->setData(IdRole,"@new");}
     for(const auto& role:ordered){auto* item=new QListWidgetItem(dot(SocialDark::roleColor(role.color,SocialDark::TextMuted)),role.name,roles_);item->setData(IdRole,role.id);
         const int count=holders.value(role.id);item->setToolTip(role.id=="everyone"?QString("Everyone in the chat"):QString("%1 member%2").arg(count).arg(QString(count==1?"":"s")));}
     choose(roles_,role_);}
    loadRole();
}
void SocialAccessDialog::loadRole(){
    const bool owners=role_=="@owners";const auto existing=rules_->roles.constFind(role_);const bool known=existing!=rules_->roles.cend();
    if(!roleDirty_){
        roleLoading_=true;gov::Role role;if(known)role=*existing;else if(!owners)role.name="new role";
        roleName_->setText(owners?QString("Owners"):role.name);roleColor_=role.color;
        for(auto* swatch:swatches_)swatch->setChecked(!owners&&swatch->property("pgnColor").toString()==roleColor_);
        hoist_->setChecked(role.hoist||owners);
        for(auto it=permissions_.begin();it!=permissions_.end();++it)it.value()->setChecked(owners||role.perms.contains(it.key()));
        roleHolders_.clear();if(owners)roleHolders_=rules_->owners;else for(auto it=rules_->grants.cbegin();it!=rules_->grants.cend();++it)if(it->contains(role_))roleHolders_.insert(it.key());
        roleLoading_=false;
    }
    fillRoleMembers();checkRole();
}
void SocialAccessDialog::fillRoleMembers(){
    QSignalBlocker guard(roleMembers_);roleMembers_->clear();
    const bool owners=role_=="@owners",all=role_=="everyone";const auto needle=roleMemberSearch_->text().trimmed();
    const auto existing=rules_->roles.constFind(role_);
    const bool reach=bool(services_.govern)&&!busy_&&rules_->level(identity_.subject,gov::perm::Roles)>(existing==rules_->roles.cend()?0:existing->position);
    auto ids=everyone();std::stable_sort(ids.begin(),ids.end(),[this](const QString& a,const QString& b){return roleHolders_.contains(a)&&!roleHolders_.contains(b);});
    for(const auto& id:ids){
        if(owners&&!rules_->owner(id))continue;const auto shown=name(id);
        if(!needle.isEmpty()&&!shown.contains(needle,Qt::CaseInsensitive)&&!id.contains(needle,Qt::CaseInsensitive))continue;
        auto* item=new QListWidgetItem(shown,roleMembers_);item->setData(IdRole,id);item->setToolTip(id);
        // A tick shows who holds the role; it can be changed only by who may give this role.
        if(!owners&&!all){item->setFlags(reach?item->flags()|Qt::ItemIsUserCheckable:item->flags()&~Qt::ItemIsUserCheckable);item->setCheckState(roleHolders_.contains(id)?Qt::Checked:Qt::Unchecked);}
    }
}
QJsonObject SocialAccessDialog::roleDecision(int position)const{
    const auto existing=rules_->roles.constFind(role_);const bool known=existing!=rules_->roles.cend();
    gov::Role role;role.id=known?role_:gov::freshId(roleName_->text().trimmed(),rules_->roles.keys());
    role.name=role_=="everyone"?QString("Everyone"):roleName_->text().trimmed();role.color=role_=="everyone"?QString{}:roleColor_;role.hoist=role_!="everyone"&&hoist_->isChecked();
    role.position=position>=0?position:known?existing->position:1;
    for(const auto& permission:gov::catalog())if(permissions_.value(permission.id)->isChecked())role.perms<<permission.id;
    return gov::ops::role(role);
}
void SocialAccessDialog::checkRole(){
    const bool owners=role_=="@owners",fresh=role_=="@new",all=role_=="everyone";const auto existing=rules_->roles.constFind(role_);const bool known=existing!=rules_->roles.cend();
    const auto me=identity_.subject;const int mine=rules_->level(me,gov::perm::Roles),height=known?existing->position:0;
    const bool reach=!owners&&bool(services_.govern)&&!busy_&&mine>height;   // this role stands below the height I manage roles from
    roleTitle_->setText(owners?QString("Owners"):fresh?QString("New role"):known?existing->name:QString{});
    roleName_->setEnabled(reach&&!all);hoist_->setEnabled(reach&&!all);for(auto* swatch:swatches_)swatch->setEnabled(reach&&!all);
    for(auto it=permissions_.begin();it!=permissions_.end();++it){
        // Only a permission one holds, from above the role, can be passed on; any can be taken back.
        const bool may=reach&&(rules_->owner(me)||rules_->level(me,it.key())>height||(known&&existing->perms.contains(it.key())));
        it.value()->setEnabled(may);it.value()->setToolTip(may||!reach?QString{}:QString("You can only give a permission you hold yourself, to a role below yours."));}
    for(auto* profile:profiles_)profile->setEnabled(reach);
    roleDanger_->setVisible(known&&!all);deleteRole_->setEnabled(reach&&known&&!all);
    {const bool mine=owners&&rules_->owner(me)&&bool(services_.govern);ownerRenew_->setVisible(mine);
     const auto old=ownerOld_->text().trimmed().toLower();const auto why=!gov::memberText(old)?QString("A chat identity is 0014 followed by 40 characters."):refused(gov::ops::heir(old,nowMs()));
     ownerHeir_->setEnabled(mine&&!busy_&&why.isEmpty());ownerHeir_->setToolTip(old.isEmpty()?QString{}:why);
     QStringList lines;for(auto it=rules_->formers.cbegin();it!=rules_->formers.cend();++it)lines<<it.key().left(8)+QString::fromUtf8("\u2026")+it.key().right(6)+" was "+name(it->heir)+" until "+when(it->until);
     lines.sort();ownerFormers_->setText(lines.isEmpty()?QString{}:"Former identities: "+lines.join(QString::fromUtf8(" \u00b7 ")));ownerFormers_->setVisible(!lines.isEmpty());}
    {const bool mine=owners&&rules_->owner(me)&&bool(services_.govern)&&rules_->ownerNames.size()>=3;ownerVote_->setVisible(mine);
     if(mine){
      const auto self=rules_->ownerOf(me);QStringList others=rules_->ownerNames.values();others.removeAll(self);others.sort();
      // The owner as members know it: the name of one of the chat identities that speak for it.
      const auto called=[this](const QString& owner){QString code;for(auto it=rules_->ownerCodes.cbegin();it!=rules_->ownerCodes.cend();++it)if(*it==owner&&(code.isEmpty()||it.key()<code))code=it.key();return name(code.isEmpty()?owner:code);};
      QString shape=busy_?QString("busy"):QString("free");for(const auto& word:rules_->votes)shape+="|"+word.voter+">"+word.target;
      for(auto it=rules_->ousted.cbegin();it!=rules_->ousted.cend();++it)shape+="|x"+it.key()+QString::number(it->from);
      for(const auto& other:others)shape+="|"+other+"="+called(other);
      if(shape!=ownerVoteShape_){ownerVoteShape_=shape;   // built again only when something changed
       while(auto* item=ownerVoteRows_->takeAt(0)){delete item->widget();delete item;}   // never from a click on one of these rows: their buttons only open a question
       int index=0;
       for(const auto& other:others){
        QStringList voters;bool voted=false;for(const auto& word:rules_->votes)if(word.target==other){voters<<called(word.voter);if(word.voter==self)voted=true;}
        const auto out=rules_->ousted.constFind(other);
        const QString state=out!=rules_->ousted.cend()?"set aside: nothing it signs since "+when(out->from)+" counts (voted by "+voters.join(" and ")+")"
                           :voters.isEmpty()?QString("no vote"):QString("%1 vote of the 2 needed (%2)").arg(voters.size()).arg(voters.join(", "));
        auto* row=new QWidget;auto* line=new QHBoxLayout(row);line->setContentsMargins(0,0,0,0);line->setSpacing(8);
        auto* text=label(called(other)+QString::fromUtf8(" \u2014 ")+state,"value");text->setObjectName("pgn-social-owner-vote-state-"+QString::number(index));line->addWidget(text,1);
        const auto decision=voted?gov::ops::unoust(other):gov::ops::oust(other,nowMs());const auto why=refused(decision);
        auto* act=key(voted?QString("Withdraw my vote"):QString::fromUtf8("Vote to set aside\u2026"),"pgn-social-owner-vote-act",true);act->setObjectName("pgn-social-owner-vote-"+QString::number(index));
        act->setProperty("pgn_owner",other);if(!voted)act->setProperty("pgn_danger",true);act->setEnabled(!busy_&&why.isEmpty());act->setToolTip(why);line->addWidget(act);
        const auto shown=called(other);
        connect(act,&QPushButton::clicked,this,[this,other,voted,shown]{
         if(voted){ask("Owners","Withdraw your vote to set "+shown+" aside?\n\nWith fewer than two votes, this owner decides again, and what it signed meanwhile counts again.","Withdraw my vote",[this,other,shown]{decide({gov::ops::unoust(other)},"Withdrawing your vote about "+shown,false);});return;}
         const auto back=ownerVoteFrom_->currentData().toLongLong();
         ask("Owners","Vote to set the owner "+shown+" aside?\n\nOnce a second owner votes too, every Horizon ignores whatever this owner signs "+(back?QString("since ")+when(nowMs()-back):QString("from now on"))
             +", even under a renewed chat code. What it decided before stays in force under the name of one of the two voters.\n\nUse this only when the miner of this owner is no longer in its hands.",
             "Vote to set aside",[this,other,shown,back]{decide({gov::ops::oust(other,nowMs()-back)},"Voting to set "+shown+" aside",false);},true);});
        ownerVoteRows_->addWidget(row);++index;}
      }
     }else ownerVoteShape_.clear();}
    QString no;
    if(owners)no=rules_->owners.isEmpty()?QString("No owner is written in this Horizon yet. Until one is, nobody can change roles or channels.")
                                         :QString("Owners are miners named in Horizon itself; the chain says which chat identities speak for them. They hold every permission and cannot be changed from here.");
    else if(!services_.govern)no="Read only: this Horizon is not connected to the chat yet.";
    else if(!all&&!gov::nameText(roleName_->text().trimmed(),32))no="A role needs a name of 1 to 32 characters.";
    else no=refused(roleDecision());
    const bool changed=fresh||roleDirty_;
    saveRole_->setEnabled(!busy_&&!owners&&changed&&no.isEmpty());discardRole_->setEnabled(!busy_&&changed);
    const bool problem=!no.isEmpty()&&(owners||changed||!reach);
    roleNote_->setText(problem?no:all?QString("The role everyone holds. Only its permissions can be changed."):QString{});
    roleNote_->setProperty("pgnRole",problem&&changed?"problem":"note");roleNote_->style()->unpolish(roleNote_);roleNote_->style()->polish(roleNote_);
    // Order: among the roles I may move, one step at a time.
    QVector<gov::Role> movable;for(const auto& role:rules_->orderedRoles())if(role.id!="everyone"&&role.position<mine)movable.prepend(role);
    int index=-1;for(int i=0;i<movable.size();++i)if(movable[i].id==role_)index=i;
    const bool order=!busy_&&!roleDirty_&&bool(services_.govern)&&index>=0;
    roleUp_->setEnabled(order&&index+1<movable.size());roleDown_->setEnabled(order&&index>0);
    createRole_->setEnabled(!busy_&&bool(services_.govern)&&mine>1&&!fresh&&rules_->roles.size()<gov::MaxRoles);
    createRole_->setToolTip(mine>1?QString{}:QString("Creating roles needs the permission \"Manage roles\"."));
    bool back=false;for(const auto& gone:rules_->removedRoles)back|=refused(gov::ops::role(gone)).isEmpty();
    restoreRole_->setVisible(back);restoreRole_->setEnabled(!busy_&&!roleDirty_&&!fresh);
}
void SocialAccessDialog::saveRole(){
    const bool fresh=role_=="@new";const auto existing=rules_->roles.constFind(role_);if(!fresh&&existing==rules_->roles.cend())return;
    const auto me=identity_.subject;QJsonArray decisions;QString id=role_;
    if(fresh){
        id=gov::freshId(roleName_->text().trimmed(),rules_->roles.keys());if(id.isEmpty()){say("Choose another name for this role.",true);return;}
        // A new role starts just above everyone, as in Discord. When no room is left there, the roles below mine
        // are spaced out again, in the same order.
        QVector<gov::Role> below;for(const auto& role:rules_->orderedRoles())if(role.id!="everyone")below.prepend(role);   // lowest first
        int position=below.isEmpty()?100:below.first().position/2;
        if(position<1){
            const int mine=rules_->level(me,gov::perm::Roles),ceiling=qMin(mine,gov::MaxPosition+1);
            QVector<gov::Role> movable;for(const auto& role:below)if(role.position<ceiling)movable<<role;
            const int step=ceiling/(movable.size()+2);
            if(step<1){say("There is no room left below your own role.",true);return;}
            for(int i=movable.size()-1;i>=0;--i){auto role=movable[i];const int wanted=step*(i+2);if(role.position!=wanted){role.position=wanted;decisions.append(gov::ops::role(role));}}
            position=step;
        }
        decisions.append(roleDecision(position));roleExpected_=id;
    }
    else if(const auto decision=roleDecision();gov::roleOf(decision)!=*existing)decisions.append(decision);
    QSet<QString> before;if(!fresh)for(auto it=rules_->grants.cbegin();it!=rules_->grants.cend();++it)if(it->contains(role_))before.insert(it.key());
    if(id!="everyone"){
        for(const auto& member:roleHolders_)if(!before.contains(member))decisions.append(gov::ops::grant(member,id));
        for(const auto& member:before)if(!roleHolders_.contains(member))decisions.append(gov::ops::revoke(member,id));
    }
    if(decisions.isEmpty()){roleDirty_=false;say("Nothing to save.");checkRole();return;}
    if(decisions.size()>gov::MaxOps){say("Too many changes at once: save the role first, then its members in smaller groups.",true);return;}
    decide(decisions,fresh?"Creating the role":"Saving the role");
}
void SocialAccessDialog::moveRole(int direction){
    const int mine=rules_->level(identity_.subject,gov::perm::Roles);
    QVector<gov::Role> movable;for(const auto& role:rules_->orderedRoles())if(role.id!="everyone"&&role.position<mine)movable.prepend(role);   // lowest first
    int index=-1;for(int i=0;i<movable.size();++i)if(movable[i].id==role_)index=i;
    const int other=index+direction;if(index<0||other<0||other>=movable.size())return;
    QJsonArray decisions;auto a=movable[index],b=movable[other];
    if(a.position!=b.position){std::swap(a.position,b.position);decisions.append(gov::ops::role(a));decisions.append(gov::ops::role(b));}
    else{   // two roles at one height: space out the roles I may move, in the wanted order
        movable.swapItemsAt(index,other);const int ceiling=qMin(mine,gov::MaxPosition+1),step=ceiling/(movable.size()+1);
        if(step<1){say("There is no room left below your own role.",true);return;}
        for(int i=movable.size()-1;i>=0;--i){auto role=movable[i];if(role.position!=step*(i+1)){role.position=step*(i+1);decisions.append(gov::ops::role(role));}}
    }
    decide(decisions,"Moving the role");
}
void SocialAccessDialog::removeRole(){
    const auto existing=rules_->roles.constFind(role_);if(existing==rules_->roles.cend()||role_=="everyone")return;const auto id=role_;
    ask("Delete role","Delete the role \""+existing->name+"\"?\n\nIts members lose what this role allowed. Their other roles stay.",
        "Delete role",[this,id]{roleDirty_=false;decide({gov::ops::removeRole(id)},"Deleting the role");},true);
}

// ---------------------------------------------------------------- Members
QWidget* SocialAccessDialog::membersPage(){
    auto* page=new QWidget;auto* row=new QHBoxLayout(page);row->setContentsMargins(0,0,0,0);row->setSpacing(12);
    auto* left=new QVBoxLayout;left->setSpacing(8);
    memberSearch_=new QLineEdit;memberSearch_->setObjectName("pgn-social-member-search");memberSearch_->setPlaceholderText("Search a member");memberSearch_->setClearButtonEnabled(true);left->addWidget(memberSearch_);
    class MemberFaces final:public QStyledItemDelegate {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        void initStyleOption(QStyleOptionViewItem* option,const QModelIndex& index)const override{
            QStyledItemDelegate::initStyleOption(option,index);
            option->icon=SocialFaceIcon(index.data(IdRole).toString(),index.data().toString().section('\n',0,0));
            option->decorationSize=QSize(20,20);
            option->features|=QStyleOptionViewItem::HasDecoration;
        }
    };
    members_=new QListWidget;members_->setItemDelegate(new MemberFaces(members_));
    SocialFaces::shared().watch(members_->viewport());
    members_->setObjectName("pgn-social-member-list");members_->setFixedWidth(300);members_->setAccessibleName("Members of the chat");left->addWidget(members_,1);
    left->addWidget(label("Someone who never wrote here: paste their chat identity (in the members column, Copy full identity).","note"));
    auto* add=new QHBoxLayout;add->setSpacing(8);addMember_=new QLineEdit;addMember_->setObjectName("pgn-social-member-identity");addMember_->setPlaceholderText("0014\u2026 (44 characters)");addMember_->setMaxLength(44);add->addWidget(addMember_,1);
    addMemberButton_=key("Add","pgn-social-member-add",true);add->addWidget(addMemberButton_);left->addLayout(add);
    auto* holder=new QWidget;holder->setFixedWidth(300);holder->setLayout(left);left->setContentsMargins(0,0,0,0);row->addWidget(holder);
    auto* card=panel();memberCard_=card;auto* box=column(card,14,10);
    auto* heading=new QHBoxLayout;
    memberFace_=new SocialFaceBadge(32,card);heading->addWidget(memberFace_);
    memberName_=label({},"title");memberName_->setObjectName("pgn-social-member-name");heading->addWidget(memberName_,1);
    removePortrait_=key("Remove profile picture","pgn-social-member-remove-face",true);
    heading->addWidget(removePortrait_);
    connect(removePortrait_,&QPushButton::clicked,this,[this]{
        const auto member=member_;
        const auto removal=socialPortraitRemoval(*rules_,identity_.subject,member,nowMs());
        if(!removal)return;
        const auto caption=name(member);
        ask("Profile picture","Remove the profile picture of "+caption+"?","Remove",[this,member,removal,caption]{
            if(busy_||socialPortraitRemoval(*rules_,identity_.subject,member,nowMs())!=removal)return;
            if(!removal->own){
                decide({gov::ops::removeFace(removal->signer,removal->published)},"Removing the profile picture of "+caption,false);
                return;
            }
            if(!services_.setFace)return;
            removePortrait_->setEnabled(false);
            const QPointer<SocialAccessDialog> weak(this);
            services_.setFace({identity_,QUuid::createUuid().toString(QUuid::WithoutBraces),{},true,{}},
                [weak](social::FaceResult result){
                    if(!weak)return;
                    if(result.accepted&&result.faces)SocialFaces::shared().replaceFaces(result.faces);
                    weak->say(result.accepted?QStringLiteral("Profile picture removed."):result.reason,!result.accepted);
                    weak->loadMember();
                    if(result.accepted&&weak->decided)weak->decided();
                });
        },true);
    });
    box->addLayout(heading);
    auto* identity=new QHBoxLayout;identity->setSpacing(8);memberId_=label({},"note");memberId_->setObjectName("pgn-social-member-id");memberId_->setTextInteractionFlags(Qt::TextSelectableByMouse);memberId_->setWordWrap(false);identity->addWidget(memberId_,1);
    copyMember_=key("Copy identity","pgn-social-member-copy",true);identity->addWidget(copyMember_);box->addLayout(identity);
    memberState_=label({},"value");memberState_->setObjectName("pgn-social-member-state");box->addWidget(memberState_);
    box->addWidget(label("ROLES","section"));memberRoles_=new QListWidget;memberRoles_->setObjectName("pgn-social-member-roles");memberRoles_->setAccessibleName("Roles of this member");box->addWidget(memberRoles_,1);
    applyRoles_=key("Save roles","pgn-social-apply-roles");applyRoles_->setProperty("pgn_primary",true);box->addWidget(applyRoles_,0,Qt::AlignRight);
    box->addWidget(label("TIME OUT","section"));auto* quiet=new QHBoxLayout;quiet->setSpacing(8);
    timeoutFor_=new QComboBox;timeoutFor_->setObjectName("pgn-social-timeout-duration");
    for(const auto& choice:QList<QPair<QString,qint64>>{{"60 seconds",60},{"5 minutes",300},{"10 minutes",600},{"1 hour",3600},{"1 day",86400},{"1 week",604800}})timeoutFor_->addItem(choice.first,choice.second*1000);
    timeoutFor_->setCurrentIndex(2);quiet->addWidget(timeoutFor_);timeout_=key("Time out","pgn-social-timeout",true);quiet->addWidget(timeout_);endTimeout_=key("End timeout","pgn-social-end-timeout",true);quiet->addWidget(endTimeout_);quiet->addStretch();box->addLayout(quiet);
    box->addWidget(label("What this member writes during the timeout is hidden by every Horizon, and they decide nothing.","note"));
    auto* banBox=new QFrame;banBox->setProperty("pgnDanger",true);auto* bb=column(banBox,12,8);bb->addWidget(label("BAN","section"));
    bb->addWidget(label("A banned member can no longer write here. When banning, you choose whether their past messages are deleted too.","note"));
    auto* banRow=new QHBoxLayout;banRow->setSpacing(8);banReason_=new QLineEdit;banReason_->setObjectName("pgn-social-ban-reason");banReason_->setPlaceholderText("Reason (optional, public)");banReason_->setMaxLength(120);banRow->addWidget(banReason_,1);
    ban_=key(QString::fromUtf8("Ban\u2026"),"pgn-social-ban",true);ban_->setProperty("pgn_danger",true);banRow->addWidget(ban_);unban_=key("Lift ban","pgn-social-unban",true);banRow->addWidget(unban_);
    restoreMessages_=key("Restore their messages","pgn-social-restore-messages",true);banRow->addWidget(restoreMessages_);banRow->addStretch();bb->addLayout(banRow);box->addWidget(banBox);
    memberNote_=label({},"problem");memberNote_->setObjectName("pgn-social-member-note");box->addWidget(memberNote_);
    row->addWidget(card,1);
    connect(memberSearch_,&QLineEdit::textChanged,this,[this]{fillMembers();});
    connect(members_,&QListWidget::currentRowChanged,this,[this]{const auto id=chosen(members_);if(id.isEmpty()||id==member_)return;member_=id;memberRolesDirty_=false;loadMember();});
    connect(addMemberButton_,&QPushButton::clicked,this,[this]{const auto id=addMember_->text().trimmed().toLower();
        if(!gov::memberText(id)){say("A chat identity is 44 characters and starts with 0014.",true);return;}addMember_->clear();memberSearch_->clear();say({});openMember(id);});
    connect(copyMember_,&QPushButton::clicked,this,[this]{if(!member_.isEmpty())QApplication::clipboard()->setText(member_);});
    connect(memberRoles_,&QListWidget::itemChanged,this,[this]{memberRolesDirty_=true;applyRoles_->setEnabled(!busy_);});
    connect(applyRoles_,&QPushButton::clicked,this,[this]{applyRoles();});
    connect(timeout_,&QPushButton::clicked,this,[this]{sanction("timeout");});connect(endTimeout_,&QPushButton::clicked,this,[this]{sanction("end");});
    connect(restoreMessages_,&QPushButton::clicked,this,[this]{sanction("restore");});
    connect(ban_,&QPushButton::clicked,this,[this]{sanction("ban");});connect(unban_,&QPushButton::clicked,this,[this]{sanction("unban");});
    return page;
}
void SocialAccessDialog::fillMembers(){
    const auto needle=memberSearch_->text().trimmed();const auto now=nowMs();
    {QSignalBlocker guard(members_);members_->clear();
     for(const auto& id:everyone()){
        const auto shown=name(id);if(!needle.isEmpty()&&!shown.contains(needle,Qt::CaseInsensitive)&&!id.contains(needle,Qt::CaseInsensitive))continue;
        QStringList held;for(const auto& role:rules_->rolesOf(id))held<<role.name;
        const QString line=rules_->owner(id)?QString("Owner"):rules_->banned(id)?QString("Banned"):rules_->muted(id,now)?"Timed out until "+when(rules_->mutes.value(id).until):held.isEmpty()?QString("No role"):held.join(", ");
        auto* item=new QListWidgetItem(shown+"\n"+line,members_);item->setData(IdRole,id);item->setToolTip(shown+"\n"+id);
        if(const auto colour=rules_->color(id);!colour.isEmpty())item->setForeground(SocialDark::roleColor(colour));
        else if(rules_->owner(id))item->setForeground(SocialDark::color(SocialDark::Gold));
     }
     if(!member_.isEmpty())choose(members_,member_);}
    loadMember();
}
void SocialAccessDialog::loadMember(){
    const bool known=!member_.isEmpty();const auto now=nowMs();
    memberFace_->setSubject(member_,name(member_));memberName_->setText(known?name(member_):QString("Choose a member"));memberId_->setText(member_);copyMember_->setEnabled(known);
    const auto removal=socialPortraitRemoval(*rules_,identity_.subject,member_,now);
    removePortrait_->setVisible(removal&&(removal->own?bool(services_.setFace):bool(services_.govern)));
    removePortrait_->setEnabled(!busy_);
    QString state;
    if(!known)state.clear();
    else if(rules_->owner(member_))state="Owner: written in Horizon itself, every permission, cannot be sanctioned.";
    else if(const auto ban=rules_->bans.constFind(member_);ban!=rules_->bans.cend())state="Banned since "+when(ban->since)+" by "+name(ban->by)+(ban->reason.isEmpty()?QString{}:" ("+ban->reason+")");
    else if(rules_->muted(member_,now))state="Timed out until "+when(rules_->mutes.value(member_).until)+" by "+name(rules_->mutes.value(member_).by);
    if(known&&rules_->wipes.contains(member_))state+=QString(state.isEmpty()?"":" \u00b7 ")+"Messages written before "+when(rules_->wipes.value(member_).until)+" deleted by "+name(rules_->wipes.value(member_).by);
    memberState_->setText(state);memberState_->setVisible(!state.isEmpty());
    if(!memberRolesDirty_){
        QSignalBlocker guard(memberRoles_);memberRoles_->clear();
        if(known&&!rules_->owner(member_))for(const auto& role:rules_->orderedRoles()){
            if(role.id=="everyone")continue;const bool held=rules_->grants.value(member_).contains(role.id);
            auto* item=new QListWidgetItem(dot(SocialDark::roleColor(role.color,SocialDark::TextMuted)),role.name,memberRoles_);item->setData(IdRole,role.id);item->setFlags(item->flags()|Qt::ItemIsUserCheckable);item->setCheckState(held?Qt::Checked:Qt::Unchecked);
            const auto no=refused(held?gov::ops::revoke(member_,role.id):gov::ops::grant(member_,role.id));
            if(!no.isEmpty()||busy_){item->setFlags(item->flags()&~Qt::ItemIsEnabled);item->setToolTip(no);}
        }
    }
    applyRoles_->setEnabled(!busy_&&memberRolesDirty_);
    const bool muted=known&&rules_->mutes.contains(member_)&&rules_->mutes.value(member_).until>now,banned=known&&rules_->bans.contains(member_);
    const auto gate=[&](QPushButton* button,const QJsonObject& decision,bool shown){button->setVisible(shown);const auto no=known?refused(decision):QString("Choose a member.");button->setEnabled(!busy_&&known&&no.isEmpty());button->setToolTip(no);return no;};
    const auto noTimeout=gate(timeout_,gov::ops::timeout(member_,now,now+60000),true);timeoutFor_->setEnabled(timeout_->isEnabled());
    gate(endTimeout_,gov::ops::lift(member_,false),muted);
    const auto noBan=gate(ban_,gov::ops::ban(member_,{},now),!banned);banReason_->setEnabled(ban_->isEnabled());banReason_->setVisible(!banned);
    gate(unban_,gov::ops::lift(member_,true),banned);
    gate(restoreMessages_,gov::ops::restore(member_),known&&rules_->wipes.contains(member_));
    memberNote_->setText(known&&!rules_->owner(member_)&&!noTimeout.isEmpty()&&!noBan.isEmpty()?noBan:QString{});
}
void SocialAccessDialog::applyRoles(){
    if(member_.isEmpty())return;QJsonArray decisions;const auto held=rules_->grants.value(member_);
    for(int row=0;row<memberRoles_->count();++row){const auto* item=memberRoles_->item(row);const auto id=item->data(IdRole).toString();const bool wanted=item->checkState()==Qt::Checked;
        if(wanted&&!held.contains(id))decisions.append(gov::ops::grant(member_,id));else if(!wanted&&held.contains(id))decisions.append(gov::ops::revoke(member_,id));}
    if(decisions.isEmpty()){memberRolesDirty_=false;say("Nothing to save.");loadMember();return;}
    decide(decisions,"Saving the roles of "+name(member_));
}
void SocialAccessDialog::sanction(const QString& kind){
    if(member_.isEmpty())return;const auto member=member_,who=name(member_);const auto now=nowMs();
    if(kind=="timeout")decide({gov::ops::timeout(member,now,now+timeoutFor_->currentData().toLongLong())},"Timing out "+who,false);
    else if(kind=="end")decide({gov::ops::lift(member,false)},"Ending the timeout of "+who,false);
    else if(kind=="unban")decide({gov::ops::lift(member,true)},"Lifting the ban of "+who,false);
    else if(kind=="ban"){const auto reason=banReason_->text().trimmed();
        SocialBanQuestion(this,who,[this,member,reason,who](bool purge){const auto at=nowMs();QJsonArray decisions{gov::ops::ban(member,reason,at)};
            if(purge)decisions.append(gov::ops::wipe(member,at));decide(decisions,"Banning "+who);})->open();}
    else if(kind=="restore")decide({gov::ops::restore(member)},"Restoring the messages of "+who,false);
}

// ---------------------------------------------------------------- Channels
QWidget* SocialAccessDialog::channelsPage(){
    auto* page=new QWidget;auto* row=new QHBoxLayout(page);row->setContentsMargins(0,0,0,0);row->setSpacing(12);
    auto* left=new QVBoxLayout;left->setSpacing(8);left->addWidget(label("CHANNELS AND CATEGORIES","section"));
    rooms_=new QListWidget;rooms_->setObjectName("pgn-social-channel-list");rooms_->setFixedWidth(230);rooms_->setAccessibleName("Channels and categories, in the order of the chat");left->addWidget(rooms_,1);
    auto* fresh=new QHBoxLayout;fresh->setSpacing(8);newRoom_=key("New channel","pgn-social-new-channel",true);newCategory_=key("New category","pgn-social-new-category",true);fresh->addWidget(newRoom_);fresh->addWidget(newCategory_);left->addLayout(fresh);
    auto* order=new QHBoxLayout;order->setSpacing(8);roomUp_=key("Move up","pgn-social-channel-up",true);roomDown_=key("Move down","pgn-social-channel-down",true);order->addWidget(roomUp_);order->addWidget(roomDown_);left->addLayout(order);
    restoreRoom_=key(QString::fromUtf8("Restore a deleted channel\u2026"),"pgn-social-restore-channel",true);left->addWidget(restoreRoom_);connect(restoreRoom_,&QPushButton::clicked,this,[this]{restoreMenu(true);});
    row->addLayout(left);
    auto* editor=panel();auto* box=column(editor,14,10);roomTitle_=label({},"title");box->addWidget(roomTitle_);
    box->addWidget(label("NAME","section"));roomName_=new QLineEdit;roomName_->setObjectName("pgn-social-channel-name");roomName_->setMaxLength(32);box->addWidget(roomName_);
    topicLabel_=label("TOPIC","section");box->addWidget(topicLabel_);roomTopic_=new QLineEdit;roomTopic_->setObjectName("pgn-social-channel-topic");roomTopic_->setMaxLength(120);roomTopic_->setPlaceholderText("What this channel is for");box->addWidget(roomTopic_);
    categoryLabel_=label("CATEGORY","section");box->addWidget(categoryLabel_);roomCategory_=new QComboBox;roomCategory_->setObjectName("pgn-social-channel-category");box->addWidget(roomCategory_);
    writersLabel_=label("WHO WRITES HERE","section");box->addWidget(writersLabel_);
    auto* only=new PillSwitch;only->setText("Only the roles ticked below write here");only->setObjectName("pgn-social-channel-restricted");restricted_=only;box->addWidget(only,0,Qt::AlignLeft);
    writers_=new QListWidget;writers_->setObjectName("pgn-social-channel-writers");writers_->setAccessibleName("Roles that may write in this channel");box->addWidget(writers_,1);
    reactorsLabel_=label("WHO REACTS HERE","section");box->addWidget(reactorsLabel_);
    auto* few=new PillSwitch;few->setText("Only the roles ticked below react here");few->setObjectName("pgn-social-channel-react-restricted");reactRestricted_=few;box->addWidget(few,0,Qt::AlignLeft);
    reactors_=new QListWidget;reactors_->setObjectName("pgn-social-channel-reactors");reactors_->setAccessibleName("Roles that may react in this channel");box->addWidget(reactors_,1);box->addStretch(0);
    roomNote_=label({},"note");roomNote_->setObjectName("pgn-social-channel-note");box->addWidget(roomNote_);
    auto* bottom=new QHBoxLayout;bottom->setSpacing(8);deleteRoom_=key(QString::fromUtf8("Delete\u2026"),"pgn-social-delete-channel");deleteRoom_->setProperty("pgn_danger",true);bottom->addWidget(deleteRoom_);bottom->addStretch();
    auto* discard=key("Discard","pgn-social-discard-channel");saveRoom_=key("Save changes","pgn-social-save-channel");saveRoom_->setProperty("pgn_primary",true);bottom->addWidget(discard);bottom->addWidget(saveRoom_);box->addLayout(bottom);
    row->addWidget(editor,1);
    const auto edited=[this]{if(roomLoading_)return;roomDirty_=true;checkRoom();};
    connect(rooms_,&QListWidget::currentRowChanged,this,[this]{const auto id=chosen(rooms_);if(id.isEmpty()||id==room_)return;
        if(roomDirty_||room_.startsWith("@new")){QSignalBlocker guard(rooms_);choose(rooms_,room_);say("Save or discard your changes to this channel first.",true);return;}
        room_=id;loadRoom();});
    connect(roomName_,&QLineEdit::textEdited,this,edited);connect(roomTopic_,&QLineEdit::textEdited,this,edited);
    connect(roomCategory_,&QComboBox::activated,this,edited);connect(restricted_,&QCheckBox::toggled,this,edited);connect(writers_,&QListWidget::itemChanged,this,edited);connect(reactRestricted_,&QCheckBox::toggled,this,edited);connect(reactors_,&QListWidget::itemChanged,this,edited);
    const auto create=[this](const QString& what){if(roomDirty_){say("Save or discard your changes to this channel first.",true);return;}room_=what;roomDirty_=false;fillRooms();roomName_->setFocus();roomName_->selectAll();};
    connect(newRoom_,&QPushButton::clicked,this,[create]{create("@newc");});connect(newCategory_,&QPushButton::clicked,this,[create]{create("@newg");});
    connect(discard,&QPushButton::clicked,this,[this]{roomDirty_=false;if(room_.startsWith("@new"))room_.clear();say({});fillRooms();});
    connect(saveRoom_,&QPushButton::clicked,this,[this]{saveRoom();});connect(deleteRoom_,&QPushButton::clicked,this,[this]{removeRoom();});
    connect(roomUp_,&QPushButton::clicked,this,[this]{moveRoom(-1);});connect(roomDown_,&QPushButton::clicked,this,[this]{moveRoom(1);});
    return page;
}
void SocialAccessDialog::fillRooms(){
    const auto byPlace=[](const gov::Room& a,const gov::Room& b){return a.position!=b.position?a.position<b.position:a.id<b.id;};
    QVector<gov::Room> plain;for(const auto& room:rules_->rooms)if(room.category.isEmpty()||!rules_->categories.contains(room.category))plain<<room;
    std::sort(plain.begin(),plain.end(),byPlace);
    const bool known=room_.startsWith("@new")||(room_.startsWith("c:")&&rules_->rooms.contains(room_.mid(2)))||(room_.startsWith("g:")&&rules_->categories.contains(room_.mid(2)));
    if(!known){room_=plain.isEmpty()?QString{}:"c:"+plain.first().id;roomDirty_=false;}
    {QSignalBlocker guard(rooms_);rooms_->clear();
     const auto add=[&](const gov::Room& room){auto* item=new QListWidgetItem("#  "+room.name,rooms_);item->setData(IdRole,"c:"+room.id);item->setToolTip(room.feed?QString("Written by the chain"):plainTip(room.topic));};
     if(room_=="@newc"){auto* item=new QListWidgetItem("#  new channel",rooms_);item->setData(IdRole,"@newc");}
     for(const auto& room:plain)add(room);
     if(room_=="@newg"){auto* item=new QListWidgetItem("NEW CATEGORY",rooms_);item->setData(IdRole,"@newg");}
     for(const auto& category:rules_->orderedCategories()){
        auto* head=new QListWidgetItem(category.name.toUpper(),rooms_);head->setData(IdRole,"g:"+category.id);auto font=head->font();font.setWeight(QFont::DemiBold);head->setFont(font);head->setForeground(SocialDark::color(SocialDark::TextMuted));
        QVector<gov::Room> inside;for(const auto& room:rules_->rooms)if(room.category==category.id)inside<<room;
        std::sort(inside.begin(),inside.end(),byPlace);for(const auto& room:inside)add(room);}
     choose(rooms_,room_);}
    loadRoom();
}
void SocialAccessDialog::loadRoom(){
    const bool group=room_.startsWith("g:")||room_=="@newg",fresh=room_.startsWith("@new");
    const auto room=rules_->rooms.value(room_.mid(2));const auto category=rules_->categories.value(room_.mid(2));
    if(!roomDirty_){
        roomLoading_=true;
        roomName_->setText(fresh?QString(group?"new category":"new-channel"):group?category.name:room.name);roomTopic_->setText(group||fresh?QString{}:room.topic);
        roomCategory_->clear();roomCategory_->addItem("No category",QString{});for(const auto& each:rules_->orderedCategories())roomCategory_->addItem(each.name,each.id);
        roomCategory_->setCurrentIndex(qMax(0,roomCategory_->findData(group||fresh?QString{}:room.category)));
        const bool only=!group&&!fresh&&room.rules.value("everyone").deny.contains(gov::perm::Send);restricted_->setChecked(only);
        reactRestricted_->setChecked(!group&&!fresh&&room.rules.value("everyone").deny.contains(gov::perm::React));
        // The same list twice: the roles that write, the roles that react.
        const auto fill=[&](QListWidget* list,const QString& right){QSignalBlocker guard(list);list->clear();
         for(const auto& role:rules_->orderedRoles()){if(role.id=="everyone")continue;
            auto* item=new QListWidgetItem(dot(SocialDark::roleColor(role.color,SocialDark::TextMuted)),role.name,list);item->setData(IdRole,role.id);item->setFlags(item->flags()|Qt::ItemIsUserCheckable);
            item->setCheckState(room.rules.value(role.id).allow.contains(right)?Qt::Checked:Qt::Unchecked);}};
        fill(writers_,gov::perm::Send);fill(reactors_,gov::perm::React);
        roomLoading_=false;
    }
    const bool feed=!group&&!fresh&&room.feed;
    topicLabel_->setVisible(!group);roomTopic_->setVisible(!group);categoryLabel_->setVisible(!group);roomCategory_->setVisible(!group);
    writersLabel_->setVisible(!group&&!feed);restricted_->setVisible(!group&&!feed);writers_->setVisible(!group&&!feed&&restricted_->isChecked());
    reactorsLabel_->setVisible(!group&&!feed);reactRestricted_->setVisible(!group&&!feed);reactors_->setVisible(!group&&!feed&&reactRestricted_->isChecked());
    roomTitle_->setText(room_.isEmpty()?QString("Choose a channel"):fresh?QString(group?"New category":"New channel"):group?category.name:"# "+room.name);
    checkRoom();
}
QJsonObject SocialAccessDialog::roomDecision()const{
    const bool group=room_.startsWith("g:")||room_=="@newg",fresh=room_.startsWith("@new");const auto name=roomName_->text().trimmed();
    if(group){
        gov::Category category=rules_->categories.value(room_.mid(2));
        if(fresh){category.id=gov::freshId(name,rules_->categories.keys());int last=0;for(const auto& each:rules_->categories)last=qMax(last,each.position);category.position=qMin(last+10,gov::MaxPosition);}
        category.name=name;return gov::ops::category(category);
    }
    gov::Room room=rules_->rooms.value(room_.mid(2));const auto before=room;
    room.name=name;room.topic=roomTopic_->text().trimmed();room.category=roomCategory_->currentData().toString();
    if(fresh)room.id=gov::freshId(name,rules_->rooms.keys());
    if(fresh||room.category!=before.category){int last=0;for(const auto& each:rules_->rooms)if(each.category==room.category&&each.id!=room.id)last=qMax(last,each.position);room.position=qMin(last+10,gov::MaxPosition);}
    room.rules.clear();
    // Each right on its own: refused to everyone, given back to the roles ticked. The rights of a rule stay in order.
    const auto keep=[&room](QCheckBox* only,QListWidget* list,const QString& right){
        if(room.feed||!only->isChecked())return;
        room.rules["everyone"].deny<<right;room.rules["everyone"].deny.sort();
        for(int row=0;row<list->count();++row)if(list->item(row)->checkState()==Qt::Checked){auto& rule=room.rules[list->item(row)->data(IdRole).toString()];rule.allow<<right;rule.allow.sort();}};
    keep(restricted_,writers_,gov::perm::Send);keep(reactRestricted_,reactors_,gov::perm::React);
    // A rule applies to what is written from now on: the past of a channel is not hidden when it becomes read only.
    // Each of the two rules has its own start: changing who reacts does not bring back what the rule on who writes hid.
    const auto part=[](const gov::Room& of,const QString& right){QMap<QString,int> out;
        for(auto it=of.rules.cbegin();it!=of.rules.cend();++it)if(const int how=(it->allow.contains(right)?1:0)|(it->deny.contains(right)?2:0))out.insert(it.key(),how);
        return out;};
    const qint64 now=nowMs();
    if(part(room,gov::perm::Send)!=part(before,gov::perm::Send))room.rulesSince=now;
    if(part(room,gov::perm::React)!=part(before,gov::perm::React))room.reactSince=now;
    return gov::ops::room(room);
}
void SocialAccessDialog::checkRoom(){
    const bool none=room_.isEmpty(),group=room_.startsWith("g:")||room_=="@newg",fresh=room_.startsWith("@new");
    const bool may=!none&&!busy_&&bool(services_.govern)&&rules_->has(identity_.subject,gov::perm::Channels)&&!rules_->muted(identity_.subject,nowMs());
    roomName_->setEnabled(may);roomTopic_->setEnabled(may);roomCategory_->setEnabled(may);restricted_->setEnabled(may);writers_->setEnabled(may&&restricted_->isChecked());reactRestricted_->setEnabled(may);reactors_->setEnabled(may&&reactRestricted_->isChecked());
    QString no;
    if(none)no.clear();
    else if(!services_.govern)no="Read only: this Horizon is not connected to the chat yet.";
    else if(!gov::nameText(roomName_->text().trimmed(),32))no="A name of 1 to 32 characters is needed.";
    else no=refused(roomDecision());
    const bool changed=fresh||roomDirty_;saveRoom_->setEnabled(may&&changed&&no.isEmpty());saveRoom_->setToolTip(may&&changed?no:QString{});
    writers_->setVisible(!group&&restricted_->isVisibleTo(this)&&restricted_->isChecked());reactors_->setVisible(!group&&reactRestricted_->isVisibleTo(this)&&reactRestricted_->isChecked());
    if(auto* discard=findChild<QPushButton*>("pgn-social-discard-channel"))discard->setEnabled(!busy_&&changed);
    const auto removal=group?gov::ops::removeCategory(room_.mid(2)):gov::ops::removeRoom(room_.mid(2));const auto noRemoval=none||fresh?QString("Nothing to delete."):refused(removal);
    deleteRoom_->setEnabled(!busy_&&!none&&!fresh&&noRemoval.isEmpty());deleteRoom_->setToolTip(noRemoval);
    const bool feed=!group&&!fresh&&rules_->rooms.value(room_.mid(2)).feed;
    const bool problem=!no.isEmpty()&&(changed||!may);
    roomNote_->setText(problem?no:feed?QString("Only the chain writes in this channel. Its name, topic and place can be changed."):restricted_->isChecked()&&!group
        ?QString("Messages written from now on by anyone else are hidden by every Horizon. Owners and administrators always write.")
        :reactRestricted_->isChecked()&&!group?QString("Reactions made from now on by anyone else are not counted by any Horizon. Owners and administrators always react."):QString{});
    roomNote_->setProperty("pgnRole",problem?"problem":"note");roomNote_->style()->unpolish(roomNote_);roomNote_->style()->polish(roomNote_);
    newRoom_->setEnabled(may||(none&&!busy_&&rules_->has(identity_.subject,gov::perm::Channels)));newCategory_->setEnabled(newRoom_->isEnabled());
    const bool order=may&&!fresh&&!roomDirty_;roomUp_->setEnabled(order);roomDown_->setEnabled(order);
    const bool manager=!busy_&&bool(services_.govern)&&rules_->has(identity_.subject,gov::perm::Channels)&&!rules_->muted(identity_.subject,nowMs());
    restoreRoom_->setVisible(manager&&!rules_->removedRooms.isEmpty());restoreRoom_->setEnabled(manager&&!roomDirty_&&!fresh);
}
void SocialAccessDialog::saveRoom(){
    const bool group=room_.startsWith("g:")||room_=="@newg",fresh=room_.startsWith("@new");const auto decision=roomDecision();
    if(fresh){const auto id=decision.value("id").toString();if(id.isEmpty()){say("Choose another name.",true);return;}roomExpected_=QString(group?"g:":"c:")+id;}
    decide({decision},group?"Saving the category":"Saving the channel");
}
void SocialAccessDialog::moveRoom(int direction){
    const auto id=room_.mid(2);
    decide(room_.startsWith("g:")?gov::moveCategory(*rules_,id,direction):gov::moveRoom(*rules_,id,direction),"Moving",false);
}
// What was deleted comes back as it was: a channel with its messages (they never left the machines that hold them),
// a role with its members. Known until the owners' next picture of the chat.
void SocialAccessDialog::restoreMenu(bool channels){
    auto* menu=new QMenu(this);menu->setObjectName(channels?"pgn-social-restore-channel-menu":"pgn-social-restore-role-menu");menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setStyleSheet("QMenu{background:#061b22;color:#e8fffb;border:1px solid #256573;border-radius:8px;padding:4px;font:13px 'Segoe UI';}QMenu::item{padding:6px 16px;border-radius:5px;}QMenu::item:selected{background:#0d4948;}QMenu::item:disabled{color:#6f9296;}QMenu::separator{height:1px;background:#17434d;margin:4px 8px;}");
    // Read as a list with its title, as wide as the button it opens from.
    auto* from=channels?restoreRoom_:restoreRole_;menu->setMinimumWidth(from->width());
    auto* title=menu->addAction(channels?QString::fromUtf8("DELETED CHANNELS \u2014 click one to restore it"):QString::fromUtf8("DELETED ROLES \u2014 click one to restore it"));title->setEnabled(false);menu->addSeparator();
    if(channels)for(const auto& gone:rules_->removedRooms){
        auto room=gone;if(!rules_->categories.contains(room.category))room.category.clear();room.position=gov::newRoom(*rules_,room.name,room.category).position;
        const auto decision=gov::ops::room(room);const auto no=refused(decision);auto* entry=menu->addAction("#  "+room.name);entry->setEnabled(no.isEmpty());entry->setToolTip(no);
        connect(entry,&QAction::triggered,this,[this,decision,id=room.id,shown=room.name]{roomExpected_="c:"+id;decide({decision},"Restoring #"+shown,false);});}
    else for(const auto& gone:rules_->removedRoles){
        const auto decision=gov::ops::role(gone);const auto no=refused(decision);auto* entry=menu->addAction(dot(SocialDark::roleColor(gone.color,SocialDark::TextMuted)),gone.name);entry->setEnabled(no.isEmpty());entry->setToolTip(no);
        connect(entry,&QAction::triggered,this,[this,decision,id=gone.id,shown=gone.name]{roleExpected_=id;decide({decision},"Restoring the role "+shown,false);});}
    menu->setToolTipsVisible(true);menu->popup(from->mapToGlobal(QPoint(0,-menu->sizeHint().height()-4)));
}
void SocialAccessDialog::removeRoom(){
    const auto id=room_.mid(2);
    if(room_.startsWith("g:")){const auto shown=rules_->categories.value(id).name;
        ask("Delete category","Delete the category \""+shown+"\"?\n\nIts channels are kept: they go back above the categories.","Delete category",[this,id]{roomDirty_=false;decide({gov::ops::removeCategory(id)},"Deleting the category",false);},true);}
    else if(room_.startsWith("c:")){const auto shown=rules_->rooms.value(id).name;
        ask("Delete channel","Delete the channel #"+shown+"?\n\nIt leaves the list of every Horizon of this version. Its messages are not erased from the machines that already hold them, and older Horizons keep showing the channel.",
            "Delete channel",[this,id]{roomDirty_=false;decide({gov::ops::removeRoom(id)},"Deleting the channel",false);},true);}
}

// ---------------------------------------------------------------- Bans, timeouts, log
QWidget* SocialAccessDialog::sanctionsPage(){
    auto* page=new QWidget;auto* box=column(page,0,8);box->addWidget(label("BANS AND TIMEOUTS IN FORCE","section"));
    sanctions_=grid({"Member","Sanction","Until","Decided by","Reason"},"pgn-social-sanctions");box->addWidget(sanctions_,1);
    auto* bottom=new QHBoxLayout;bottom->addWidget(label("A ban hides all the messages of a member. A timeout hides what they write while it lasts.","note"),1);
    lift_=key("Lift","pgn-social-lift");bottom->addWidget(lift_);box->addLayout(bottom);
    connect(sanctions_,&QTableWidget::itemSelectionChanged,this,[this]{const int row=sanctions_->currentRow();const auto* item=row<0?nullptr:sanctions_->item(row,0);
        const auto no=item?refused(gov::ops::lift(item->data(IdRole).toString(),item->data(IdRole+1).toBool())):QString("Choose a line.");lift_->setEnabled(!busy_&&no.isEmpty());lift_->setToolTip(no);});
    connect(lift_,&QPushButton::clicked,this,[this]{const int row=sanctions_->currentRow();if(row<0)return;const auto* item=sanctions_->item(row,0);const auto member=item->data(IdRole).toString();const bool ban=item->data(IdRole+1).toBool();
        decide({gov::ops::lift(member,ban)},(ban?"Lifting the ban of ":"Ending the timeout of ")+name(member),false);});
    return page;
}
void SocialAccessDialog::fillSanctions(){
    const auto now=nowMs();const auto selected=sanctions_->currentRow()>=0&&sanctions_->item(sanctions_->currentRow(),0)?sanctions_->item(sanctions_->currentRow(),0)->data(IdRole).toString():QString{};
    QSignalBlocker guard(sanctions_);sanctions_->setRowCount(0);
    const auto add=[&](const QString& member,const gov::Sanction& sanction,bool ban){const int row=sanctions_->rowCount();sanctions_->insertRow(row);
        put(sanctions_,row,0,name(member),member);sanctions_->item(row,0)->setData(IdRole,member);sanctions_->item(row,0)->setData(IdRole+1,ban);
        put(sanctions_,row,1,ban?"Ban":"Timeout");put(sanctions_,row,2,ban?QString("Until lifted"):when(sanction.until));put(sanctions_,row,3,name(sanction.by),sanction.by);put(sanctions_,row,4,sanction.reason);
        if(member==selected)sanctions_->selectRow(row);};
    for(auto it=rules_->bans.cbegin();it!=rules_->bans.cend();++it)add(it.key(),*it,true);
    for(auto it=rules_->mutes.cbegin();it!=rules_->mutes.cend();++it)if(it->until>now)add(it.key(),*it,false);
    fit(sanctions_);
    const int row=sanctions_->currentRow();const auto* item=row<0?nullptr:sanctions_->item(row,0);
    lift_->setEnabled(!busy_&&item&&refused(gov::ops::lift(item->data(IdRole).toString(),item->data(IdRole+1).toBool())).isEmpty());
}
QWidget* SocialAccessDialog::logPage(){
    auto* page=new QWidget;auto* box=column(page,0,8);box->addWidget(label("WHAT WAS DECIDED, LATEST FIRST","section"));
    log_=grid({"When","Who","Decision"},"pgn-social-log");box->addWidget(log_,1);
    auto* bottom=new QHBoxLayout;bottom->addWidget(label("Every line is a decision signed by its author. A refused line was signed by someone who did not, or no longer, hold the right it needs: no Horizon applies it. A message removed or restored by someone who manages messages is listed too.","note"),1);
    restoreMessage_=key("Restore the message","pgn-social-restore-message");bottom->addWidget(restoreMessage_);box->addLayout(bottom);
    connect(log_,&QTableWidget::itemSelectionChanged,this,[this]{checkLog();});
    connect(restoreMessage_,&QPushButton::clicked,this,[this]{const int row=log_->currentRow();const auto* item=row<0?nullptr:log_->item(row,0);const auto id=item?item->data(IdRole).toString():QString{};
        if(!id.isEmpty())decide({gov::ops::restoreMessage(id)},"Restoring the message",false);});
    return page;
}
// A removed message is put back from its line. The rules let each member take back their own removal only, and the
// message shows again unless someone else removed it too: the button says so instead of offering what would be refused.
void SocialAccessDialog::checkLog(){
    const int row=log_->currentRow();const auto* item=row<0?nullptr:log_->item(row,0);QString no;
    if(!item)no="Choose a line.";
    else if(const auto id=item->data(IdRole).toString();id.isEmpty())no="Choose the line of a removed message.";
    else if(item->data(IdRole+1).toString()!=identity_.subject)no="Only the one who removed a message can restore it.";
    else if(!rules_->deletions.value(id).contains(identity_.subject))no="Your removal of this message was already taken back.";
    else no=refused(gov::ops::restoreMessage(id));
    restoreMessage_->setEnabled(!busy_&&no.isEmpty());restoreMessage_->setToolTip(no);
}
void SocialAccessDialog::fillLog(){
    // The log names members by the two ends of their identity; show their name when it is known.
    QHash<QString,QString> shortNames;for(const auto& id:codes_)shortNames.insert(gov::shortMember(id),name(id));
    static const QRegularExpression token(QString::fromUtf8("0014[0-9a-f]{4}\u2026[0-9a-f]{6}"));
    // The chosen line stays chosen while the chat reads again. A line is known by its decision and its place among
    // the lines of that decision, counted from the latest: the oldest lines leave a full log, never the latest.
    const auto* chosenLine=log_->currentRow()<0?nullptr:log_->item(log_->currentRow(),0);const auto selected=chosenLine?chosenLine->data(IdRole+2).toString():QString{};
    QHash<QString,int> seen;
    QSignalBlocker guard(log_);log_->setRowCount(0);
    for(int i=rules_->log.size()-1;i>=0;--i){const auto& line=rules_->log[i];const int row=log_->rowCount();log_->insertRow(row);
        auto words=line.text;for(auto match=token.globalMatch(line.text);match.hasNext();){const auto found=match.next().captured(0);if(shortNames.contains(found))words.replace(found,shortNames.value(found));}
        put(log_,row,0,when(line.time));put(log_,row,1,name(line.author),line.author);put(log_,row,2,words);
        // For a removed message: which one and who asked, so that the button under the table can take it back.
        const auto mark=line.event+"/"+QString::number(seen[line.event]++);
        log_->item(row,0)->setData(IdRole,line.message);log_->item(row,0)->setData(IdRole+1,line.author);log_->item(row,0)->setData(IdRole+2,mark);
        if(!line.applied)for(int c=0;c<3;++c)log_->item(row,c)->setForeground(SocialDark::color(SocialDark::TextMuted));
        if(!selected.isEmpty()&&mark==selected)log_->selectRow(row);}
    fit(log_);checkLog();
}
}
