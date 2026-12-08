// The Social tab is a dark room of Horizon: the conversation, the composer and
// the leaderboard are measured on the actual widgets, pixel by pixel.
#include "ui/social_view.h"
#include "ui/social_dark.h"
#include "ui/social_chat_style.h"
#include "ui/social_workspace_refinement.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QImage>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QHeaderView>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace pgn;
namespace D=pgn::ui::SocialDark;
static int checks=0;
static void check(bool good,const QString& why){++checks;if(!good)throw std::runtime_error(why.toStdString());}
static double luminance(QColor c){const auto part=[](double v){return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4);};
    return .2126*part(c.redF())+.7152*part(c.greenF())+.0722*part(c.blueF());}
static double contrast(QColor a,QColor b){const auto x=luminance(a),y=luminance(b);return (qMax(x,y)+.05)/(qMin(x,y)+.05);}
// A dark surface: its ground is dark, and light pixels are ink, not a panel.
static void dark(QWidget* widget,const QString& name){
    check(widget&&widget->isVisible()&&widget->width()>40&&widget->height()>20,name+" is not on screen");
    const auto image=widget->grab().toImage();
    qint64 light=0,total=0;
    for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x){++total;if(image.pixelColor(x,y).lightness()>140)++light;}
    check(light*100<total*15,QString("%1 is a light surface: %2 % light pixels").arg(name).arg(light*100/total));
    QHash<QRgb,int> grounds;for(int y=0;y<image.height();y+=3)for(int x=0;x<image.width();x+=3)++grounds[image.pixel(x,y)];
    QRgb ground=0;int best=0;for(auto it=grounds.begin();it!=grounds.end();++it)if(it.value()>best){best=it.value();ground=it.key();}
    check(QColor::fromRgba(ground).lightness()<40,name+" ground is not dark: "+QColor::fromRgba(ground).name());
}
int main(int argc,char** argv){
    try{
        if(!test::prepareOffscreen())return 2;
        QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));
        for(const auto ground:{D::Deep,D::Base,D::Surface,D::Raised,D::Selected}){
            for(const auto ink:{D::Text,D::TextSoft,D::TextMuted})
                if(ink!=D::TextMuted||ground!=D::Selected) // muted ink is never set on a selected row
                check(contrast(D::color(ink),D::color(ground))>=4.5,"Reading ink lacks contrast: "+D::css(ink)+" on "+D::css(ground));
            check(contrast(D::color(D::Accent),D::color(ground))>=4.5,"Accent lacks contrast on "+D::css(ground));
        }
        for(const auto ground:{D::Deep,D::Base,D::Surface})
            check(contrast(D::color(D::TextFaint),D::color(ground))>=3,"Faint ink lacks contrast on "+D::css(ground));
        check(contrast(D::color(D::Link),D::color(D::Base))>=4.5&&contrast(D::color(D::Text),D::color(D::AccentDeep))>=4.5,"Link or filled-button ink lacks contrast");
        for(int n=0;n<64;++n)check(contrast(D::color(D::Text),D::avatar(QString::number(n)))>=3,"Avatar initials lack contrast");
        for(const auto& sheet:{ui::SocialConversationStyle(),ui::SocialWorkspaceRefinement(),ui::SocialLeaderboardPageStyle(),ui::SocialLeaderboardTableStyle()})
            check(!sheet.contains('@')&&(sheet.contains(D::css(D::Base))||sheet.contains(D::css(D::Surface))),"A style sheet kept an unresolved palette name");
        check(D::qss("a:@TextSoft;b:@Text;c:@BorderStrong;d:@Border")==QString("a:%1;b:%2;c:%3;d:%4").arg(D::css(D::TextSoft),D::css(D::Text),D::css(D::BorderStrong),D::css(D::Border)),
              "Palette names are confused with their prefixes");

        QTemporaryDir temp;check(temp.isValid(),"No temporary directory");
        const social::Identity me{QString(64,'a'),"SYNTHETIC-DARK-ACCOUNT"};
        const social::Provenance source{me.genesis,"SYNTHETIC TEST FIXTURE",QDateTime::currentDateTimeUtc(),true};
        social::Services services;
        services.read=[&](social::ReadRequest request,social::Services::Reply reply){
            social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;
            s.source="SYNTHETIC TEST FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();
            if(request.section==social::Section::Chat){
                s.channel="global";s.channels=QVector<social::Channel>{{"global","Global",{}}};s.chatSend=social::SendAvailability{true,{}};
                for(int n=0;n<24;++n){social::Entry e;e.id=QString("dark-%1").arg(n);e.authorId=n%3?"author-b":"author-a";e.author=n%3?"Bo":"Ada";
                    e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-3600+n*120);e.bbcode=true;
                    e.body=QString("Synthetic [b]message[/b] %1 with enough words to wrap on a narrow list and [code]code[/code].").arg(n);s.entries.append(e);}
                s.participants=QVector<social::Participant>{{"author-a","Ada","",{}},{"author-b","Bo","",{}}};
            }else if(request.section==social::Section::Miners){
                for(int n=0;n<12;++n){social::Miner m;m.id=QString("op-%1").arg(n);m.name=QString("Miner %1").arg(n);
                    m.validatedSearchPositions={QString::number(1000-n*50),source};m.ticketsReported={QString("12"),source};m.ticketsValidated={QString("9"),source};
                    m.validatedAudits={QString("3"),source};m.lastActivityHeight={QString("100"),source};s.miners.append(m);}
                s.leaderboardPeriod=social::LeaderboardPeriod{QString(64,'c'),120,{},12,{}};
            }
            reply(s,{});
        };
        ui::SocialView view(temp.path()+"/drafts.json",services);view.resize(1366,900);view.show();view.setIdentity(me);
        for(int n=0;n<6;++n)QApplication::processEvents();
        auto* list=view.findChild<QListWidget*>("pgn-social-list-0");
        check(list&&list->count()==24,"Chat fixture did not load");
        dark(list,"The conversation");
        dark(view.findChild<QWidget*>("pgn-social-composer-0"),"The composer");
        auto* draft=view.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");
        draft->setPlainText("Typed text must be light ink on the dark composer");QApplication::processEvents();
        dark(draft,"The composer with text");
        {const auto image=draft->grab().toImage();int ink=0;for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x)if(image.pixelColor(x,y).lightness()>170)++ink;
         check(ink>60,"Typed text is not readable on the dark composer");}
        dark(view.findChild<QWidget*>("pgn-social-channels-pane"),"The channel rail");
        dark(view.findChild<QWidget*>("pgn-social-members-pane"),"The member rail");
        view.selectSection(social::Section::Miners);for(int n=0;n<6;++n)QApplication::processEvents();
        auto* table=view.findChild<QTableWidget*>("pgn-social-miners");
        check(table&&table->rowCount()==12,"Leaderboard fixture did not load");
        dark(table,"The leaderboard table");
        dark(table->horizontalHeader(),"The leaderboard header");
        dark(view.findChild<QWidget*>("pgn-social-ranking-toolbar"),"The leaderboard toolbar");
        table->selectRow(1);QApplication::processEvents();
        dark(table,"The leaderboard with a selected row");
        std::cout<<"social dark: "<<checks<<" checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
}
