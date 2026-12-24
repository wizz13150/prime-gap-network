#undef NDEBUG
// Pictures of the real chat page (the Qt widgets of Horizon, drawn off screen) with trial data: the rail with its
// categories, names in the colour of their role, the menus of a message and of a channel, and a message being
// removed. Nothing is signed and nothing leaves this program.  Usage: social_chat_capture <folder>
#include "social/social_governance.h"
#include "ui/social_view.h"
#include "ui/social_chat_list.h"
#include "ui/public_profile_button.h"
#include "social/social_faces.h"
#include "social/social_link_preview.h"
#include <QBuffer>
#include <QHBoxLayout>
#include <QSettings>
#include <QElapsedTimer>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QInputDialog>
#include <QLabel>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QCheckBox>
#include <QListWidget>
#include <QMenu>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QScrollBar>
#include <QDialog>
#include <QAction>
#include "ui/social_compose_edit.h"
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QTemporaryDir>
#include <cstdio>
#include <memory>
using namespace pgn;
using namespace pgn::social;
namespace {
void need(bool good,const char* why){if(!good){std::fprintf(stderr,"FAILED: %s\n",why);std::fflush(stderr);std::exit(1);}}
QString member(char c){return "0014"+QString(40,c);}
struct World {
    QSet<QString> owners;QVector<gov::Event> events;std::shared_ptr<const gov::State> state;QVector<Participant> people;QVector<Entry> messages;QHash<QString,QString> edits;QHash<QString,QVector<Reaction>> under;QHash<QString,LinkPreview> cards;std::function<void(std::optional<LinkPreview>)> linkTold;
    std::shared_ptr<const QHash<QString,Face>> faces=std::make_shared<const QHash<QString,Face>>();
    void decide(const QString& who,const QJsonArray& ops){const auto at=qMax(QDateTime::currentMSecsSinceEpoch(),state->latest+1);
        events.append(gov::Event{QString("%1").arg(events.size()+1,64,16,QChar('0')),who,at,ops});state=std::make_shared<const gov::State>(gov::resolve(events,owners));}
    QString name(const QString& id)const{for(const auto& person:people)if(person.id==id)return person.name;return id;}
    void say(const QString& who,const QString& text,int minutesAgo){Entry e;e.id=QString("%1").arg(messages.size()+1,64,16,QChar('a'));e.author=name(who);e.authorId=who;e.body=text;e.bbcode=true;
        e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-60*minutesAgo);messages<<e;}
    Snapshot chat(const ReadRequest& request)const{
        Snapshot out;out.identity=request.identity;out.section=request.section;out.window=request.window;out.authenticated=true;out.source="Trial data for pictures";out.observedUtc=QDateTime::currentDateTimeUtc();
        const auto& rules=*state;out.channel=request.channel.isEmpty()?QString("global"):request.channel;
        QVector<Channel> directory;for(const auto& room:rules.directory())directory.append({room.id,room.name,room.topic,room.id=="mersenne"?3:0,room.category.isEmpty()?QString{}:rules.categories.value(room.category).name});
        out.channels=directory;
        QVector<Participant> present;for(auto person:people){for(const auto& role:rules.rolesOf(person.id))person.roleIds<<role.id;present<<person;}
        out.participants=present;out.people=people;out.governance=state;out.chatSend=SendAvailability{true,{}};
        out.faces=faces;
        // A long conversation, read a hundred messages at a time in both directions.
        if(out.channel=="research"){
            static const char* lines[]={"Has anyone checked the gap after 2^89 - 1 this week?","Merit 28.9 on the overnight run, audit pending.","The sieve depth made no difference above 40 bits for me.",
                "Cramér's model says we should see a merit 35 before the end of the month.","Second audit passed, the Gold is in the block.","Which primorial are you starting from?",
                "Twin primes again in the same window, twice in one hour.","I am reading Granville's paper on the maximal gaps tonight.","That one is a first occurrence, I checked the tables.","Thanks, restarting with the new range."};
            const int all=800;int end=all,begin=0;
            const auto number=[](const QString& id){return id.right(4).toInt();};
            if(request.newer){begin=number(request.cursor)+1;end=qMin(all,begin+request.limit);out.newerRemain=end<all;}
            else{if(!request.cursor.isEmpty())end=number(request.cursor);begin=qMax(0,end-request.limit);if(begin>0)out.nextCursor=QString("%1").arg(begin,64,10,QChar('0'));}
            for(int n=begin;n<end;++n){Entry e;const auto& who=people[(n*7+n/3)%people.size()];e.id=QString("%1").arg(n,64,10,QChar('0'));e.author=who.name;e.authorId=who.id;e.body=QString::fromUtf8(lines[(n*3+n/5)%10]);e.bbcode=true;
                e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-60*7*(all-n));e.nameColor=rules.nameColor(e.authorId);out.entries<<e;}
            return out;}
        if(out.channel=="global")for(auto e:messages)if(rules.shows(e.id,e.authorId,"global",e.createdUtc.toMSecsSinceEpoch())){e.nameColor=rules.nameColor(e.authorId);e.pinned=rules.pinned("global",e.id);if(under.contains(e.id))e.reactions=under.value(e.id);if(cards.contains(e.id))e.preview=cards.value(e.id);if(edits.contains(e.id)){e.body=edits.value(e.id);e.edited=true;}out.entries<<e;}
        return out;
    }
};
// A trial profile picture: a head and shoulders on a coloured ground, as small and as compressed as a real one.
Face portrait(const QColor& ground,const QColor& figure){
    QImage image(faces::Side,faces::Side,QImage::Format_RGB32);
    {QPainter painter(&image);painter.setRenderHint(QPainter::Antialiasing);QLinearGradient shade(0,0,0,faces::Side);shade.setColorAt(0,ground.lighter(135));shade.setColorAt(1,ground.darker(150));
     painter.fillRect(image.rect(),shade);painter.setPen(Qt::NoPen);painter.setBrush(figure);painter.drawEllipse(QPointF(48,38),17,19);painter.drawEllipse(QRectF(14,62,68,70));}
    QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"jpeg",82);
    need(!faces::checked(bytes).isNull(),"A trial profile picture is not of the expected shape");
    return {QDateTime::currentMSecsSinceEpoch()-3600000,bytes};
}
// The page, and over it the menus or questions that float above it.
QImage picture(QWidget& page,const QList<QWidget*>& above){
    QImage image=page.grab().toImage();QPainter painter(&image);
    for(auto* widget:above)if(widget&&widget->isVisible())painter.drawPixmap(widget->mapToGlobal(QPoint(0,0))-page.mapToGlobal(QPoint(0,0)),widget->grab());
    return image;
}
QListWidgetItem* row(QListWidget* list,const QString& id){for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==id)return list->item(r);return nullptr;}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);need(argc==2,"Usage: social_chat_capture <folder>");
    // Nothing of this program reads or writes the settings of an installed Horizon.
    QCoreApplication::setOrganizationName("pgn-chat-pictures");QCoreApplication::setApplicationName("trial");
    const QString out=QString::fromLocal8Bit(argv[1]);need(QDir().mkpath(out),"No folder for the pictures");QTemporaryDir temp;need(temp.isValid(),"No temporary folder");
    QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
    const auto wizz=member('a'),rob=member('b'),ben=member('c'),dejan=member('d'),mart=member('e'),ath=member('1'),gapfan=member('2'),noisy=member('3');
    World world;world.owners={wizz,rob,ben};world.state=std::make_shared<const gov::State>(gov::resolve({},world.owners));
    world.people={{wizz,"Wizz","Online",{}},{rob,"Rob44444uk","Online",{}},{ben,"Benxy","Last message 21:14",{}},{dejan,"Dejan","Online",{}},{mart,"mart","Online",{}},{ath,"ATH","Last message 23:29",{}},{gapfan,"gapfan","Online",{}},{noisy,"noisy","Last message 23:50",{}}};
    world.decide(wizz,{gov::ops::role({"og","OG","#f2c94c",50,{},true}),gov::ops::grant(mart,"og"),gov::ops::grant(ath,"og"),gov::ops::grant(dejan,"moderator"),
                       gov::ops::category({"guests","Guests",10}),gov::ops::room(gov::Room{"mersenne","mersenne-forum","For our friends of the Mersenne forum","guests",10})});
    world.say(rob,"Welcome to the friends of the Mersenne forum. You have your own colour here.",42);
    world.say(mart,"Thanks! Happy to see prime gaps getting a home of their own.",40);
    world.say(ath,"Is the merit record of this week already in the list?",33);
    world.say(dejan,"Yes, it shows in [b]merit-records[/b] since this morning.",31);
    world.say(noisy,"BUY CHEAP COINS NOW >>> totally-not-a-scam.example",12);
    world.say(gapfan,"My rig found its first Gold tonight.",9);
    world.say(wizz,"Well done! Roles, channels and moderation are now decided here, signed by our wallets.",4);
    // A link and the card its sender's Horizon prepared for it: title, description and a small picture, as they travel.
    world.say(ath,"The talk about last week's record: https://www.youtube.com/watch?v=PGNgap41",4);
    {LinkPreview told;told.id=QString(64,'7');told.url="https://www.youtube.com/watch?v=PGNgap41";told.title="A record prime gap of merit 41, explained";told.site="YouTube";
     told.description="How the gap was found on the PGN network, how two independent audits confirmed it, and what it means for the search.";
     QImage image(160,90,QImage::Format_RGB32);{QPainter p(&image);QLinearGradient sky(0,0,160,90);sky.setColorAt(0,QColor(0x0d,0x3b,0x44));sky.setColorAt(1,QColor(0x4b,0xc9,0xb0));p.fillRect(image.rect(),sky);
      p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(QColor(255,255,255,230));p.drawPolygon(QPolygonF{{66,28},{66,62},{98,45}});}
     for(int quality=70;quality>=10;quality-=10){QByteArray bytes;QBuffer out(&bytes);out.open(QIODevice::WriteOnly);image.save(&out,"JPEG",quality);if(bytes.size()<=preview::MaxJpeg){told.jpeg=bytes;break;}}
     const auto back=preview::decode(preview::encode(told));need(back&&!back->jpeg.isEmpty(),"The card of the capture does not travel as a real one would");
     world.cards.insert(world.messages.last().id,told);}
    // Emoji: the pictures that come with Horizon inside a sentence, and large in a message made only of emoji.
    world.say(gapfan,QString::fromUtf8("A :gap: of merit 31.4 \U0001F525 two audits done :audit: and a :gold: for the block \U0001F389"),3);
    world.say(dejan,QString::fromUtf8(":gold: :theorem: \U0001F44F"),2);
    // Reactions under two messages, as the node counts them.
    for(const auto& said:std::as_const(world.messages)){
        if(said.body.startsWith("Well done!"))world.under[said.id]={{QString::fromUtf8("\U0001F389"),"Rob44444uk, Benxy, Dejan",QString("3"),false,{rob,ben,dejan},{"Rob44444uk","Benxy","Dejan"}},{QString::fromUtf8("\U0001F44D"),"ATH, mart",QString("2"),false,{ath,mart},{"ATH","mart"}}};
        if(said.body.startsWith("Thanks! Happy"))world.under[said.id]={{QString::fromUtf8("\U0001F525"),"You, Dejan, ATH, Benxy",QString("4"),true},{":gold:","Rob44444uk",QString("1"),false},{":gap:","mart, Dejan",QString("2"),false}};}
    world.messages.last().parents={world.messages[world.messages.size()-2].id};   // an answer: the excerpt above it shows its emoji as pictures too
    const QString spam=world.messages[4].id,pinned=world.messages[0].id;
    // Some members chose a profile picture, the others keep their coloured initials.
    world.faces=std::make_shared<const QHash<QString,Face>>(QHash<QString,Face>{{wizz,portrait("#2b7a78","#def2f1")},{rob,portrait("#7b4fa3","#f1e4ff")},{mart,portrait("#c9902b","#fff3d6")},{dejan,portrait("#2f6fb0","#e0efff")}});
    world.decide(rob,{gov::ops::pin("global",pinned,true)});
    QStringList asked;
    Services services;
    services.read=[&](ReadRequest request,Services::Reply done){if(request.section==Section::Chat)done(world.chat(request),{});else done({},"Not part of these pictures");};
    services.govern=[&](GovernRequest request,std::function<void(GovernResult)> done){
        if(!request.preview){world.decide(request.identity.subject,request.decisions);for(const auto op:request.decisions)asked<<op.toObject().value("t").toString();
            // A reaction taken down by a moderator: it leaves the count, as the node would say a moment later.
            for(const auto op:request.decisions){const auto o=op.toObject();if(o.value("t").toString()!="noreact")continue;auto& list=world.under[o.value("id").toString()];
                for(int n=0;n<list.size();++n){if(list[n].id!=o.value("e").toString())continue;const int at=int(list[n].who.indexOf(o.value("m").toString()));if(at<0)break;
                    list[n].who.removeAt(at);list[n].names.removeAt(at);list[n].label=(list[n].selected?QString("You, "):QString{})+list[n].names.join(", ");list[n].count=QString::number(list[n].count.value_or("1").toInt()-1);
                    if(list[n].count==QString("0"))list.remove(n);break;}}}
        done({request.identity,request.requestId,true,{},{}});};
    // An edit: the new text answers the message and starts with the mark, as the service folds it.
    services.linkPreview=[&](QString,std::function<void(std::optional<LinkPreview>)> done){world.linkTold=std::move(done);};   // the page answers when the capture says so
    services.sendChat=[&](SendRequest request,std::function<void(SendResult)> done){
        if(request.bbcode.startsWith(chatEditMark())&&!request.parents.isEmpty())world.edits.insert(request.parents.first(),request.bbcode.mid(chatEditMark().size()).trimmed());
        else if(request.side&&!chatReactions(request.bbcode).isEmpty())for(const auto& mark:chatReactions(request.bbcode)){   // the reader's own reactions, counted as the node would
            const bool on=mark.on;const auto emoji=mark.emoji;auto& list=world.under[mark.message];int found=-1;
            for(int n=0;n<list.size();++n)if(list[n].id==emoji)found=n;
            if(on&&found<0)list.append({emoji,"You",QString("1"),true});
            else if(on&&!list[found].selected){list[found].selected=true;list[found].count=QString::number(list[found].count.value_or("0").toInt()+1);list[found].label="You, "+list[found].label;}
            else if(!on&&found>=0&&list[found].selected){const int left=list[found].count.value_or("1").toInt()-1;if(left<=0)list.remove(found);else{list[found].selected=false;list[found].count=QString::number(left);}}}
        else if(!request.side)world.say(request.identity.subject,request.bbcode,0);   // a preview travels beside the channel: no message more
        asked<<"sent";done({request.identity,request.channel,request.requestId,SendOutcome::Posted,QString(64,'9'),{}});};
    ui::SocialView view(temp.filePath("drafts.json"),services);view.resize(1366,768);view.show();view.setIdentity({QString(64,'a'),wizz});view.selectSection(Section::Chat);
    for(int i=0;i<20;++i)app.processEvents();
    const auto save=[&](const QString& file,const QList<QWidget*>& above={}){for(int i=0;i<10;++i)app.processEvents();need(picture(view,above).save(out+"/"+file+".png"),"A picture was not saved");std::printf("%s/%s.png\n",qPrintable(out),qPrintable(file));};
    auto* list=view.findChild<QListWidget*>("pgn-social-list-0");auto* channels=view.findChild<QListWidget*>("pgn-social-chat-channels");need(list&&channels,"The chat page has no message list or no rail");
    need(row(list,spam),"The trial messages are not shown");
    save("chat-1-salons-roles-couleurs");
    // The menu of a message written by someone else, as an owner sees it.
    list->setCurrentItem(row(list,spam));list->scrollToItem(row(list,spam));app.processEvents();
    const auto at=list->visualItemRect(row(list,spam)).center();
    emit list->customContextMenuRequested(at);app.processEvents();
    auto* menu=view.findChild<QMenu*>("pgn-social-context-0");
    if(!menu){QContextMenuEvent event(QContextMenuEvent::Mouse,at,list->viewport()->mapToGlobal(at));QApplication::sendEvent(list->viewport(),&event);app.processEvents();menu=view.findChild<QMenu*>("pgn-social-context-0");}
    need(menu,"A message has no menu");
    QAction* remove=nullptr;QMenu* quiet=nullptr;for(auto* action:menu->actions()){if(action->objectName()=="pgn-social-delete-message")remove=action;if(action->menu()&&action->menu()->objectName()=="pgn-social-timeout-menu")quiet=action->menu();}
    need(remove,"An owner is not offered to delete a message");
    save("chat-2-menu-d-un-message",{menu});
    if(quiet){quiet->popup(menu->mapToGlobal(QPoint(menu->width()-4,menu->actionGeometry(quiet->menuAction()).top())));save("chat-3-menu-mise-en-sourdine",{menu,quiet});quiet->hide();}
    // Deleting: a question first, then the message leaves the conversation.
    remove->trigger();menu->hide();app.processEvents();
    auto* question=view.window()->findChild<QMessageBox*>("pgn-social-confirm");need(question,"Deleting a message asks nothing");
    save("chat-4-supprimer-confirmation",{question});
    auto* yes=question->findChild<QPushButton*>("pgn-social-confirm-yes");need(yes,"The question has no button that acts");yes->click();
    for(int i=0;i<30;++i)app.processEvents();
    need(asked.contains("del")&&!row(list,spam),"A deleted message is still shown");
    save("chat-5-apres-suppression");
    // The rail's menu on a channel, as an owner sees it.
    QListWidgetItem* room=nullptr;for(int r=0;r<channels->count();++r)if(channels->item(r)->data(Qt::UserRole).toString()=="mersenne")room=channels->item(r);need(room,"A created channel is not in the rail");
    emit channels->customContextMenuRequested(channels->visualItemRect(room).center());app.processEvents();
    auto* railMenu=view.findChild<QMenu*>("pgn-social-channel-menu");need(railMenu,"A channel has no menu");
    save("chat-6-menu-d-un-salon",{railMenu});
    // The small window that asks for a name ("Rename…").
    // The menu may be gone once its action ran: it is only hidden again if it is still there.
    const QPointer<QMenu> railStill(railMenu);
    {QAction* rename=nullptr;for(auto* action:railMenu->actions())if(action->text().startsWith("Rename"))rename=action;
     if(rename&&rename->isEnabled()){railMenu->hide();rename->trigger();for(int i=0;i<10;++i)app.processEvents();
      QWidget* ask=nullptr;for(auto* each:view.window()->findChildren<QDialog*>("pgn-social-ask"))if(each->isVisible())ask=each;need(ask,"Renaming a channel asks nothing");
      save("chat-18-renommer-un-salon",{ask});static_cast<QDialog*>(ask)->reject();for(int i=0;i<10;++i)app.processEvents();}}
    if(railStill)railStill->hide();
    // The members column's menu.
    if(auto* members=view.findChild<QListWidget*>("pgn-social-chat-members")){QListWidgetItem* who=row(members,gapfan);
        if(who){emit members->customContextMenuRequested(members->visualItemRect(who).center());app.processEvents();
            QMenu* memberMenu=nullptr;for(auto* each:view.findChildren<QMenu*>())if(each->isVisible()&&each!=railMenu&&each!=menu)memberMenu=each;
            if(memberMenu){save("chat-7-menu-d-un-membre",{memberMenu});
                // Banning: a question, with a box to tick to delete the member's messages too.
                QAction* ban=nullptr;for(auto* action:memberMenu->actions())if(action->objectName()=="pgn-social-ban-member")ban=action;need(ban,"An owner is not offered to ban a member");
                ban->trigger();memberMenu->hide();app.processEvents();
                QMessageBox* sure=nullptr;for(auto* box:view.window()->findChildren<QMessageBox*>("pgn-social-confirm"))if(box->isVisible())sure=box;need(sure,"Banning asks nothing");
                auto* purge=sure->findChild<QCheckBox*>("pgn-social-ban-purge");need(purge,"Banning does not offer to delete the member's messages");purge->setChecked(true);
                save("chat-8-bannir-confirmation",{sure});
                auto* go=sure->findChild<QPushButton*>("pgn-social-confirm-yes");need(go,"The ban question has no button that acts");go->click();for(int i=0;i<30;++i)app.processEvents();
                need(asked.contains("ban")&&asked.contains("wipe")&&world.state->banned(gapfan),"The ban with its box ticked was not decided");
                bool gone=true;for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==world.messages[5].id)gone=false;need(gone,"The messages of a banned member are still shown");
                save("chat-9-apres-bannissement");}}}
    // One's own message: edit it.
    const QString mine=world.messages[6].id;need(row(list,mine),"One's own message is not shown");
    list->setCurrentItem(row(list,mine));app.processEvents();emit list->customContextMenuRequested(list->visualItemRect(row(list,mine)).center());app.processEvents();
    QMenu* ownMenu=nullptr;for(auto* each:view.findChildren<QMenu*>("pgn-social-context-0"))if(each->isVisible())ownMenu=each;need(ownMenu,"One's own message has no menu");
    QAction* edit=nullptr;for(auto* action:ownMenu->actions())if(action->objectName()=="pgn-social-edit-message")edit=action;need(edit,"A member is not offered to edit their own message");
    save("chat-10-menu-de-son-message",{ownMenu});
    edit->trigger();ownMenu->hide();app.processEvents();
    // The correction is made where the message is: its text becomes a field, with the two ways out under it.
    auto* editBox=view.findChild<QPlainTextEdit*>("pgn-social-inline-edit");
    need(editBox&&editBox->isVisible()&&editBox->toPlainText().startsWith("Well done!")&&view.findChild<QLabel*>("pgn-social-inline-edit-hint"),"Editing a message does not open a field where the message is");
    editBox->setPlainText("Well done! Roles, channels and moderation are decided here now, each decision signed by a wallet.");
    save("chat-11-modifier-son-message");
    {QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(editBox,&enter);}
    for(int i=0;i<40;++i)app.processEvents();
    need(!view.findChild<QPlainTextEdit*>("pgn-social-inline-edit"),"The field of a correction stays after it is saved");
    need(world.edits.contains(mine),"An edited message was not sent");
    save("chat-12-message-modifie");
    // Profile pictures: in the conversation and in the members column; who may remove messages may take one down.
    if(auto* members=view.findChild<QListWidget*>("pgn-social-chat-members")){
        need(row(members,mart),"A member with a role shown apart is not in the members column");
        emit members->customContextMenuRequested(members->visualItemRect(row(members,mart)).center());app.processEvents();
        QMenu* faceMenu=nullptr;QAction* down=nullptr;
        for(auto* each:view.findChildren<QMenu*>())if(each->isVisible())for(auto* action:each->actions())if(action->objectName()=="pgn-social-remove-face"){faceMenu=each;down=action;}
        need(down,"An owner is not offered to remove a member's profile picture");
        save("chat-13-photo-menu-retirer",{faceMenu});
        down->trigger();faceMenu->hide();app.processEvents();
        QMessageBox* ask=nullptr;for(auto* each:view.window()->findChildren<QMessageBox*>("pgn-social-confirm"))if(each->isVisible())ask=each;need(ask,"Removing a profile picture asks nothing");
        save("chat-14-photo-retirer-confirmation",{ask});
        auto* sure=ask->findChild<QPushButton*>("pgn-social-confirm-yes");need(sure,"The question about a picture has no button that acts");sure->click();
        for(int i=0;i<40;++i)app.processEvents();
        need(asked.contains("noface")&&world.state->faceless.contains(mart),"Removing a profile picture was not decided");
        save("chat-15-photo-retiree");
    }
    // What is typed shows the pictures of Horizon before it is sent.
    {auto* box=view.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");need(box&&box->isEnabled(),"The message box cannot be written in");
     static_cast<ui::SocialComposeEdit*>(box)->insert(QString::fromUtf8("Merit 31.4 on the first try \U0001F525\U0001F389 thanks \U0001F64F"));for(int i=0;i<10;++i)app.processEvents();
     save("chat-19-emojis-dans-la-saisie");box->clear();for(int i=0;i<10;++i)app.processEvents();}
    // The emoji picker, opened from its button over the message box.
    {auto* open=view.findChild<QPushButton*>("pgn-social-format-emoji");need(open&&open->isEnabled(),"The message box has no emoji button that can be used");open->click();for(int i=0;i<10;++i)app.processEvents();
     auto* picker=view.findChild<QFrame*>("pgn-social-emoji-picker");need(picker&&picker->isVisible(),"The emoji picker did not open");
     save("chat-17-emojis-selecteur",{picker});picker->hide();for(int i=0;i<5;++i)app.processEvents();}
    // Far back in a long conversation: the newest rows were let go, "Newer messages" and "Latest messages" lead back.
    {QListWidgetItem* research=nullptr;for(int r=0;r<channels->count();++r)if(channels->item(r)->data(Qt::UserRole).toString()=="research")research=channels->item(r);need(research,"The research channel is not in the rail");
     channels->setCurrentItem(research);emit channels->itemClicked(research);for(int i=0;i<20;++i)app.processEvents();
     auto* older=view.findChild<QPushButton*>("pgn-social-more-0");need(older,"The conversation has no way to older messages");
     for(int page=0;page<6;++page){need(older->isEnabled(),"Going back in a long conversation stopped");older->click();for(int i=0;i<20;++i)app.processEvents();}
     auto* newer=view.findChild<QPushButton*>("pgn-social-newer-0");need(newer&&!newer->isHidden(),"Far back, nothing leads to the newer messages");
     list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum()/2);for(int i=0;i<20;++i)app.processEvents();
     save("chat-20-loin-dans-une-longue-conversation");
     auto* pill=view.findChild<QPushButton*>("pgn-social-new-messages");need(pill&&!pill->isHidden(),"Far back, nothing leads to the latest messages");pill->click();for(int i=0;i<20;++i)app.processEvents();
     need(newer->isHidden(),"The latest messages did not come back");
     QListWidgetItem* general=nullptr;for(int r=0;r<channels->count();++r)if(channels->item(r)->data(Qt::UserRole).toString()=="global")general=channels->item(r);
     if(general){channels->setCurrentItem(general);emit channels->itemClicked(general);for(int i=0;i<20;++i)app.processEvents();}}
    // Reactions: the reader adds a thumb under their own message by a click on the cell.
    {auto* chat=static_cast<ui::SocialChatList*>(list);QString target;for(const auto& said:std::as_const(world.messages))if(said.body.startsWith("Well done!"))target=said.id;
     const QString thumb=QString::fromUtf8("\U0001F44D");const QRect at=chat->reactionRectOf(target,thumb);need(!at.isEmpty()&&list->viewport()->rect().contains(at),"The reactions of a message are not on screen");
     const QPointF p=at.center(),global=list->viewport()->mapToGlobal(p);
     QMouseEvent press(QEvent::MouseButtonPress,p,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&press);
     QMouseEvent release(QEvent::MouseButtonRelease,p,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&release);for(int i=0;i<20;++i)app.processEvents();
     const int signedBefore=int(asked.count("sent"));view.flushReactions();for(int i=0;i<20;++i)app.processEvents();
     need(asked.count("sent")==signedBefore+1&&asked.last()=="sent","A click on a reaction signs nothing, or signs before the reader has finished");list->clearSelection();list->setCurrentItem(nullptr);
     QHoverEvent over(QEvent::HoverMove,p,global,QPointF(-1,-1));QApplication::sendEvent(list->viewport(),&over);
     QMouseEvent move(QEvent::MouseMove,p,global,Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&move);for(int i=0;i<10;++i)app.processEvents();
     save("chat-22-reactions");
     // A moderator takes down someone else's reaction: a right click on the cell, then the member's name.
     {const QPoint spot=chat->reactionRectOf(target,thumb).center();QContextMenuEvent event(QContextMenuEvent::Mouse,spot,list->viewport()->mapToGlobal(spot));QApplication::sendEvent(list->viewport(),&event);for(int i=0;i<10;++i)app.processEvents();
      QMenu* opened=nullptr;for(auto* each:view.findChildren<QMenu*>("pgn-social-context-0"))if(each->isVisible())opened=each;need(opened,"A right click on a reaction opens no menu");
      QMenu* whose=nullptr;QAction* entry=nullptr;for(auto* action:opened->actions())if(action->menu()&&action->menu()->objectName()=="pgn-social-remove-reaction"){whose=action->menu();entry=action;}
      need(whose&&whose->actions().size()==2&&whose->actions()[0]->text()=="ATH"&&whose->actions()[1]->text()=="mart","The menu of a reaction does not name the members a moderator may take it from");
      opened->setActiveAction(entry);whose->popup(opened->mapToGlobal(opened->actionGeometry(entry).topRight()));whose->setActiveAction(whose->actions()[1]);for(int i=0;i<10;++i)app.processEvents();
      save("chat-26-retirer-une-reaction",{opened,whose});
      const int decided=int(asked.size());whose->actions()[1]->trigger();whose->hide();opened->hide();for(int i=0;i<30;++i)app.processEvents();
      need(asked.size()>decided&&asked.contains("noreact"),"Choosing a member in the menu of a reaction decides nothing");
      bool gone=false;for(const auto& r:world.under.value(target))if(r.id==thumb)gone=!r.who.contains(mart)&&r.who.contains(ath);need(gone,"The reaction a moderator took down still counts");
      view.refresh();for(int i=0;i<20;++i)app.processEvents();save("chat-27-reaction-retiree");}}
    // A link's card under its message.
    {QString linked;for(const auto& said:std::as_const(world.messages))if(said.body.contains("https://www.youtube.com/"))linked=said.id;
     auto* chat=static_cast<ui::SocialChatList*>(list);for(int r=0;r<list->count();++r)if(list->item(r)->data(Qt::UserRole).toString()==linked)list->scrollToItem(list->item(r),QAbstractItemView::PositionAtCenter);
     for(int i=0;i<10;++i)app.processEvents();need(!chat->previewRectOf(linked).isEmpty()&&list->viewport()->rect().intersects(chat->previewRectOf(linked)),"The card of a link is not on screen");
     QEvent away(QEvent::Leave);QApplication::sendEvent(list->viewport(),&away);for(int i=0;i<10;++i)app.processEvents();   // the pointer is on no message
     save("chat-23-apercu-de-lien");list->scrollToBottom();for(int i=0;i<10;++i)app.processEvents();
     // The same card being prepared, then ready above the box, before the message is sent.
     auto* draft=view.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");auto* bar=view.findChild<QWidget*>("pgn-social-link-bar");need(draft&&bar,"The box has no place for a link's preview");
     draft->setPlainText("Worth watching before tonight: https://www.youtube.com/watch?v=PGNgap41");QElapsedTimer clock;clock.start();while(clock.elapsed()<1500&&!bar->isVisible())app.processEvents();
     need(bar->isVisible()&&world.linkTold,"The page of the link is not being read");clock.restart();while(clock.elapsed()<700)app.processEvents();save("chat-24-apercu-lecture-de-la-page");
     world.linkTold(world.cards.value(linked));world.linkTold=nullptr;clock.restart();while(clock.elapsed()<700)app.processEvents();save("chat-25-apercu-avant-envoi");
     draft->clear();clock.restart();while(clock.elapsed()<1100)app.processEvents();need(!bar->isVisible(),"The preview stays above an empty box");}
    // The actions on the message under the pointer: answer, correct one's own, the rest of its menu.
    {auto* chat=static_cast<ui::SocialChatList*>(list);QString mine;for(int r=0;r<list->count();++r)if(list->item(r)->data(ui::AuthorIdRole).toString()==wizz&&!list->item(r)->data(Qt::UserRole).toString().startsWith("pending:"))mine=list->item(r)->data(Qt::UserRole).toString();
     need(!mine.isEmpty(),"The conversation of the pictures holds no message of the reader");list->clearSelection();list->setCurrentItem(nullptr);
     const QRect at=chat->toolRectOf(mine,ui::SocialMessageDelegate::ToolEdit);need(!at.isEmpty()&&list->viewport()->rect().contains(at),"One's own message offers no correction under the pointer");
     const QPointF p=at.center(),global=list->viewport()->mapToGlobal(p);
     QHoverEvent over(QEvent::HoverMove,p,global,QPointF(-1,-1));QApplication::sendEvent(list->viewport(),&over);
     QMouseEvent move(QEvent::MouseMove,p,global,Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(list->viewport(),&move);for(int i=0;i<10;++i)app.processEvents();
     save("chat-21-actions-au-survol");
     QEvent leave(QEvent::Leave);QApplication::sendEvent(list,&leave);QHoverEvent out(QEvent::HoverLeave,QPointF(-1,-1),QPointF(-1,-1),p);QApplication::sendEvent(list->viewport(),&out);for(int i=0;i<10;++i)app.processEvents();}
    // The profile button at the top right of the window, with the picture of the identity in use.
    {QWidget bar;bar.setStyleSheet("background:#061b22;");auto* line=new QHBoxLayout(&bar);line->setContentsMargins(24,12,24,12);line->addStretch(1);
     auto* button=ui::createPublicProfileButton(&bar);line->addWidget(button);bar.resize(360,60);bar.show();for(int i=0;i<10;++i)app.processEvents();
     need(bar.grab().save(out+"/chat-16-photo-vignette-en-haut-a-droite.png"),"The profile button was not drawn");std::printf("%s/chat-16-photo-vignette-en-haut-a-droite.png\n",qPrintable(out));}
    return 0;
}
