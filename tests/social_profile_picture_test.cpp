#include "ui/public_profile_button.h"
#include "social/social_members.h"
#include "ui/social_entry_delegate.h"
#include <QListWidget>
#include <cstdlib>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>

using namespace pgn;
namespace {
void require(bool ok,const char* why) {
    if(ok)return;
    std::fprintf(stderr,"%s\n",why);
    std::exit(1);
}
template<class Ready> void waitFor(QApplication& app,Ready ready) {
    QElapsedTimer clock;
    clock.start();
    while(!ready()&&clock.elapsed()<3000){
        app.processEvents();
        QThread::msleep(5);
    }
    require(ready(),"The profile picture control did not become ready.");
}
}

int main(int argc,char** argv){
    qputenv("QT_QPA_PLATFORM","offscreen");
    QApplication app(argc,argv);
    app.setOrganizationName("PGN-SOL11-test");
    app.setApplicationName("Picture test");
    QTemporaryDir scratch;
    require(scratch.isValid(),"The test directory is unavailable.");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,scratch.path());
    {
        QSettings settings;
        settings.setValue("public/profileName","Trial profile");
        settings.setValue("public/profileChosen",true);
        settings.setValue("public/publishDeclined",true);
    }

    QImage panorama(720,240,QImage::Format_ARGB32_Premultiplied);
    panorama.fill(Qt::transparent);
    {
        QPainter paint(&panorama);
        QLinearGradient gradient(0,0,panorama.width(),panorama.height());
        gradient.setColorAt(0,QColor("#254f91"));
        gradient.setColorAt(.5,QColor("#47877f"));
        gradient.setColorAt(1,QColor("#ad537b"));
        paint.fillRect(panorama.rect(),gradient);
        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(QPen(QColor("#c1eee0"),4));
        paint.setBrush(QColor("#a1dfc4"));
        paint.drawEllipse(QRect(338,42,155,155));
        paint.setBrush(QColor("#163749"));
        paint.drawEllipse(QRect(375,79,80,80));
        paint.setPen(Qt::NoPen);
        paint.setBrush(QColor("#f5d686"));
        paint.drawEllipse(QRect(400,105,30,30));
    }
    const auto path=scratch.filePath("panorama.png");
    require(panorama.save(path),"The synthetic picture could not be written.");
    const auto jpeg=social::faces::prepare(path);
    require(!jpeg.isEmpty(),"The synthetic picture did not encode.");

    auto& faces=ui::SocialFaces::shared();
    const QString profile="0014"+QString(40,'1'),miner=QString(64,'2'),other="0014"+QString(40,'3');
    faces.setSelf(profile);
    auto pictures=std::make_shared<QHash<QString,social::Face>>();
    pictures->insert(profile,{10,jpeg});
    pictures->insert(other,{9,jpeg});
    faces.set(pictures,{},{{profile,miner}});
    require(faces.has(miner)&&faces.has(profile),"The same picture must appear under a verified alias.");
    const auto liveIcon=ui::SocialFaceIcon(miner,"Trial owner");
    const auto portraitIcon=liveIcon.pixmap(20,20).toImage();
    require(!faces.has("Trial profile"),"A display name must not select a picture.");
    auto deleted=std::make_shared<QHash<QString,social::Face>>(*pictures);
    (*deleted)[profile]={11,{}};
    faces.set(deleted,{},{{profile,miner},{other,miner}});
    require(!faces.has(miner)&&!faces.has(other),"Removal must also suppress older pictures from aliases.");
    require(liveIcon.pixmap(20,20).toImage()!=portraitIcon,"An already created menu icon must follow removal.");
    faces.set(pictures,{},{{profile,miner}});
    const QString capture=qEnvironmentVariable("PGN_SOL11_CAPTURES");
    if(!capture.isEmpty()){
        social::MembersInput input;
        input.self=profile;
        input.participants={{miner,"Trial owner",{},{"owner"}},{profile,"Trial owner","You",{}},
                            {other,"Moderator","Last message 11:10",{"mod"}},{"participant","Conversation member","Last message 11:07",{}}};
        input.roles={{"owner","Owners",100,{},false},{"mod","Moderators",40,{},false}};
        input.aliases.insert(profile,miner);
        input.colors.insert(miner,"#f2c94c");
        input.colors.insert(other,"#89caff");
        QListWidget list;
        list.resize(235,270);
        list.setStyleSheet("QListWidget{background:#07171d;border:1px solid #28434a;color:#c9eee7;}");
        list.setItemDelegate(new ui::SocialMemberDelegate(&list));
        for(const auto& row:social::memberRows(input)){
            auto* item=new QListWidgetItem(row.heading?QString("%1 — %2").arg(row.title).arg(row.count):
                row.name+(row.status.isEmpty()?QString{}:"\n"+row.status),&list);
            if(row.heading)item->setFlags(Qt::NoItemFlags);
            else{
                item->setData(Qt::UserRole,row.id);
                item->setData(ui::MemberSelfRole,row.self);
                item->setData(ui::MemberColorRole,row.color);
            }
        }
        list.show();
        app.processEvents();
        require(list.count()==6&&list.grab().save(capture+"/sol11-members.png"),"Could not render the role member list.");
    }
    faces.set({}, {}, {{profile,miner}});

    QWidget window;
    window.resize(590,530);
    auto* button=ui::createPublicProfileButton(&window);
    button->move(404,14);
    button->resize(170,30);
    auto* field=button->findChild<QLineEdit*>("pgn-public-profile-name");
    require(field,"The public name field is missing.");
    field->setText("Unpublished trial");
    int publications=0;
    auto* tool=ui::addProfilePictureTool(button,[&](QByteArray bytes,bool remove,auto done){
        require(remove||!social::faces::checked(bytes).isNull(),"Apply must produce the existing wire format.");
        ++publications;
        auto update=std::make_shared<QHash<QString,social::Face>>();
        update->insert(profile,{20+publications,std::move(bytes)});
        faces.set(update,{},{{profile,miner}});
        done(true,{});
    });
    require(tool,"The profile picture tool is missing.");
    window.show();
    auto* menu=button->menu();
    menu->popup(button->mapToGlobal(QPoint(0,button->height())));
    app.processEvents();
    tool->click();
    app.processEvents();
    auto* page=static_cast<ui::ProfilePictureEditor*>(menu->findChild<QWidget*>("pgn-profile-picture-editor"));
    require(page&&page->isVisible()&&menu->isVisible(),"Opening the picture page closed its panel.");
    auto* apply=page->findChild<QPushButton*>("pgn-profile-picture-apply");
    auto* zoom=page->findChild<QSlider*>("pgn-profile-picture-zoom");
    auto* canvas=static_cast<ui::ProfileCropCanvas*>(page->findChild<QWidget*>("pgn-profile-picture-canvas"));
    require(apply&&zoom&&canvas&&!apply->isVisible(),"The empty page must have no Apply action.");
    for(auto* candidate:page->findChildren<QPushButton*>())if(candidate->text()=="Choose image")candidate->click();
    app.processEvents();
    auto* picker=page->findChild<QFileDialog*>();
    require(picker&&picker->isVisible()&&menu->isVisible(),"The in-panel chooser closed its panel.");
    page->goBack();
    app.processEvents();
    require(!picker->isVisible()&&page->isVisible()&&menu->isVisible(),"Back must leave the chooser in the panel.");

    page->importFile(path);
    waitFor(app,[&]{return apply->isVisible()&&apply->isEnabled();});
    zoom->setValue(156);
    const auto centered=canvas->sourceRect();
    QKeyEvent right(QEvent::KeyPress,Qt::Key_Left,Qt::NoModifier);
    app.sendEvent(canvas,&right);
    require(canvas->sourceRect().left()>centered.left(),"Keyboard movement did not reposition the image.");
    app.processEvents();
    waitFor(app,[&]{return menu->rect().contains(QRect(apply->mapTo(menu,QPoint{}),apply->size()));});
    // Closed from the picture page, then opened again: the whole profile shows, down to its last tool.
    const auto whole=[&](const char* when){
        auto* panel=menu->findChild<QWidget*>("pgn-profile-panel");
        require(panel&&panel->isVisible()&&panel->height()>=panel->sizeHint().height()
                &&menu->rect().contains(QRect(tool->mapTo(menu,QPoint{}),tool->size())),when);
    };
    menu->hide();
    app.processEvents();
    menu->popup(button->mapToGlobal(QPoint(0,button->height())));
    app.processEvents();
    whole("The profile keeps the height of the picture page.");
    ui::addProfileTool(button,"Another tool",[]{});
    ui::addProfileTool(button,"One more tool",[]{});
    menu->hide();
    app.processEvents();
    menu->popup(button->mapToGlobal(QPoint(0,button->height())));
    app.processEvents();
    whole("A tool added later is cut off.");
    tool->click();
    app.processEvents();
    page->importFile(path);
    waitFor(app,[&]{return apply->isVisible()&&apply->isEnabled();});
    if(!capture.isEmpty())require(menu->grab().save(capture+"/sol11-profile-picture.png"),"Could not save the photo capture.");
    apply->click();
    app.processEvents();
    require(publications==1&&faces.has(profile)&&faces.has(miner)&&!apply->isVisible(),"Apply did not update both picture identities at once.");
    QPushButton* remove=nullptr;
    for(auto* candidate:page->findChildren<QPushButton*>())if(candidate->text()=="Remove")remove=candidate;
    require(remove&&remove->isVisible(),"Remove is missing after Apply.");
    remove->click();
    require(publications==1&&remove->text()=="Confirm removal","Removal needs inline confirmation.");
    remove->click();
    require(publications==2&&!faces.has(miner),"Removal did not refresh the ranking alias.");
    page->goBack();
    app.processEvents();
    require(field->isVisible()&&field->text()=="Unpublished trial","The draft name was overwritten.");
    tool->click();
    app.processEvents();
    QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);
    app.sendEvent(page,&escape);
    require(menu->isVisible()&&field->isVisible()&&field->text()=="Unpublished trial","Escape did not return to the same draft.");
    menu->hide();
    std::puts("Profile picture editor, draft, aliases, crop, choose, apply and remove passed.");
}
