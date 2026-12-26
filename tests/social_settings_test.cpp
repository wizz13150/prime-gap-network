#undef NDEBUG
// The chat settings window (roles, members, channels, bans, log), driven as a reader would drive it. Behind it, a
// fake service judges every decision with the chat's real rules; nothing is signed and nothing leaves this test.
// With --render <folder>, saves a picture of every page.
#include "social/social_governance.h"
#include "ui/social_access_dialog.h"
#include <QHeaderView>
#include <QThread>
#include <QApplication>
#include <QPainter>
#include <QMenu>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <cstdio>
#include <functional>
#include <memory>
using namespace pgn;
using namespace pgn::social;
namespace {
int checks=0;
void expect(bool good,const char* why){++checks;if(!good){std::fprintf(stderr,"FAILED after %d checks: %s\n",checks,why);std::fflush(stderr);std::exit(1);}}
template<class T> T* find(QWidget& root,const char* name){auto* out=root.findChild<T*>(name);if(!out){std::fprintf(stderr,"FAILED: missing control %s\n",name);std::exit(1);}return out;}
QString member(char c){return "0014"+QString(40,c);}
// The chat as every Horizon computes it, and a service that judges like the real one (social_core_service.cpp, decide).
struct World {
    QSet<QString> owners;QVector<gov::Event> events;std::shared_ptr<const gov::State> state;QVector<Participant> people;
    QVector<GovernRequest> asked;QString refuse;QStringList lost;bool hold{};std::function<void(GovernResult)> held;
    explicit World(QSet<QString> o):owners(std::move(o)){state=std::make_shared<const gov::State>(gov::resolve({},owners));}
    void decide(const QString& who,const QJsonArray& ops){const auto at=qMax(QDateTime::currentMSecsSinceEpoch(),state->latest+1);
        events.append(gov::Event{QString("%1").arg(events.size()+1,64,16,QChar('0')),who,at,ops});state=std::make_shared<const gov::State>(gov::resolve(events,owners));}
    Services services(){
        Services out;out.govern=[this](GovernRequest request,std::function<void(GovernResult)> done){
            asked<<request;const auto me=request.identity.subject;
            const auto answer=[&](bool ok,QString why,QStringList gone={}){done({request.identity,request.requestId,ok,std::move(why),std::move(gone)});};
            if(hold){held=done;return;}
            if(!refuse.isEmpty()){answer(false,refuse);return;}
            const auto at=qMax(QDateTime::currentMSecsSinceEpoch(),state->latest+1);const QString id(64,'f');
            auto probe=events;probe.append(gov::Event{id,me,at,request.decisions});const auto after=gov::resolve(probe,owners);
            for(const auto op:request.decisions){const auto reg=after.regs.constFind(gov::opKey(op.toObject(),me));
                if(reg==after.regs.cend()||reg->event!=id){answer(false,"You are not allowed to decide this.");return;}}
            if(request.preview){answer(true,{},lost);return;}
            decide(me,request.decisions);answer(true,{});
        };return out;
    }
};
struct Opened {
    World& world;Identity identity;std::unique_ptr<ui::SocialAccessDialog> dialog;int decided{};
    Opened(World& w,const QString& who):world(w),identity{QString(64,'a'),who}{
        dialog=std::make_unique<ui::SocialAccessDialog>(identity,world.state,world.people,world.services(),QString{},QString{});dialog->decided=[this]{++decided;};dialog->show();QApplication::processEvents();}
    // What the chat does after a decision: it reads again and hands the new state to the window.
    void arrive(){QApplication::processEvents();dialog->setRules(world.state,world.people);QApplication::processEvents();}
    template<class T> T* get(const char* name){return find<T>(*dialog,name);}
    QString status(){return get<QLabel>("pgn-social-access-status")->text();}
    void page(int n){get<QListWidget>("pgn-social-settings-nav")->setCurrentRow(n);QApplication::processEvents();}
    void pick(const char* list,const QString& id){auto* l=get<QListWidget>(list);for(int r=0;r<l->count();++r)if(l->item(r)->data(Qt::UserRole).toString()==id){l->setCurrentRow(r);QApplication::processEvents();return;}expect(false,"A row is missing from a list");}
    QListWidgetItem* row(const char* list,const QString& id){auto* l=get<QListWidget>(list);for(int r=0;r<l->count();++r)if(l->item(r)->data(Qt::UserRole).toString()==id)return l->item(r);return nullptr;}
    void type(const char* field,const QString& text){auto* f=get<QLineEdit>(field);f->setText(text);emit f->textEdited(text);QApplication::processEvents();}
    void click(const char* button){auto* b=get<QPushButton>(button);if(!b->isEnabled())std::fprintf(stderr,"disabled: %s (%s) status: %s\n",button,qPrintable(b->toolTip()),qPrintable(status()));expect(b->isEnabled(),"A button that should act is disabled");b->click();QApplication::processEvents();}
    QMessageBox* question(){QApplication::processEvents();return dialog->findChild<QMessageBox*>("pgn-social-confirm");}
    void yes(){auto* box=question();expect(box,"No confirmation was asked");find<QPushButton>(*box,"pgn-social-confirm-yes")->click();QApplication::processEvents();}
};
void fill(World& world){
    const auto wizz=member('a'),rob=member('b'),ben=member('c');
    world.people={{wizz,"Wizz","Online",{}},{rob,"Rob44444uk",{},{}},{ben,"Benxy",{},{}},{member('d'),"Dejan","Online",{}},{member('e'),"mart",{},{}},{member('1'),"ATH",{},{}},{member('2'),"gapfan",{},{}},{member('3'),"noisy",{},{}}};
    world.decide(wizz,{gov::ops::role({"og","OG","#f2c94c",50,{},true}),gov::ops::grant(member('e'),"og"),gov::ops::grant(member('1'),"og"),gov::ops::grant(member('d'),"moderator"),
                       gov::ops::category({"guests","Guests",10}),gov::ops::room(gov::Room{"mersenne","mersenne-forum","For our friends of the Mersenne forum","guests",10})});
    const auto now=QDateTime::currentMSecsSinceEpoch();
    world.decide(member('d'),{gov::ops::timeout(member('2'),now,now+3600000),gov::ops::ban(member('3'),"advertising",now),gov::ops::wipe(member('3'),now)});
    world.decide(wizz,{gov::ops::removeRoom("lounge")});   // a slip, to show how it is taken back
}
}
// What a menu offers: its entries, without its title or its separators.
QList<QAction*> entries(QMenu* menu){QList<QAction*> out;for(auto* action:menu->actions())if(action->isEnabled()&&!action->isSeparator())out<<action;return out;}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    const auto wizz=member('a'),rob=member('b'),ben=member('c'),dejan=member('d'),mart=member('e'),guest=member('2');
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--render"){
        const QString out=QString::fromLocal8Bit(argv[2]);expect(QDir().mkpath(out),"No folder for the pictures");
        World world({wizz,rob,ben});fill(world);Opened w(world,wizz);
        const auto save=[&](const QString& name){QApplication::processEvents();expect(w.dialog->grab().save(out+"/"+name+".png"),"A picture was not saved");};
        w.pick("pgn-social-role-list","og");auto* tabs=w.get<QTabWidget>("pgn-social-role-tabs");
        tabs->setCurrentIndex(0);save("reglages-1-roles-affichage");tabs->setCurrentIndex(1);save("reglages-2-roles-permissions");tabs->setCurrentIndex(2);save("reglages-3-roles-membres");
        w.dialog->openMember(member('2'));save("reglages-4-membres");
        w.page(2);w.pick("pgn-social-channel-list","c:mersenne");save("reglages-5-salons");
        w.get<QPushButton>("pgn-social-restore-channel")->click();QApplication::processEvents();
        if(auto* offered=w.dialog->findChild<QMenu*>("pgn-social-restore-channel-menu")){QImage image=w.dialog->grab().toImage();{QPainter painter(&image);painter.drawPixmap(offered->mapToGlobal(QPoint(0,0))-w.dialog->mapToGlobal(QPoint(0,0)),offered->grab());}
            expect(image.save(out+"/reglages-9-restaurer-un-salon.png"),"A picture was not saved");offered->close();}
        w.page(3);save("reglages-6-sanctions");w.page(4);save("reglages-7-journal");
        // The Owners line as an owner sees it, with one vote already cast by another owner.
        world.decide(rob,{gov::ops::oust(ben,QDateTime::currentMSecsSinceEpoch())});w.arrive();w.page(0);w.pick("pgn-social-role-list","@owners");w.get<QTabWidget>("pgn-social-role-tabs")->setCurrentIndex(0);save("reglages-10-proprietaires");
        Opened reader(world,mart);reader.pick("pgn-social-role-list","moderator");QApplication::processEvents();expect(reader.dialog->grab().save(out+"/reglages-8-lecture-seule.png"),"A picture was not saved");
        std::printf("pictures saved in %s\n",qPrintable(out));return 0;
    }
    // ---- Nobody written as owner: everything is read only, and the window says why.
    {
        World world({});Opened w(world,wizz);
        expect(!w.get<QPushButton>("pgn-social-create-role")->isEnabled()&&!w.get<QPushButton>("pgn-social-save-role")->isEnabled(),"Without owners, roles can be changed");
        expect(w.get<QLabel>("pgn-social-settings-standing")->text().contains("No owner"),"Without owners, the window does not say so");
        w.page(2);expect(!w.get<QPushButton>("pgn-social-new-channel")->isEnabled()&&!w.get<QLineEdit>("pgn-social-channel-name")->isEnabled(),"Without owners, channels can be changed");
        expect(world.asked.isEmpty(),"Opening the settings asked the service to decide something");
    }
    World world({wizz,rob,ben});world.people={{wizz,"Wizz","Online",{}},{rob,"Rob44444uk",{},{}},{ben,"Benxy",{},{}},{dejan,"Dejan",{},{}},{mart,"mart",{},{}},{guest,"gapfan",{},{}}};
    // ---- An owner creates the yellow role of the example.
    {
        Opened w(world,wizz);
        expect(w.get<QLabel>("pgn-social-settings-standing")->text().contains("owner"),"An owner is not told so");
        auto* roles=w.get<QListWidget>("pgn-social-role-list");
        expect(roles->count()==4&&roles->item(0)->text()=="Owners"&&roles->item(1)->text()=="Administrator"&&roles->item(2)->text()=="Moderator"&&roles->item(3)->text()=="Everyone","The three ready profiles are not the starting roles, highest first");
        w.pick("pgn-social-role-list","@owners");expect(!w.get<QLineEdit>("pgn-social-role-name")->isEnabled()&&w.get<QListWidget>("pgn-social-role-members")->count()==3,"The owners can be edited, or are not the three written in Horizon");
        w.click("pgn-social-create-role");expect(roles->currentItem()->text()=="New role","A new role is not shown while it is being written");
        w.type("pgn-social-role-name","OG");w.get<QToolButton>("pgn-social-role-colour-1")->click();w.get<QCheckBox>("pgn-social-role-hoist")->setChecked(true);
        // An unsaved role is not lost by a slip of the mouse.
        roles->setCurrentRow(2);QApplication::processEvents();expect(roles->currentItem()->text()=="New role"&&w.status().contains("Save or discard"),"Unsaved changes were dropped without a word");
        auto holder=w.row("pgn-social-role-members",mart);expect(holder,"A member who wrote is missing from the role's members");holder->setCheckState(Qt::Checked);
        w.click("pgn-social-save-role");
        expect(world.asked.size()==2&&world.asked[0].preview&&!world.asked[1].preview&&world.asked[0].decisions==world.asked[1].decisions,"A decision is not rehearsed before it is signed");
        expect(!w.row("pgn-social-role-list","og")&&w.decided==1,"The window showed a change before the chat applied it, or did not ask the chat to read again");
        w.arrive();
        const auto og=world.state->roles.value("og");
        expect(og.name=="OG"&&og.color=="#f2c94c"&&og.hoist&&og.position>0&&og.position<world.state->roles.value("moderator").position,"The created role is not the one written, or does not start just above everyone");
        expect(world.state->grants.value(mart).contains("og")&&world.state->color(mart)=="#f2c94c","A member ticked in a new role did not get it");
        expect(roles->currentItem()->data(Qt::UserRole).toString()=="og"&&w.status().startsWith("Done"),"After saving, the window does not show the created role");
        // Permissions: a switch each, and the three ready profiles.
        w.get<QCheckBox>("pgn-social-permission-pin")->setChecked(true);w.click("pgn-social-save-role");w.arrive();
        expect(world.state->roles.value("og").perms==QStringList{"pin"},"A permission switched on was not saved");
        w.click("pgn-social-profile-moderator");
        for(const auto& id:gov::moderatorPermissions())expect(w.get<QCheckBox>(("pgn-social-permission-"+id).toLatin1().constData())->isChecked(),"The Moderator profile does not tick its permissions");
        expect(!w.get<QCheckBox>("pgn-social-permission-admin")->isChecked(),"The Moderator profile gives Administrator");
        w.click("pgn-social-profile-user");w.click("pgn-social-discard-role");
        expect(w.get<QCheckBox>("pgn-social-permission-pin")->isChecked()&&world.state->roles.value("og").perms==QStringList{"pin"},"Discard did not bring the saved role back");
        // Order: one step up puts the role above Moderator.
        const int before=world.asked.size();w.click("pgn-social-role-up");w.arrive();
        expect(world.asked.size()>before&&world.state->roles.value("og").position>world.state->roles.value("moderator").position,"Moving a role up did not change the order");
        w.click("pgn-social-role-down");w.arrive();expect(world.state->roles.value("og").position<world.state->roles.value("moderator").position,"Moving a role down did not change the order");
        // A refusal by the service is shown, and nothing changes on screen.
        world.refuse="Current policy refuses this";w.type("pgn-social-role-name","Renamed locally");w.click("pgn-social-save-role");
        expect(w.status().contains("Refused")&&w.status().contains("Current policy refuses this")&&w.row("pgn-social-role-list","og")->text()=="OG","A refusal is not shown, or the list changed anyway");
        world.refuse.clear();w.click("pgn-social-discard-role");
        // Taking a right away: when something cannot be kept, the reader is asked first.
        world.lost={"ban of gapfan"};w.get<QCheckBox>("pgn-social-permission-pin")->setChecked(false);const int asked=world.asked.size();w.click("pgn-social-save-role");
        expect(world.asked.size()==asked+1&&world.asked.last().preview&&w.question()&&w.question()->text().contains("ban of gapfan"),"What would be undone is not shown before signing");
        w.question()->reject();QApplication::processEvents();expect(world.asked.size()==asked+1&&world.state->roles.value("og").perms==QStringList{"pin"},"A refused confirmation signed the decision");
        world.lost.clear();w.click("pgn-social-discard-role");
        // An answer that comes after the window was closed harms nothing.
        world.hold=true;w.type("pgn-social-role-name","Late");w.click("pgn-social-save-role");expect(bool(world.held)&&!w.get<QPushButton>("pgn-social-save-role")->isEnabled(),"A pending decision does not lock its button");
        const auto late=world.held;const auto request=world.asked.last();w.dialog.reset();late({request.identity,request.requestId,true,{},{}});QApplication::processEvents();world.hold=false;world.held=nullptr;
    }
    // ---- Members: roles, timeout, ban.
    world.decide(wizz,{gov::ops::grant(dejan,"moderator")});
    {
        Opened w(world,wizz);w.dialog->openMember(guest);
        expect(w.get<QListWidget>("pgn-social-member-list")->currentItem()->data(Qt::UserRole).toString()==guest&&w.get<QLabel>("pgn-social-member-name")->text()=="gapfan","The member asked for is not the one shown");
        auto* held=w.row("pgn-social-member-roles","og");expect(held&&held->checkState()==Qt::Unchecked,"A member's roles are not listed");held->setCheckState(Qt::Checked);
        w.click("pgn-social-apply-roles");w.arrive();expect(world.state->grants.value(guest).contains("og"),"A role ticked for a member was not given");
        w.get<QComboBox>("pgn-social-timeout-duration")->setCurrentIndex(3);w.click("pgn-social-timeout");w.arrive();
        const auto now=QDateTime::currentMSecsSinceEpoch();const auto mute=world.state->mutes.value(guest);
        expect(world.state->muted(guest,now)&&qAbs(mute.until-mute.since-3600000)<5&&w.get<QPushButton>("pgn-social-end-timeout")->isVisible(),"A one hour timeout is not one hour, or cannot be ended");
        w.click("pgn-social-end-timeout");w.arrive();expect(!world.state->muted(guest,QDateTime::currentMSecsSinceEpoch()+10),"A timeout cannot be ended");
        w.type("pgn-social-ban-reason","advertising");w.click("pgn-social-ban");expect(!world.state->banned(guest),"A ban was decided without confirmation");
        w.yes();w.arrive();expect(world.state->banned(guest)&&world.state->bans.value(guest).reason=="advertising","A confirmed ban was not decided, or lost its reason");
        expect(w.get<QPushButton>("pgn-social-unban")->isVisible()&&!w.get<QPushButton>("pgn-social-ban")->isVisible(),"A banned member is still offered a ban instead of its lifting");
        // The same sanction, seen and lifted from the list of bans.
        w.page(3);auto* table=w.get<QTableWidget>("pgn-social-sanctions");expect(table->rowCount()==1&&table->item(0,0)->text()=="gapfan"&&table->item(0,1)->text()=="Ban"&&table->item(0,4)->text()=="advertising","The bans in force are not listed");
        // The page was filled while the roles were shown: its header still goes to the end of the table.
        expect(table->horizontalHeader()->length()>=table->viewport()->width()-2,"The header of the bans stops before the end of the table");
        table->selectRow(0);QApplication::processEvents();w.click("pgn-social-lift");w.arrive();expect(!world.state->banned(guest)&&table->rowCount()==0,"A ban cannot be lifted from the list");
        w.page(4);auto* log=w.get<QTableWidget>("pgn-social-log");bool named=false;for(int r=0;r<log->rowCount();++r)named|=log->item(r,2)->text().contains("gapfan");
        expect(log->rowCount()>=6&&log->item(0,1)->text()=="Wizz"&&named,"The log does not tell who decided what, latest first, with names");
        // Someone who never wrote: added by identity, and only by a real one.
        w.page(1);w.type("pgn-social-member-identity","Robert");w.click("pgn-social-member-add");expect(w.status().contains("44 characters"),"A name was accepted as an identity");
        w.type("pgn-social-member-identity",member('9'));w.click("pgn-social-member-add");expect(w.get<QLabel>("pgn-social-member-id")->text()==member('9'),"A member cannot be added by identity");
        // An owner is out of reach, even for another owner.
        w.dialog->openMember(rob);expect(!w.get<QPushButton>("pgn-social-ban")->isEnabled()&&!w.get<QPushButton>("pgn-social-timeout")->isEnabled()&&w.get<QListWidget>("pgn-social-member-roles")->count()==0,"An owner can be sanctioned or given roles");
        // A display name is not an identity: it opens nothing.
        w.dialog->openMember("Wizz");expect(w.get<QLabel>("pgn-social-member-id")->text()==rob,"A display name was taken for an identity");
    }
    // ---- A moderator: sanctions below, nothing above, no role or channel management.
    world.decide(wizz,{gov::ops::grant(ben,"administrator"),gov::ops::grant(member('7'),"administrator")});
    {
        Opened w(world,dejan);
        expect(w.get<QLabel>("pgn-social-settings-standing")->text().contains("Moderator"),"A moderator is not told their place");
        expect(!w.get<QPushButton>("pgn-social-create-role")->isEnabled(),"A moderator can create roles");
        w.pick("pgn-social-role-list","og");expect(!w.get<QLineEdit>("pgn-social-role-name")->isEnabled()&&!w.get<QPushButton>("pgn-social-save-role")->isEnabled()&&!w.get<QPushButton>("pgn-social-delete-role")->isEnabled()&&!w.get<QCheckBox>("pgn-social-permission-ban")->isEnabled(),"A moderator can edit a role");
        auto* ticked=w.row("pgn-social-role-members",mart);expect(ticked&&ticked->checkState()==Qt::Checked&&!(ticked->flags()&Qt::ItemIsUserCheckable),"A role's members are hidden from a moderator, or can be changed by one");
        w.dialog->openMember(guest);expect(w.get<QPushButton>("pgn-social-ban")->isEnabled()&&w.get<QPushButton>("pgn-social-timeout")->isEnabled(),"A moderator cannot sanction a member below");
        auto* roleRow=w.row("pgn-social-member-roles","og");expect(roleRow&&!(roleRow->flags()&Qt::ItemIsEnabled),"A moderator can give roles");
        w.dialog->openMember(member('7'));expect(!w.get<QPushButton>("pgn-social-ban")->isEnabled()&&!w.get<QPushButton>("pgn-social-ban")->toolTip().isEmpty()&&!w.get<QPushButton>("pgn-social-timeout")->isEnabled(),"A moderator can sanction someone above, or is not told why not");
        w.dialog->openMember(wizz);expect(!w.get<QPushButton>("pgn-social-ban")->isEnabled(),"A moderator can ban an owner");
        w.page(2);expect(!w.get<QPushButton>("pgn-social-new-channel")->isEnabled()&&!w.get<QPushButton>("pgn-social-save-channel")->isEnabled()&&!w.get<QPushButton>("pgn-social-delete-channel")->isEnabled(),"A moderator can manage channels");
        const int before=world.asked.size();w.dialog->openMember(guest);w.click("pgn-social-timeout");w.arrive();expect(world.asked.size()==before+1&&world.state->muted(guest,QDateTime::currentMSecsSinceEpoch()),"A moderator's timeout was not decided");
    }
    // ---- An administrator who is not an owner: manages what is below, cannot give what is above.
    {
        Opened w(world,member('7'));
        w.pick("pgn-social-role-list","administrator");expect(!w.get<QLineEdit>("pgn-social-role-name")->isEnabled()&&!w.get<QPushButton>("pgn-social-delete-role")->isEnabled(),"An administrator can edit their own role");
        w.pick("pgn-social-role-list","moderator");expect(w.get<QLineEdit>("pgn-social-role-name")->isEnabled()&&w.get<QCheckBox>("pgn-social-permission-ban")->isEnabled(),"An administrator cannot edit a role below");
        w.dialog->openMember(guest);auto* admin=w.row("pgn-social-member-roles","administrator");auto* moderator=w.row("pgn-social-member-roles","moderator");
        expect(admin&&!(admin->flags()&Qt::ItemIsEnabled)&&moderator&&(moderator->flags()&Qt::ItemIsEnabled),"An administrator can give their own role, or cannot give a lower one");
    }
    // ---- Two owners out of three set the third aside (its miner was stolen); a vote can be withdrawn.
    {
        World trio({wizz,rob,ben});fill(trio);
        Opened w(trio,wizz);w.page(0);w.pick("pgn-social-role-list","@owners");
        expect(w.get<QFrame>("pgn-social-owner-vote")->isVisibleTo(w.dialog.get()),"An owner is not offered to vote about another owner");
        auto* about=w.get<QPushButton>("pgn-social-owner-vote-1");expect(about->property("pgn_owner").toString()==ben&&about->isEnabled(),"The vote does not name the third owner");
        w.get<QComboBox>("pgn-social-owner-vote-from")->setCurrentIndex(1);about->click();w.yes();w.arrive();
        expect(trio.state->votes.size()==1&&trio.state->owner(ben)&&w.get<QLabel>("pgn-social-owner-vote-state-1")->text().contains("1 vote"),"One vote alone set an owner aside, or is not shown");
        expect(w.get<QPushButton>("pgn-social-owner-vote-1")->text().contains("Withdraw"),"A vote cannot be withdrawn");
        Opened second(trio,rob);second.page(0);second.pick("pgn-social-role-list","@owners");
        expect(second.get<QPushButton>("pgn-social-owner-vote-1")->property("pgn_owner").toString()==ben,"The second owner is not offered the same vote");
        second.get<QPushButton>("pgn-social-owner-vote-1")->click();second.yes();second.arrive();w.arrive();
        expect(!trio.state->owner(ben)&&trio.state->ousted.contains(ben)&&trio.state->owner(wizz)&&trio.state->owner(rob),"Two owners did not set the third aside");
        expect(w.get<QLabel>("pgn-social-owner-vote-state-1")->text().contains("set aside"),"The window does not say that an owner was set aside");
        // The owner set aside decides nothing any more.
        {Opened third(trio,ben);third.page(0);third.pick("pgn-social-role-list","@owners");
         expect(!third.get<QPushButton>("pgn-social-create-role")->isEnabled()&&!third.get<QFrame>("pgn-social-owner-vote")->isVisibleTo(third.dialog.get()),"An owner set aside still manages the chat");}
        w.get<QPushButton>("pgn-social-owner-vote-1")->click();w.yes();w.arrive();
        expect(trio.state->owner(ben)&&trio.state->ousted.isEmpty(),"A withdrawn vote still sets the owner aside");
    }
    // ---- A slip is taken back: a deleted channel, a deleted role, the messages removed with a ban.
    {
        World slips({wizz,rob,ben});fill(slips);Opened w(slips,wizz);
        w.page(2);auto* back=w.get<QPushButton>("pgn-social-restore-channel");expect(back->isVisibleTo(w.dialog.get())&&back->isEnabled()&&!slips.state->rooms.contains("lounge"),"A deleted channel is not offered back");
        back->click();QApplication::processEvents();auto* offered=w.dialog->findChild<QMenu*>("pgn-social-restore-channel-menu");expect(offered&&entries(offered).size()==1,"The deleted channels are not listed");
        entries(offered).first()->trigger();offered->close();w.arrive();
        expect(slips.state->rooms.contains("lounge")&&slips.state->rooms.value("lounge").name=="lounge"&&!back->isVisibleTo(w.dialog.get()),"A deleted channel cannot be restored");
        expect(w.get<QListWidget>("pgn-social-channel-list")->currentItem()->data(Qt::UserRole).toString()=="c:lounge","After restoring, the window does not show the channel");
        slips.decide(wizz,{gov::ops::removeRole("og")});w.dialog->setRules(slips.state,slips.people);w.page(0);
        auto* role=w.get<QPushButton>("pgn-social-restore-role");expect(role->isVisibleTo(w.dialog.get())&&role->isEnabled(),"A deleted role is not offered back");
        role->click();QApplication::processEvents();auto* roles=w.dialog->findChild<QMenu*>("pgn-social-restore-role-menu");expect(roles&&entries(roles).size()==1,"The deleted roles are not listed");
        entries(roles).first()->trigger();roles->close();w.arrive();
        expect(slips.state->roles.contains("og")&&slips.state->rank(member('e'))==50,"A deleted role does not come back with its members");
        // The ban question: a confirmation and a box, as in Discord.
        w.dialog->openMember(guest);w.click("pgn-social-ban");QApplication::processEvents();
        QMessageBox* sure=nullptr;for(auto* box:w.dialog->findChildren<QMessageBox*>("pgn-social-confirm"))if(box->isVisible())sure=box;expect(sure,"Banning asks nothing");
        auto* purge=sure->findChild<QCheckBox*>("pgn-social-ban-purge");expect(purge&&!purge->isChecked(),"Banning does not offer to delete the member's messages, or does it without being asked");
        purge->setChecked(true);sure->findChild<QPushButton*>("pgn-social-confirm-yes")->click();w.arrive();
        expect(slips.state->banned(guest)&&slips.state->wipes.contains(guest),"The ban with its box ticked was not decided whole");
        expect(w.get<QPushButton>("pgn-social-restore-messages")->isEnabled()&&w.get<QPushButton>("pgn-social-unban")->isEnabled(),"A ban, or the removal of the messages, cannot be taken back");
        w.click("pgn-social-restore-messages");w.arrive();expect(!slips.state->wipes.contains(guest)&&slips.state->banned(guest),"Restoring a member's messages did not decide that alone");
        // Without the box, the past messages stay.
        w.dialog->openMember(member('e'));w.click("pgn-social-ban");QApplication::processEvents();sure=nullptr;for(auto* box:w.dialog->findChildren<QMessageBox*>("pgn-social-confirm"))if(box->isVisible())sure=box;expect(sure,"Banning asks nothing");
        sure->findChild<QPushButton*>("pgn-social-confirm-yes")->click();w.arrive();expect(slips.state->banned(member('e'))&&!slips.state->wipes.contains(member('e')),"A ban without the box removed the member's messages");
    }
    // ---- A removed message is put back from its line of the log, by the one who removed it and nobody else.
    {
        World chat({wizz,rob,ben});fill(chat);const QString mine(64,'1'),theirs(64,'2');
        chat.decide(wizz,{gov::ops::removeMessage(mine)});chat.decide(dejan,{gov::ops::removeMessage(theirs)});
        Opened w(chat,wizz);w.page(4);auto* log=w.get<QTableWidget>("pgn-social-log");auto* restore=w.get<QPushButton>("pgn-social-restore-message");
        const auto lineOf=[&](const QString& id){for(int r=0;r<log->rowCount();++r)if(log->item(r,0)->data(Qt::UserRole).toString()==id)return r;return -1;};
        const int own=lineOf(mine),other=lineOf(theirs);
        expect(own>=0&&other>=0&&log->item(own,1)->text()=="Wizz"&&log->item(own,2)->text().startsWith("removed a message")&&log->item(other,1)->text()=="Dejan"&&log->item(other,2)->text().startsWith("removed a message"),"The log does not list the removed messages with who removed them");
        expect(restore->isVisibleTo(w.dialog.get())&&!restore->isEnabled()&&!restore->toolTip().isEmpty(),"A message can be restored before its line is chosen, or the window does not say what to do");
        log->selectRow(other);QApplication::processEvents();
        expect(!restore->isEnabled()&&restore->toolTip().contains("Only the one who removed"),"A message removed by someone else is offered back, or the window does not say why not");
        log->selectRow(lineOf(QString{}));QApplication::processEvents();expect(!restore->isEnabled(),"A line that removes no message offers to restore one");
        const int asked=chat.asked.size();log->selectRow(own);QApplication::processEvents();w.click("pgn-social-restore-message");
        expect(chat.asked.size()==asked+1&&!chat.asked.last().preview&&chat.asked.last().decisions.size()==1&&chat.asked.last().decisions[0].toObject().value("t").toString()=="del-"
            &&chat.asked.last().decisions[0].toObject().value("id").toString()==mine,"Restoring a message does not sign the decision that takes its removal back");
        w.arrive();expect(!chat.state->deletions.contains(mine)&&chat.state->deletions.contains(theirs),"A restored message is still removed, or another one came back with it");
        const int kept=log->currentRow();
        expect(log->item(0,2)->text().startsWith("restored a message")&&kept>0&&log->item(kept,0)->data(Qt::UserRole).toString()==mine&&log->item(kept,2)->text().startsWith("removed a message"),"The log does not tell that the message was restored, or lost the chosen line");
        expect(!restore->isEnabled()&&restore->toolTip().contains("already taken back"),"A removal already taken back is still offered");
    }
    // ---- Channels and categories.
    {
        Opened w(world,wizz);w.page(2);auto* rooms=w.get<QListWidget>("pgn-social-channel-list");const int shipped=rooms->count();
        w.click("pgn-social-new-category");w.type("pgn-social-channel-name","Guests");w.click("pgn-social-save-channel");w.arrive();
        expect(world.state->categories.contains("guests")&&rooms->currentItem()->data(Qt::UserRole).toString()=="g:guests","A category cannot be created");
        w.click("pgn-social-new-channel");w.type("pgn-social-channel-name","mersenne");w.type("pgn-social-channel-topic","For our friends of the Mersenne forum");
        auto* category=w.get<QComboBox>("pgn-social-channel-category");category->setCurrentIndex(category->findData("guests"));emit category->activated(category->currentIndex());
        w.click("pgn-social-save-channel");w.arrive();
        auto room=world.state->rooms.value("mersenne");expect(room.name=="mersenne"&&room.category=="guests"&&room.topic.startsWith("For our friends")&&rooms->count()==shipped+2,"A channel cannot be created in a category");
        expect(rooms->currentItem()->data(Qt::UserRole).toString()=="c:mersenne","After saving, the window does not show the created channel");
        // Only chosen roles write there.
        w.get<QCheckBox>("pgn-social-channel-restricted")->setChecked(true);auto* writer=w.row("pgn-social-channel-writers","og");expect(writer,"Roles are not offered as writers of a channel");writer->setCheckState(Qt::Checked);
        w.click("pgn-social-save-channel");w.arrive();room=world.state->rooms.value("mersenne");
        expect(world.state->allowedIn(mart,"mersenne",gov::perm::Send)&&!world.state->allowedIn(dejan,"mersenne",gov::perm::Send)&&world.state->allowedIn(wizz,"mersenne",gov::perm::Send)&&room.rulesSince>0,"\"Only chosen roles write here\" does not decide what it says");
        expect(w.get<QCheckBox>("pgn-social-channel-restricted")->isChecked()&&w.row("pgn-social-channel-writers","og")->checkState()==Qt::Checked,"A channel's write rule is not shown as saved");
        // Only chosen roles react there, set apart from who writes: here moderators react and do not write.
        expect(!w.get<QCheckBox>("pgn-social-channel-react-restricted")->isChecked()&&world.state->allowedIn(dejan,"mersenne",gov::perm::React),"A channel keeps reactions to some roles though nobody decided so");
        const qint64 writeSince=room.rulesSince;QThread::msleep(3);
        w.get<QCheckBox>("pgn-social-channel-react-restricted")->setChecked(true);auto* reactor=w.row("pgn-social-channel-reactors","moderator");expect(reactor,"Roles are not offered as those who react in a channel");reactor->setCheckState(Qt::Checked);
        w.click("pgn-social-save-channel");w.arrive();room=world.state->rooms.value("mersenne");
        expect(room.rules.value("everyone").deny==QStringList({gov::perm::React,gov::perm::Send})&&room.rules.value("moderator").allow==QStringList{gov::perm::React}&&room.rules.value("og").allow==QStringList{gov::perm::Send},"The two rules of a channel are not written each on its own");
        expect(room.rulesSince==writeSince&&room.reactSince>writeSince,"Changing who reacts in a channel moved the start of the rule on who writes (what that rule hid would come back)");
        expect(!world.state->reactRefusal(mart,"mersenne",room.rulesSince+1).isEmpty()&&world.state->reactRefusal(wizz,"mersenne",room.rulesSince+1).isEmpty()&&world.state->allowedIn(mart,"mersenne",gov::perm::Send),"\"Only chosen roles react here\" does not decide what it says");
        expect(w.get<QCheckBox>("pgn-social-channel-react-restricted")->isChecked()&&w.row("pgn-social-channel-reactors","moderator")->checkState()==Qt::Checked&&w.row("pgn-social-channel-reactors","og")->checkState()==Qt::Unchecked
            &&w.get<QCheckBox>("pgn-social-channel-restricted")->isChecked()&&w.row("pgn-social-channel-writers","og")->checkState()==Qt::Checked,"A channel's rules are not shown as saved");
        // Rename, reorder.
        w.pick("pgn-social-channel-list","c:mining");w.type("pgn-social-channel-name","rigs");w.click("pgn-social-save-channel");w.arrive();expect(world.state->rooms.value("mining").name=="rigs","A channel cannot be renamed");
        const auto first=gov::siblings(*world.state,"mining").first().id;expect(first=="global","The shipped order is not the starting order");
        w.click("pgn-social-channel-up");w.arrive();expect(gov::siblings(*world.state,"mining").first().id=="mining","A channel cannot be moved up");
        w.click("pgn-social-channel-down");w.arrive();expect(gov::siblings(*world.state,"mining").first().id=="global","A channel cannot be moved down");
        // A channel told by the chain keeps its writer.
        w.pick("pgn-social-channel-list","c:golds");expect(!w.get<QCheckBox>("pgn-social-channel-restricted")->isVisible(),"A channel written by the chain offers write rules");
        // Delete, with confirmation.
        w.pick("pgn-social-channel-list","c:lounge");w.click("pgn-social-delete-channel");expect(world.state->rooms.contains("lounge")&&w.question(),"A channel was deleted without confirmation");
        w.yes();w.arrive();expect(!world.state->rooms.contains("lounge")&&!w.row("pgn-social-channel-list","c:lounge"),"A channel cannot be deleted");
        w.pick("pgn-social-channel-list","g:guests");w.click("pgn-social-delete-channel");w.yes();w.arrive();
        expect(!world.state->categories.contains("guests")&&world.state->rooms.contains("mersenne")&&w.row("pgn-social-channel-list","c:mersenne"),"Deleting a category lost its channels");
        // Deleting a role, with confirmation.
        w.page(0);w.pick("pgn-social-role-list","og");w.click("pgn-social-delete-role");w.yes();w.arrive();expect(!world.state->roles.contains("og")&&!w.row("pgn-social-role-list","og"),"A role cannot be deleted");
        w.pick("pgn-social-role-list","everyone");expect(!w.get<QLineEdit>("pgn-social-role-name")->isEnabled()&&!w.get<QPushButton>("pgn-social-delete-role")->isVisible()&&w.get<QCheckBox>("pgn-social-permission-pin")->isEnabled(),"The role of everyone can be renamed or deleted, or its permissions cannot be set");
    }
    // ---- Horizon's own look: nothing written under 12 px, buttons of the standard height, the house's background.
    {
        Opened w(world,wizz);
        for(int page=0;page<5;++page){w.page(page);
            for(auto* widget:w.dialog->findChildren<QWidget*>()){if(!widget->isVisible())continue;
                const bool text=qobject_cast<QLabel*>(widget)||qobject_cast<QPushButton*>(widget)||qobject_cast<QLineEdit*>(widget)||qobject_cast<QCheckBox*>(widget)||qobject_cast<QComboBox*>(widget)||qobject_cast<QListWidget*>(widget)||qobject_cast<QTableWidget*>(widget);
                if(text&&widget->fontInfo().pixelSize()<12){std::fprintf(stderr,"small text: %s %s\n",widget->metaObject()->className(),qPrintable(widget->objectName()));expect(false,"Text under 12 px in the settings");}
                if(auto* button=qobject_cast<QPushButton*>(widget))if(button->height()<28){std::fprintf(stderr,"low button: %s %d\n",qPrintable(button->objectName()),button->height());expect(false,"A button lower than Horizon's standard");}
}
        }
        expect(w.dialog->styleSheet().contains("#020f15")&&w.dialog->minimumWidth()>=860,"The window does not wear Horizon's background");
        const auto image=w.dialog->grab().toImage();expect(image.pixelColor(4,4)==QColor("#020f15"),"The window's background is not Horizon's");
    }
    // ---- One person, one line, whatever the codes that speak for it (Alex, 26 Dec 2026: every owner was there twice).
    {
        const auto older=member('4');World twice({wizz,rob,ben});
        twice.people={{older,"Wizz",{},{}},{guest,"gapfan",{},{}},{wizz,QString::fromUtf8("Wizz \u00b7 9fd0b2d3...8a6671"),{},{}},{rob,"Rob44444uk",{},{}},{ben,"Benxy",{},{}}};
        Opened w(twice,wizz);w.page(1);auto* list=w.get<QListWidget>("pgn-social-member-list");
        expect(list->count()==5,"Two codes nobody linked were taken for one person");
        const QString person(64,'9');w.dialog->setRules(twice.state,twice.people,{{older,person},{wizz,person}});QApplication::processEvents();
        expect(list->count()==4&&!w.row("pgn-social-member-list",older),"A person with two codes has two lines");
        auto* mine=w.row("pgn-social-member-list",wizz);expect(mine&&mine->text()=="Wizz\nOwner","An owner's line does not carry its name alone and its rank");
        w.dialog->openMember(older);expect(list->currentItem()&&list->currentItem()->data(Qt::UserRole).toString()==wizz,"The older code does not open the line of its person");
    }
    std::printf("social settings: %d checks passed\n",checks);return 0;
}
