#pragma once
#include <cstdio>
#include "social/social_drafts.h"
#include "ui/social_view.h"
#include "ui/social_chat_list.h"
#include "ui/social_compose_edit.h"
#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <memory>
#include <stdexcept>

namespace pgn::test::chat {
inline int checks=0;
inline void expect(bool good,const char* why){++checks;if(!good)throw std::runtime_error(why);}
template<class T>inline T* control(QWidget& root,const QString& name){auto* p=root.findChild<T*>(name);expect(p,"Missing Chat test control");return p;}
// The send contract seen from the composer: a message is in the conversation
// the moment it is sent, marked as on its way; the box is free at once; a
// failure hands the words back and a retry is the same operation.
// These callbacks model the Services UI boundary. They do not simulate
// BIP322, grant network rights, or replace native signature tests.
// The first room can be selected by the authenticated reply, before
// any click. Exercise the real composer, store, identity and room changes.
inline void checkRoomDrafts(const QString& path){
    using namespace social;
    const Identity id{QString(64,'a'),"SYNTHETIC-DRAFT-OWNER"};
    const Identity other{id.genesis,"SYNTHETIC-OTHER-OWNER"};
    for(const auto scenario:QStringList{"new","legacy","both","full","early"}){
        const auto base=QFileInfo(path).absolutePath()+"/room-drafts/"+scenario+"/drafts.json";
        DraftStore store(base);Drafts seed;
        if(scenario=="legacy"||scenario=="both")seed.sections[0].body="unscoped";
        if(scenario=="both")seed.chats["one"]="existing";
        if(scenario=="full")for(int i=0;i<16;++i)seed.chats[QString::number(i)]="kept";
        expect(store.save(id,seed).isEmpty(),"Cannot seed isolated drafts");
        Services services;Services::Reply delayed;
        bool defer=scenario=="early";bool initial=true;
        const auto snapshot=[&](ReadRequest request){
            Snapshot data;data.identity=request.identity;data.section=request.section;data.authenticated=true;
            data.source="SYNTHETIC ROOM DIRECTORY";data.observedUtc=QDateTime::currentDateTimeUtc();
            data.channel=request.channel.isEmpty()?"one":request.channel;
            data.channels=QVector<Channel>{{"one","One",{}},{"two","Two",{}}};
            data.chatHistoryGeneration=QString(64,'d');return data;
        };
        ReadRequest first{Section::Chat,id};
        services.read=[&](ReadRequest request,Services::Reply done){
            if(request.section!=Section::Chat)return;
            if(initial){first=request;initial=false;}
            if(defer){delayed=done;return;}
            done(snapshot(request),{});
        };
        ui::SocialView view(base,services);view.setIdentity(id);view.selectSection(Section::Chat);
        auto* body=control<QPlainTextEdit>(view,"pgn-social-draft-body-0");
        auto* rooms=control<QListWidget>(view,"pgn-social-chat-channels");
        if(defer){
            expect(bool(delayed),"Missing first room read");
            body->setPlainText("unscoped");defer=false;delayed(snapshot(first),{});
        }
        expect(rooms->count()==2&&rooms->currentRow()==0,"No default room");
        const auto choose=[&](int row){
            rooms->setCurrentRow(row);
            expect(QMetaObject::invokeMethod(rooms,"itemClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,rooms->item(row))),"Room click failed");
        };
        if(scenario=="full"){
            expect(!body->isEnabled(),"Unsaveable draft at channel limit");
            Drafts full;expect(view.saveDrafts()&&store.load(id,full).isEmpty()&&full.chats==seed.chats,"Full draft map changed");
            continue;
        }
        if(scenario=="new")body->setPlainText("first");
        else expect(body->toPlainText()=="unscoped","Original local draft hidden");
        expect(view.saveDrafts(),"Default draft was not saved");
        choose(1);expect(body->toPlainText().isEmpty(),"Default draft leaked to second room");
        body->setPlainText("second");choose(0);
        const auto expected=scenario=="new"?"first":scenario=="both"?"existing":"unscoped";
        expect(body->toPlainText()==expected,"First draft disappeared on return");
        if(scenario=="both"){body->clear();body->setPlainText("existing");}
        choose(1);expect(body->toPlainText()=="second","Rapid switch lost second draft");
        view.setIdentity(other);expect(body->toPlainText().isEmpty(),"Room draft leaked across identities");
        view.setIdentity(id);
        expect(body->toPlainText()==(scenario=="new"?"first":"unscoped"),"Default draft not restored after identity change");
        Drafts saved;
        expect(store.load(id,saved).isEmpty()&&saved.chats.value("two")=="second","Second draft missing on disk");
        if(scenario=="new")expect(saved.chats.value("one")=="first"&&saved.sections[0].body.isEmpty(),"New draft not keyed");
        else expect(saved.sections[0].body=="unscoped"&&saved.chats.value("one")==seed.chats.value("one"),"Historical draft overwritten");
    }
}
inline void checkLegacyConflict(const QString& path,bool full){
    using namespace social;
    const Identity id{QString(64,'a'),"SYNTHETIC-COLLISION-OWNER"};
    const Identity other{id.genesis,"SYNTHETIC-OTHER"};
    const auto base=QFileInfo(path).absolutePath()+(full?"/limit-case/":"/collision-case/")+"drafts.json";
    DraftStore store(base);Drafts seed;seed.sections[0].body="unscoped";
    if(full){
        for(int i=1;i<=15;++i)seed.chats[QString::number(i)]="kept";
        seed.chats["two"]="available";
    }else seed.chats["one"]="existing";
    expect(store.save(id,seed).isEmpty(),"Cannot seed collision");
    int sends=0;Services services;
    services.sendChat=[&](SendRequest,auto){++sends;};
    services.read=[](ReadRequest request,Services::Reply done){
        if(request.section!=Section::Chat)return;
        Snapshot data;data.identity=request.identity;data.section=request.section;data.authenticated=true;
        data.source="SYNTHETIC ROOM DIRECTORY";data.observedUtc=QDateTime::currentDateTimeUtc();
        data.channel=request.channel.isEmpty()?"one":request.channel;
        data.channels=QVector<Channel>{{"one","One",{}},{"two","Two",{}}};
        data.chatSend=SendAvailability{true,{}};data.chatHistoryGeneration=QString(64,'d');done(data,{});
    };
    ui::SocialView view(base,services);view.setIdentity(id);view.selectSection(Section::Chat);
    auto* body=control<QPlainTextEdit>(view,"pgn-social-draft-body-0");
    auto* rooms=control<QListWidget>(view,"pgn-social-chat-channels");
    auto* send=control<QPushButton>(view,"pgn-social-send-0");
    auto* clear=control<QPushButton>(view,"pgn-social-clear-0");
    auto* bold=control<QPushButton>(view,"pgn-social-format-b");
    expect(body->toPlainText()=="unscoped"&&body->isReadOnly(),"Old draft not protected");
    expect(!clear->isEnabled()&&!bold->isEnabled()&&!send->isEnabled(),"Old draft actions not protected");
    clear->click();send->click();body->insertPlainText("stray");
    expect(sends==0&&body->toPlainText()=="unscoped","Old draft mutation or send");
    const auto choose=[&](int row){
        rooms->setCurrentRow(row);
        expect(QMetaObject::invokeMethod(rooms,"itemClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,rooms->item(row))),"Room click failed");
    };
    choose(full?1:0);
    expect(!body->isReadOnly()&&body->toPlainText()==(full?"available":"existing"),"Keyed draft not restored");
    expect(clear->isEnabled()&&bold->isEnabled()&&send->isEnabled(),"Room actions not restored");
    view.setIdentity(other);view.setIdentity(id);
    expect(body->isReadOnly()&&body->toPlainText()=="unscoped","Old draft lost on identity switch");
    Drafts saved;expect(store.load(id,saved).isEmpty()&&saved.sections[0].body=="unscoped"
        &&saved.chats==seed.chats,"Prior text changed on disk");
    if(full){
        choose(1);clear->click();choose(0);
        expect(!body->isReadOnly()&&body->toPlainText()=="unscoped","Opening a slot failed to release old draft");
        body->setPlainText("new one");expect(view.saveDrafts(),"New draft not saved");
        seed.chats.remove("two");seed.chats["one"]="new one";
        expect(store.load(id,saved).isEmpty()&&saved.chats==seed.chats&&saved.sections[0].body.isEmpty(),"Slot reuse failed");
    }
}
inline void checkEditedLegacyDraft(const QString& path){
    using namespace social;
    const Identity id{QString(64,'a'),"SYNTHETIC-EDITED-OWNER"};
    const Identity other{id.genesis,"SYNTHETIC-OTHER"};
    const auto base=QFileInfo(path).absolutePath()+"/edited-legacy/drafts.json";
    DraftStore store(base);Drafts seed;seed.sections[0].body="unscoped";
    expect(store.save(id,seed).isEmpty(),"Cannot seed old chat draft");
    QString automatic="one";Services services;
    services.read=[&](ReadRequest request,Services::Reply done){
        if(request.section!=Section::Chat)return;
        Snapshot data;data.identity=request.identity;data.section=request.section;data.authenticated=true;
        data.source="SYNTHETIC ROOM DIRECTORY";data.observedUtc=QDateTime::currentDateTimeUtc();
        data.channel=request.channel.isEmpty()?automatic:request.channel;
        data.channels=QVector<Channel>{{"one","One",{}},{"two","Two",{}}};
        data.chatHistoryGeneration=QString(64,'d');done(data,{});
    };
    ui::SocialView view(base,services);view.setIdentity(id);view.selectSection(Section::Chat);
    auto* body=control<QPlainTextEdit>(view,"pgn-social-draft-body-0");
    auto* rooms=control<QListWidget>(view,"pgn-social-chat-channels");
    expect(rooms->currentRow()==0&&body->toPlainText()=="unscoped","Original draft not available");
    body->clear();body->setPlainText("for one");
    view.setIdentity(other);expect(body->toPlainText().isEmpty(),"Previous identity leaked");
    automatic="two";view.setIdentity(id);
    expect(rooms->currentRow()==1,"Changed default not selected");
    const auto onTwo=body->toPlainText();
    rooms->setCurrentRow(0);
    expect(QMetaObject::invokeMethod(rooms,"itemClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,rooms->item(0))),"Room click failed");
    Drafts saved;expect(store.load(id,saved).isEmpty(),"Cannot reopen draft store");
    std::printf("new text on two=%d on one=%d unscoped=%d keyed=%d\n",int(onTwo=="for one"),
        int(body->toPlainText()=="for one"),int(saved.sections[0].body=="for one"),int(saved.chats.value("one")=="for one"));
    expect(onTwo.isEmpty()&&body->toPlainText()=="for one","Fresh text followed the default instead of its room");
    expect(saved.sections[0].body.isEmpty()&&saved.chats.value("one")=="for one","Fresh text saved without a room");
}
inline void run(const QString& path){
    checkEditedLegacyDraft(path);
    checkLegacyConflict(path,false);
    checkLegacyConflict(path,true);
    checkRoomDrafts(path);
    using namespace social;
    const Identity a{QString(64,'a'),"SYNTHETIC-SIGNING-SCRIPT-A"};
    const Identity b{a.genesis,"SYNTHETIC-SIGNING-SCRIPT-B"};
    struct Pending{SendRequest request;std::function<void(SendResult)> done;};
    QVector<Pending> pending;
    Services services;
    services.read=[](ReadRequest req,Services::Reply done){
        Snapshot s;s.identity=req.identity;s.section=req.section;s.authenticated=true;
        s.source="SYNTHETIC UI CONTRACT ONLY";s.observedUtc=QDateTime::currentDateTimeUtc();
        s.channel=req.channel.isEmpty()?"synthetic-channel":req.channel;
        s.channels=QVector<Channel>{{s.channel,"Synthetic channel",{}}};
        s.chatSend=SendAvailability{true,{}};done(s,{});
    };
    services.sendChat=[&](SendRequest req,auto done){pending.append({req,done});};
    auto view=std::make_unique<ui::SocialView>(path,services);view->setIdentity(a);
    auto body=[&](){return control<QPlainTextEdit>(*view,"pgn-social-draft-body-0");};
    auto send=[&](){return control<QPushButton>(*view,"pgn-social-send-0");};
    auto reason=[&](){return control<QLabel>(*view,"pgn-social-send-reason-0")->text();};
    auto list=[&](){return control<QListWidget>(*view,"pgn-social-list-0");};
    auto shown=[&](int row){return ui::SocialMessageDelegate::row(list()->model()->index(row,0));};
    auto complete=[](const Pending& p,SendOutcome outcome,QString message={},QString why={}){
        p.done({p.request.identity,p.request.channel,p.request.requestId,outcome,message,why});
    };
    const QString source="[b]Source[/b]\nFormatting stays visible",visible="Source\nFormatting stays visible";
    body()->setPlainText(visible);{auto cursor=body()->textCursor();cursor.setPosition(0);cursor.setPosition(6,QTextCursor::KeepAnchor);body()->setTextCursor(cursor);control<QPushButton>(*view,"pgn-social-format-b")->click();}send()->click();expect(pending.size()==1,"Composer did not call send adapter");
    const auto first=pending.last();expect(first.request.identity==a&&first.request.bbcode==source&&!first.request.requestId.isEmpty(),"Send changed canonical identity/source");
    expect(list()->count()==1&&shown(0).delivery==Delivery::Sending&&shown(0).body==source&&shown(0).own,"A sent message is not in the conversation at once, marked as on its way");
    expect(body()->toPlainText().isEmpty()&&!send()->isEnabled(),"Sending did not free the message box");
    send()->click();expect(pending.size()==1,"An empty box sent a message");
    // A node that answers late: the message stays on its way, the box stays free, and the final answer still counts.
    complete(first,SendOutcome::Waiting,{},"Your node is busy");
    expect(list()->count()==1&&shown(0).delivery==Delivery::Sending&&shown(0).deliveryNote.contains("busy")&&body()->toPlainText().isEmpty(),"A message still on its way was given back or marked as not sent");
    complete(first,SendOutcome::Uncertain,{},"Connection lost");
    expect(list()->count()==1&&shown(0).delivery==Delivery::Failed&&shown(0).deliveryNote.contains("Connection lost"),"An unconfirmed message is not marked as not sent, with the reason");
    expect(body()->toPlainText()==visible&&send()->isEnabled(),"An unconfirmed message did not hand its words back for a retry");
    send()->click();expect(pending.size()==2&&pending.last().request.requestId==first.request.requestId&&pending.last().request.bbcode==source,"Retry duplicated operation or changed source");
    expect(list()->count()==1&&shown(0).delivery==Delivery::Sending,"A retry must reuse its row, not add one");
    const auto retry=pending.last();complete(first,SendOutcome::Accepted,"late-old-completion");
    expect(shown(0).delivery==Delivery::Sending,"A completion that was already used changed the retry");
    complete(retry,SendOutcome::Accepted,"synthetic-receipt-id");
    expect(body()->toPlainText().isEmpty()&&list()->count()==1&&shown(0).delivery==Delivery::Published,"A confirmed message must stay in place, no longer marked as on its way");
    view->refresh();view->refresh();expect(list()->count()==0,"A confirmed message the node never shows must not linger forever");
    body()->setPlainText("New source after confirmation");complete(retry,SendOutcome::Accepted,"duplicate");
    expect(body()->toPlainText()=="New source after confirmation","Duplicate confirmation cleared a newer draft");
    // The same words twice are two messages, not a retry.
    body()->setPlainText("ok");send()->click();const auto ok1=pending.last();body()->setPlainText("ok");send()->click();const auto ok2=pending.last();
    expect(ok1.request.requestId!=ok2.request.requestId&&list()->count()==2&&pending.size()==4,"The same words sent twice must be two messages");
    complete(ok1,SendOutcome::Posted,"synthetic-ok-1");complete(ok2,SendOutcome::Posted,"synthetic-ok-2");view->refresh();view->refresh();
    expect(list()->count()==0,"Confirmed messages did not leave the waiting rows");
    // What is being written is never touched by an answer to an earlier message.
    body()->setPlainText("First");send()->click();const auto edited=pending.last();body()->setPlainText("Edited while pending");complete(edited,SendOutcome::Accepted,"synthetic-receipt-id-2");
    expect(body()->toPlainText()=="Edited while pending","A confirmation erased what was being written");
    view->refresh();view->refresh();
    send()->click();const auto refused=pending.last();body()->setPlainText("Next thought");complete(refused,SendOutcome::Rejected,{},"Too long");
    if(list()->count()!=1||shown(0).delivery!=Delivery::Failed||!shown(0).deliveryNote.contains("Too long")||shown(0).body!=refused.request.bbcode||body()->toPlainText()!="Next thought"){
        std::fprintf(stderr,"refusal state: rows=%d box=[%s]\n",list()->count(),qPrintable(body()->toPlainText()));
        for(int i=0;i<list()->count();++i){const auto r=shown(i);std::fprintf(stderr,"  row %d delivery=%d own=%d body=[%s] note=[%s]\n",i,int(r.delivery),int(r.own),qPrintable(r.body),qPrintable(r.deliveryNote));}}
    expect(body()->toPlainText()=="Next thought"&&list()->count()==1&&shown(0).delivery==Delivery::Failed&&shown(0).deliveryNote.contains("Too long")&&shown(0).body==refused.request.bbcode&&refused.request.bbcode.contains("Edited while pending"),
           "A refusal must mark its own message and leave the box alone");
    body()->setPlainText("Scoped source");send()->click();const auto stale=pending.last();view->setIdentity(b);body()->setPlainText("Other identity source");
    complete(stale,SendOutcome::Accepted,"stale-identity");expect(body()->toPlainText()=="Other identity source"&&list()->count()==0,"Old identity send modified the current identity");
    view->setIdentity(a);expect(body()->toPlainText().isEmpty()&&list()->count()==0,"Identity return invented a draft or a message");
    body()->setPlainText("Scoped source");send()->click();const auto restored=pending.last();expect(restored.request.requestId==stale.request.requestId,"Identity return did not resume the exact pending operation");
    complete(restored,SendOutcome::Uncertain,{},"Lost reply before restart");view.reset();
    view=std::make_unique<ui::SocialView>(path,services);view->setIdentity(a);
    expect(body()->toPlainText()=="Scoped source","Restart lost the words of an unconfirmed message");
    send()->click();const auto restarted=pending.last();expect(restarted.request.requestId==restored.request.requestId,"Restart retry created duplicate operation");
    complete(restarted,SendOutcome::Posted,"synthetic-local-id","Posted locally · awaiting recipient receipt");
    expect(body()->toPlainText().isEmpty()&&!reason().contains("receipt")&&!reason().contains("Posted")&&!reason().contains("Delivered"),"Publication jargon reached the composer");
    body()->setPlainText("Unauthorized source");send()->click();const auto denied=pending.last();
    complete(denied,SendOutcome::Rejected,{},"401 revoked credential");expect(body()->toPlainText()=="Unauthorized source"&&!send()->isEnabled()&&reason().contains("401"),"Revoked send remained enabled or lost source");
    view->refresh();send()->click();const auto mismatch=pending.last();auto wrong=mismatch.request.identity;wrong.genesis=QString(64,'b');
    expect(mismatch.request.requestId==denied.request.requestId,"A refused message retried as a different operation");
    mismatch.done({wrong,mismatch.request.channel,mismatch.request.requestId,SendOutcome::Accepted,"forged-context",{}});
    expect(body()->toPlainText()=="Unauthorized source"&&!send()->isEnabled()&&reason().contains("scope mismatch"),"Wrong-genesis send response accepted");
    // A focused button must return to the editor before disabling during an
    // async send; otherwise Qt advances focus to an unrelated navigation row.
    view->resize(1366,900);view->show();QApplication::processEvents();view->refresh();
    body()->setPlainText("Mouse focus source");send()->setFocus();send()->click();
    expect(view->focusWidget()==body(),"Disabling focused Send advanced focus away from editor");
    const auto focusPending=pending.last();auto* search=control<QLineEdit>(*view,"pgn-social-search-0");search->setFocus();
    complete(focusPending,SendOutcome::Accepted,"focus-receipt");
    expect(view->focusWidget()==search,"Async send completion stole later search focus");
    // Actual composer event filter: Shift+Enter is a newline, Enter submits.
    view->refresh();body()->setPlainText("Keyboard source");const int before=pending.size();
    QKeyEvent newline(QEvent::KeyPress,Qt::Key_Return,Qt::ShiftModifier);QApplication::sendEvent(body(),&newline);
    expect(pending.size()==before&&body()->toPlainText().contains('\n'),"Shift+Enter sent rather than inserted newline");
    const auto typed=static_cast<ui::SocialComposeEdit*>(body())->wireSource();
    QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(body(),&enter);
    expect(pending.size()==before+1&&pending.last().request.bbcode==typed&&body()->toPlainText().isEmpty(),"Enter did not send the exact source and free the box");
    const auto destroyed=pending.last();view.reset();complete(destroyed,SendOutcome::Accepted,"after-destruction");
    expect(true,"Destroyed widget callback survived safely");
}
}
