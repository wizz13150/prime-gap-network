// By hand only: asks real sites and prints what the preview of each link given would be, and every address
// contacted for it. Never run by the tests. Example: pgn-social-link-trial https://en.wikipedia.org/wiki/Prime_gap
#include "ui/social_link_network.h"
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <cstdio>
using namespace pgn;
int main(int argc,char** argv){
    QGuiApplication app(argc,argv);QNetworkAccessManager network;const auto ask=ui::linkNetwork(&network);int shown=0;
    for(int n=1;n<argc;++n){const QString link=QString::fromLocal8Bit(argv[n]);if(link.startsWith("--"))continue;
        ui::SocialLinkFetcher fetcher([&](QUrl url,qint64 most,std::function<void(ui::LinkAnswer)> done){
            ask(url,most,[url,done](ui::LinkAnswer answer){std::printf("   asked %s -> %d %s, %lld bytes%s%s\n",qPrintable(url.toString(QUrl::FullyEncoded).left(110)),answer.status,qPrintable(answer.type.left(30)),(long long)answer.body.size(),answer.cut?" (cut)":"",answer.location.isEmpty()?"":qPrintable(" -> "+answer.location.left(90)));done(answer);});});
        QEventLoop loop;bool answered=false;std::printf("%s\n",qPrintable(link));
        fetcher.fetch(link,[&](std::optional<social::LinkPreview> found){
            if(!found)std::printf("   no preview%s\n",ui::link_page::trusted(link)?"":" (the site is not listed: nothing was asked)");
            else{std::printf("   site: %s\n   title: %s\n   description: %s\n   picture: %lld bytes\n   message: %lld of 4000 characters\n",qPrintable(found->site),qPrintable(found->title),qPrintable(found->description),(long long)found->jpeg.size(),(long long)social::preview::encode(*found).size());
                if(!found->jpeg.isEmpty()&&argc>1&&QString(argv[argc-1]).startsWith("--pictures=")){QFile out(QString(argv[argc-1]).mid(11)+QString("/trial-%1.jpg").arg(++shown));if(out.open(QIODevice::WriteOnly))out.write(found->jpeg);}}
            answered=true;loop.quit();});
        if(!answered)loop.exec();std::fflush(stdout);}
    return 0;
}
