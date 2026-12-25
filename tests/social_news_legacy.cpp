#include "social_news_relay_fixture.h"

int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    pgn::test::newsfixture::Relay relay;
    const auto stamp=QDateTime::currentMSecsSinceEpoch()-12000;
    const auto data=pgn::social::canonical({{"v",1},{"action",0},{"id",QString(64,'e')},{"author",pgn::test::newsfixture::actor('1')},{"prev",""},
        {"revision",1},{"mandate",0},{"text","News fixture"},{"link","page"},{"target","Chat"},
        {"start",stamp},{"end",stamp+604800000}});
    pgn::test::newsfixture::legacyChat(relay,relay.packet(pgn::test::newsfixture::actor('1'),"sys/news-1",data,stamp));
}
