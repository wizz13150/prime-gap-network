#include "ui/public_profile_button.h"
#include "ui/public_profile_control.h"
#include "app/horizon_profile_activity.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <iostream>
#include <stdexcept>

static bool preservesExistingBinding(const QString& storage, const QString& address)
{
    const QString genesis(64, 'a'), slot(32, 'b');
    const QString folder = storage + "/social/" + genesis + "/profiles";
    if (!QDir().mkpath(folder)) return false;
#ifdef Q_OS_WIN
    QFile vault(folder + '/' + slot + ".dpapi");
#else
    QFile vault(folder + '/' + slot + ".secret-ref");
#endif
    if (!vault.open(QIODevice::WriteOnly)) return false;
    vault.close();
    QSettings selection(folder + "/selection.ini", QSettings::IniFormat);
    selection.setValue("selected", slot);
    selection.setValue("active", true);
    selection.sync();

    pgn::social::Identity identity;
    identity.genesis = genesis;
    identity.subject = "0014" + QString(40, 'b');
    const QString script = "0014" + QString(40, 'a');
    pgn::app::PortableSocialProfile profile(genesis, storage, storage, nullptr);
    if (profile.binding() != slot) return false;
    // Without Renew, only a first binding is signed. After Renew, the new
    // profile follows the miner's current head once, whoever it names; a
    // head that already names it ends the renewal.
    const auto rotation = pgn::app::activityRotationKey(genesis, identity.subject);
    for (const bool renewed : {false, true}) {
        for (const QString state : {"withdrawn", "linked", "unlinked", "self"}) {
            if (renewed) QSettings().setValue(rotation, true);
            else QSettings().remove(rotation);
            int signatures = 0, publications = 0;
            QString previous;
            pgn::social::PublicDisplayRpc rpc = [&](QString method, QJsonArray args, auto reply) {
                if (method == "getpgnparticipants") {
                    reply(QJsonObject{{"genesis", genesis}, {"participants", QJsonArray{}}}, {});
                } else if (method == "getpgnprofilebinding") {
                    reply(QJsonObject{{"schema", "PGN_SOCIAL_PROFILE_BINDING_1"}, {"genesis", genesis},
                        {"operator_id", args.first()}, {"state", state == "self" ? "linked" : state},
                        {"certificate_id", QString(64, 'c')},
                        {"bestblockhash", QString(64, 'd')}, {"height", 80}, {"permissions_granted", false},
                        {"profile_script", state == "self" ? identity.subject : "0014" + QString(40, 'e')}}, {});
                } else {
                    ++publications;
                    reply({}, "Unexpected publication");
                }
            };
            pgn::app::ProfileActivityBinding binding(&profile, identity, rpc, [&](QString, QByteArray consent, auto done) {
                ++signatures;
                previous = QJsonDocument::fromJson(consent).object()["statement"].toObject()["previous_link"].toString();
                done({}, "Stop at the signing boundary");
            }, nullptr);
            binding.ensure(address, script);
            const bool signs = state == "unlinked" || (renewed && state != "self");
            const auto expected = state == "unlinked" ? QString(64, '0') : QString(64, 'c');
            if (signatures != (signs ? 1 : 0) || publications != 0 || (signs && previous != expected)) return false;
            if (state == "self" && QSettings().contains(rotation)) return false;
        }
    }
    QSettings().remove(rotation);
    return true;
}

// A Full Node without a portable profile (Alex, 10 Dec: "je veux les pseudos"): the mining key
// signs first, then the wallet's Social key, and the binding goes to the network once.
static bool walletBindsMiner(const QString& address)
{
    const QString genesis(64, 'a');
    pgn::social::Identity identity;
    identity.genesis = genesis;
    identity.subject = "0014" + QString(40, 'b');
    const QString script = "0014" + QString(40, 'a');
    for (const QString state : {"unlinked", "self"}) {
        int native = 0, social = 0, publications = 0;
        QString socialSaw;
        pgn::social::PublicDisplayRpc rpc = [&](QString method, QJsonArray args, auto reply) {
            if (method == "getpgnparticipants") {
                reply(QJsonObject{{"genesis", genesis}, {"participants", QJsonArray{}}}, {});
            } else if (method == "getpgnprofilebinding") {
                reply(QJsonObject{{"schema", "PGN_SOCIAL_PROFILE_BINDING_1"}, {"genesis", genesis},
                    {"operator_id", args.first()}, {"state", state == "self" ? "linked" : "unlinked"},
                    {"certificate_id", QString(64, 'c')},
                    {"bestblockhash", QString(64, 'd')}, {"height", 80}, {"permissions_granted", false},
                    {"profile_script", state == "self" ? identity.subject : QString()}}, {});
            } else if (method == "submitsocialdisplaylink") {
                ++publications;
                const auto sent = QJsonDocument::fromJson(args.first().toString().toUtf8()).object();
                if (sent["operator_proof"] != "K" || sent["social_proof"] != "S") return reply({}, "Unsigned binding");
                reply(QJsonObject{{"state", "queued"}}, {});
            } else reply({}, "Unexpected call");
        };
        pgn::app::ProfileActivityBinding binding(identity, rpc,
            [&](QString actor, QByteArray, auto done) { ++native; done(actor == script ? "K" : QString(), {}); },
            [&](QByteArray consent, pgn::app::ProfileActivityBinding::Result done) {
                ++social;
                socialSaw = QJsonDocument::fromJson(consent).object()["operator_proof"].toString();
                done("S", {});
            }, nullptr);
        QString outcome;
        binding.diagnostic = [&](QString s, QString) { outcome = s; };
        binding.ensure(address, script);
        const bool signs = state == "unlinked";
        if (native != (signs ? 1 : 0) || social != (signs ? 1 : 0) || publications != (signs ? 1 : 0)) return false;
        if (signs && (socialSaw != "K" || outcome != "submitted")) return false;
        if (!signs && outcome != "linked") return false;
    }
    return true;
}

int main(int argc,char** argv){QApplication app(argc,argv);QCoreApplication::setOrganizationName("PGN-profile-test");QCoreApplication::setApplicationName("isolated-profile");QTemporaryDir dir;QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());int checks=0;const auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("Profile check "+std::to_string(checks));};
 auto* button=pgn::ui::createPublicProfileButton(nullptr);auto* field=button->findChild<QLineEdit*>("pgn-public-profile-name");auto* save=button->findChild<QPushButton*>("pgn-public-profile-save");check(field&&save);check(field->text()=="PGN"&&!field->text().isEmpty());check(QSettings().value("public/profileName").toString()=="PGN");
 field->clear();for(const auto ch:QString("Wizz_31")){field->insert(QString(ch));check(QSettings().value("public/profileDraft").toString()==field->text());check(QSettings().value("public/profileName").toString()==field->text());}
 // Typing alone publishes nothing: a half-typed name would become permanent.
 const auto confirmed=[]{QSettings stored;return pgn::ui::confirmedSocialProfileName(stored);};
 const auto question=[&]{return button->findChild<QMessageBox*>("pgn-public-profile-confirm");};
 const auto answer=[&](const QString& label){for(auto* choice:question()->buttons())if(choice->text().remove('&')==label){choice->click();break;}QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);};
 check(confirmed().isEmpty()&&!question()&&save->text()=="Publish");
 // A name saved only on this device says so in the header, until it is published.
 check(button->text()==QString::fromUtf8("PROFILE · Wizz_31 (not published)")&&button->accessibleName().contains("not published")&&button->toolTip().contains("press Publish"));
 QSettings().setValue("public/socialProfileName","Wizz_31");check(confirmed().isEmpty());
 // Enter publishes the first name at once, with no question (Alex, 10 Dec).
 emit field->returnPressed();check(!question()&&confirmed()=="Wizz_31");
 check(button->text()==QString::fromUtf8("PROFILE · Wizz_31")&&!button->accessibleName().contains("not published"));
 for(int i=0;i<20;++i)save->click();check(!question()&&confirmed()=="Wizz_31");
 field->setText("Wizz_32");check(confirmed()=="Wizz_31");
 check(button->text().endsWith("Wizz_32 (not published)"));
 // The network already showing the name (an older consent) is not "not published";
 // that observation never makes Horizon publish anything.
 {QSettings stored;pgn::ui::observePublicNameOnNetwork(stored,"Wizz_32");check(!pgn::ui::publicNameOnlySaved(stored)&&confirmed()=="Wizz_31");}
 field->setText("Wizz_32 ");check(button->text()==QString::fromUtf8("PROFILE · Wizz_32"));
 {QSettings stored;pgn::ui::observePublicNameOnNetwork(stored,"");check(!stored.contains("public/networkProfileName")&&pgn::ui::publicNameOnlySaved(stored));}
 field->setText("PGN");check(!button->text().contains("not published"));
 // Closing the profile window also publishes a first name.
 QSettings().remove("public/confirmedProfileName");field->setText("Wizz_33");emit button->menu()->aboutToHide();check(!question()&&confirmed()=="Wizz_33");
 check(button->findChild<QLabel*>("pgn-public-profile-save-state")->text().contains("publishing"));
 // A second, different name is never published by Enter or by closing; Publish asks once.
 field->setText("Wizz_34");emit field->returnPressed();emit button->menu()->aboutToHide();check(!question()&&confirmed()=="Wizz_33");
 save->click();check(question()&&question()->text().contains("Wizz_34"));answer("Cancel");check(!question()&&confirmed()=="Wizz_33");
 // Agreeing sends the new name to the miner: the button is clicked again once it is confirmed (main.cpp listens to it).
 {int sends=0;auto link=QObject::connect(save,&QPushButton::clicked,[&]{++sends;});
  save->click();check(question());answer("Publish");check(!question()&&confirmed()=="Wizz_34"&&sends==2);QObject::disconnect(link);
  auto* line=button->findChild<QLabel*>("pgn-public-profile-save-state");check(line&&line->text().contains("publishing"));}
 // The miner's acknowledgement is the published name, while another text is still being typed.
 field->setText("Wizz_typing");check(pgn::ui::presentPublicProfileStatus(button,{{"schema","PGN_PUBLIC_PROFILE_STATUS_V1"},{"applied",true},{"name","Wizz_34"}}));
 check(button->property("pgn_public_name_controller_ready").toBool());field->setText("Wizz_34");
 field->setText("PGN");emit button->menu()->aboutToHide();emit field->returnPressed();check(!question()&&confirmed()=="Wizz_34");
 // A name saved but never published (Beta 86 asked first; the welcome box) is published at startup as a first name
 // (Alex, 10 Dec), unless it was unticked on purpose in the welcome window.
 {QSettings stored;stored.remove("public/confirmedProfileName");stored.setValue("public/publishDeclined",true);}field->setText("Wizz_35");
 {QWidget host;auto* owner=pgn::ui::createPublicProfileButton(&host);auto* every=pgn::ui::addProfileToggle(owner,"Every opening",false);
  check(every&&!(every->focusPolicy()&Qt::ClickFocus)&&(every->focusPolicy()&Qt::TabFocus));every->click();check(every->isChecked());every->click();check(!every->isChecked());} // Alex 20 Dec 2026: a click leaves no outline
 {auto* again=pgn::ui::createPublicProfileButton(nullptr);check(confirmed().isEmpty()&&again->text().endsWith("Wizz_35 (not published)"));delete again;}
 {QSettings stored;stored.remove("public/publishDeclined");}
 {auto* again=pgn::ui::createPublicProfileButton(nullptr);check(confirmed()=="Wizz_35"&&!again->text().contains("not published"));delete again;}
 // Declined in the welcome window: closing the profile does not publish it; Enter (the user's own act) does.
 {QSettings stored;stored.remove("public/confirmedProfileName");stored.setValue("public/publishDeclined",true);}field->setText("Wizz_37");
 emit button->menu()->aboutToHide();check(confirmed().isEmpty()&&QSettings().value("public/publishDeclined").toBool());
 emit field->returnPressed();check(confirmed()=="Wizz_37"&&!QSettings().contains("public/publishDeclined"));
 {QSettings stored;stored.remove("public/confirmedProfileName");stored.setValue("public/publishDeclined",true);}
 emit field->textEdited("Wizz_37");check(!QSettings().contains("public/publishDeclined"));
 emit button->menu()->aboutToHide();check(confirmed()=="Wizz_37");
 {QSettings stored;stored.setValue("public/confirmedProfileName","Wizz_35");}field->setText("Wizz_35");
 // Never a second name at startup: another saved name waits for Publish.
 field->setText("Wizz_36");
 {auto* again=pgn::ui::createPublicProfileButton(nullptr);check(confirmed()=="Wizz_35"&&again->text().endsWith("Wizz_36 (not published)"));delete again;}
 // "PGN" is never published at startup.
 {QSettings stored;stored.remove("public/confirmedProfileName");}field->setText("PGN");
 {auto* again=pgn::ui::createPublicProfileButton(nullptr);check(confirmed().isEmpty());delete again;}
 // The rest of this test checks a name kept on this device: unticked on purpose, so not published at startup.
 field->setText("Wizz_31");QSettings().setValue("public/publishDeclined",true);
 delete button;
 button=pgn::ui::createPublicProfileButton(nullptr);field=button->findChild<QLineEdit*>("pgn-public-profile-name");check(field->text()=="Wizz_31");field->setText(QString(200,'A'));check(field->text().size()==48);check(QSettings().value("public/profileName").toString().size()==48);
 field->setText("Valid-name");const auto valid=QSettings().value("public/profileName");field->setText("bad<script>");check(!button->property("pgn_public_profile_saved").toBool());check(QSettings().value("public/profileName")==valid);
 for(const auto invalid:{QString("bad\nname"),QString("bad\\name"),QString(QChar(0x202e))+"hidden",QString("---")})check(!pgn::ui::canonicalPublicName(invalid));
 check(!button->findChild<QPushButton*>("pgn-public-profile-default"));
 field->setText("PGN");check(QSettings().value("public/profileName").toString()=="PGN");
 const auto blocked=dir.path()+"/blocked";QFile f(blocked);check(f.open(QIODevice::WriteOnly));f.close();QSettings failing(blocked+"/profile.ini",QSettings::IniFormat);check(!pgn::ui::savePublicProfileDraft(failing,"Valid"));check(pgn::ui::canonicalPublicName(QString::fromUtf8("Émile-31"))==QString::fromUtf8("Émile-31"));
 check(!pgn::ui::canonicalPublicName(QString("A")+QString(47,QChar(0x0344))));
 const auto command=pgn::ui::publicProfileControl(QString::fromUtf8("Émile-31"));check(command.endsWith('\n'));const auto object=QJsonDocument::fromJson(command).object();check(object.value("action")=="public_profile"&&object.value("name")==QString::fromUtf8("Émile-31"));check(pgn::ui::publicProfileControl("<b>bad</b>").isEmpty());check(button->property("pgn_public_profile_saved").toBool());
 check(pgn::ui::presentPublicProfileStatus(button,{{"schema","PGN_PUBLIC_PROFILE_STATUS_V1"},{"applied",true},{"name","PGN"}}));check(button->property("pgn_public_name_controller_ready").toBool());
 check(pgn::ui::presentPublicProfileStatus(button,{{"schema","PGN_PUBLIC_PROFILE_STATUS_V1"},{"applied",true},{"name","Old-name"}}));check(button->property("pgn_public_name_controller_ready").toBool());
 check(!pgn::ui::presentPublicProfileStatus(button,{{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase","Searching"}}));
 check(pgn::ui::presentPublicProfileStatus(button,{{"schema","PGN_PUBLIC_PROFILE_STATUS_V1"},{"applied",false}}));check(!button->property("pgn_public_name_controller_ready").toBool());
 const QString address="tpgnda2MFZmioAjtHMaWkxAdXut9Xp4Zjpvon";
 auto* miningAddress=button->findChild<QPlainTextEdit*>("pgn-public-audit-address");
 check(miningAddress&&miningAddress->isReadOnly()&&!miningAddress->toPlainText().isEmpty());
 pgn::ui::presentPublicAuditIdentity(button,address);check(miningAddress->toPlainText()==address);
 check(preservesExistingBinding(dir.path(), address));
 check(walletBindsMiner(address));
 button->setProperty("pgn_public_mining_genesis",QString(64,'a'));
 QJsonObject access{{"schema","PGN_NORMAL_MINER_JOIN_STATUS_V1"},{"genesis",QString(64,'a')},{"signing_address",address},{"registered",false},{"audit_permission",false},{"normal_cycle_permission",false},{"own_report_membership_quorum",false}};
 QJsonObject observation{{"schema","PGN_NORMAL_MINER_ADMISSION_OBSERVATION_V1"},{"state","ready"},{"available",true},{"status",access}};
 auto* accessLabel=button->findChild<QLabel*>("pgn-public-mining-access");check(accessLabel);pgn::ui::presentPublicMiningAccess(button,observation);check(accessLabel->text()=="Mining registration required.");
 access.insert("registered",true);access.insert("audit_permission",true);access.insert("normal_cycle_permission",true);observation.insert("status",access);pgn::ui::presentPublicMiningAccess(button,observation);check(accessLabel->text().contains("two independent auditors"));
 access.insert("own_report_membership_quorum",true);observation.insert("status",access);pgn::ui::presentPublicMiningAccess(button,observation);check(accessLabel->text().contains("Rewards follow independent validation"));
 observation.insert("available",false);pgn::ui::presentPublicMiningAccess(button,observation);check(accessLabel->text().contains("unavailable"));
 access.insert("genesis",QString(64,'b'));observation.insert("available",true);observation.insert("status",access);pgn::ui::presentPublicMiningAccess(button,observation);check(accessLabel->text().contains("unavailable"));
 check(button->findChild<QLabel*>("pgn-profile-public-tag"));
 // The private code stays unreadable while hidden: the hidden picture is the same whatever the code is,
 // so nothing in a screenshot can lead back to it.
 const auto picture=[](QWidget* widget){QImage image(widget->size(),QImage::Format_ARGB32_Premultiplied);image.fill(Qt::black);widget->render(&image);return image;};
 pgn::ui::PrivateCodeField secret(nullptr);secret.setDecoyForTest("PGN-PROFILE-1-"+QString(96,'x'));
 check(secret.concealed());const QImage hidden=picture(&secret);
 secret.reveal("PGN-PROFILE-1-"+QString(96,'A'));check(!secret.concealed());const QImage shownA=picture(&secret);check(shownA!=hidden);
 secret.conceal();check(secret.concealed()&&picture(&secret)==hidden);
 secret.reveal("PGN-PROFILE-1-"+QString(96,'B'));check(picture(&secret)!=shownA);
 secret.conceal();check(picture(&secret)==hidden);
 // A click, Space or Enter asks to show or hide the code.
 int requests=0;secret.activated=[&]{++requests;};
 QMouseEvent press(QEvent::MouseButtonPress,QPointF(5,5),QPointF(5,5),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&secret,&press);check(requests==1);
 QKeyEvent space(QEvent::KeyPress,Qt::Key_Space,Qt::NoModifier);QApplication::sendEvent(&secret,&space);check(requests==2);
 QKeyEvent letter(QEvent::KeyPress,Qt::Key_A,Qt::NoModifier,"a");QApplication::sendEvent(&secret,&letter);check(requests==2);
 // Alex, 26 Dec 2026: a click inside a window held by a menu closed it when the mouse moved while the button was down.
 const auto dragClosesMenu=[](bool held){
  QMenu menu;auto* content=new QWidget;content->setFixedSize(200,120);auto* note=new QLabel("text",content);note->setGeometry(20,20,120,60);
  if(held)pgn::ui::MenuContent::hold(content);
  auto* action=new QWidgetAction(&menu);action->setDefaultWidget(content);menu.addAction(action);menu.popup({100,100});QApplication::processEvents();
  const auto send=[&](QEvent::Type type,QPointF at,Qt::MouseButton button,Qt::MouseButtons down){QMouseEvent event(type,at,note->mapToGlobal(at),button,down,Qt::NoModifier);QApplication::sendEvent(note,&event);QApplication::processEvents();};
  send(QEvent::MouseMove,{5,5},Qt::NoButton,Qt::NoButton);send(QEvent::MouseButtonPress,{5,5},Qt::LeftButton,Qt::LeftButton);
  for(int x=10;x<60;x+=10)send(QEvent::MouseMove,{double(x),12},Qt::NoButton,Qt::LeftButton);
  send(QEvent::MouseButtonRelease,{60,12},Qt::LeftButton,Qt::NoButton);
  return !menu.isVisible();};
 check(dragClosesMenu(false));check(!dragClosesMenu(true));
 // The application's tools: a window opener and an on/off switch, both inside the TOOLS section.
 {bool opened=false;pgn::ui::addProfileTool(button,"Retry held local proof worker",[&opened]{opened=true;});
  auto* toggle=pgn::ui::addProfileToggle(button,"Independent CPU audit",false);check(toggle&&toggle->isCheckable()&&!toggle->isChecked());
  bool seen=false;QObject::connect(toggle,&QAbstractButton::toggled,[&seen](bool on){seen=on;});toggle->click();check(toggle->isChecked()&&seen);
  QPushButton* opener=nullptr;for(auto* tool:button->findChildren<QPushButton*>("pgn-profile-tool"))if(tool->text()=="Retry held local proof worker")opener=tool;
  check(opener!=nullptr);if(opener)opener->click();check(opened);}
 delete button;std::cout<<"PASS "<<checks<<" profile persistence/validation/access/concealment checks\n";}
