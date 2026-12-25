// F25. Exercise the leaderboard decoder and the actual offscreen chat card.
#include "social/social_chain_cards.h"
#include "social/social_leaderboard.h"
#include "ui/social_chat_list.h"
#include <QApplication>
#include <QImage>
#include <iostream>
#include <stdexcept>

using namespace pgn;
static social::Snapshot ranking(bool newcomer) {
    const social::ReadRequest request{social::Section::Miners,{QString(64,'a'),"0014"+QString(40,'1')}};
    QJsonArray rows;
    if(newcomer)rows.append(QJsonObject{{"operator_id",QString(64,'c')},{"display_name","Test"},
        {"tickets_reported","1"},{"tickets_validated","1"},{"audits_finalized_valid","0"},
        {"validated_search_positions","1200"},{"last_activity_height",100}});
    const QJsonObject page{{"schema","PGN_LEADERBOARD_V1"},{"genesis",request.identity.genesis},
        {"sort","validated_search_positions_desc_then_operator_id_asc"},{"profile_revision",QString(64,'d')},
        {"bestblockhash",QString(64,newcomer?'2':'1')},{"height",newcomer?101:99},
        {"offset",0},{"next_offset",int(rows.size())},{"total",int(rows.size())},{"more",false},{"rows",rows}};
    social::Snapshot snapshot;
    auto error=social::decodeLeaderboard(request,page,snapshot,true);
    if(error.isEmpty())error=social::validate(snapshot,request);
    if(!error.isEmpty())throw std::runtime_error(error.toStdString());
    return snapshot;
}

static void observeTime(const char* label, qint64 local, bool timestamp) {
    using namespace pgn::social;
    ChainCards display;
    Snapshot before, after;
    before.window=after.window=Window::AllTime;
    before.leaderboardPeriod=LeaderboardPeriod{QString(64,'a'),90,{},0};
    after.leaderboardPeriod=LeaderboardPeriod{QString(64,'b'),91,{},1};
    Miner miner;
    miner.id="one-public-miner";
    miner.name="Test";
    if(timestamp)miner.lastActivity.value=QDateTime::fromSecsSinceEpoch(1000,QTimeZone::utc());
    after.miners.push_back(miner);
    if(!display.observe(&before,after,QDateTime::fromSecsSinceEpoch(local,QTimeZone::utc())) ||
            display.cards().size()!=1)throw std::logic_error("missing new miner card");
    const auto& c=display.cards()[0];
    if(c.kind!=ChainCard::Kind::NewMiner || c.minerId!=miner.id)throw std::logic_error("wrong card");
    const QString text=c.title+" "+c.text;
    const bool localLabel=text.contains("local",Qt::CaseInsensitive)||text.contains("seen here",Qt::CaseInsensitive)
                         ||text.contains("this device",Qt::CaseInsensitive)||text.contains("this client",Qt::CaseInsensitive);
    std::cout<<label<<" "<<(c.time.isValid()?c.time.toSecsSinceEpoch():-1)<<" "<<localLabel<<"\n";
}

struct ChatCardSnapshot { QImage pixels;QString accessible; };
int main(int argc,char** argv){
    QApplication app(argc,argv);
    observeTime("observed2030", 20 * 3600 + 30 * 60, false);
    observeTime("observed2100", 21 * 3600, false);
    observeTime("chainDated", 21 * 3600, true);
    ui::SocialChatList chat;
    auto* painter=new ui::SocialMessageDelegate(&chat);
    chat.setMessageDelegate(painter);
    const auto zone=QTimeZone::utc();
    const auto before=ranking(false),after=ranking(true);
    const auto show=[&](QTime observed,bool height=true,QTime dated=QTime{}){
        const QDateTime now(QDate(2026,12,14),observed,zone);
        auto snapshot=after;
        auto& miner=snapshot.miners[0];
        if(!height)miner.lastActivityHeight={};
        if(dated.isValid())miner.lastActivity.value=QDateTime(now.date(),dated,zone);
        social::ChainCards cards;
        if(!cards.observe(&before,snapshot,now)||cards.cards().size()!=1)throw std::runtime_error("missing new miner");
        social::TimelineInput input;input.zone=zone;input.cards=cards.cards();
        const auto rows=social::timeline(input);
        if(rows.size()!=1||rows[0].time!=(dated.isValid()?*miner.lastActivity.value:now))
            throw std::runtime_error("card misplaced in the conversation");
        chat.setRows(rows);
        const auto actual=painter->row(chat.model()->index(0,0));
        QImage image(620,ui::SocialMessageMetrics::CardHeight,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter paint(&image);
        painter->paintCard(&paint,image.rect(),actual,false,now,zone);
        paint.end();
        return ChatCardSnapshot{image,chat.item(0)->text()};
    };
    const auto a=show(QTime(20,30)),b=show(QTime(21,0));
    const auto absent=show(QTime(21,0),false);
    const auto first=show(QTime(21,0),true,QTime(13,10)),second=show(QTime(21,0),true,QTime(13,20));
    std::cout<<"block "<<(a.pixels==b.pixels)<<" "<<(a.accessible==b.accessible)<<" "
             <<a.accessible.contains("Last activity · block 100")<<" "<<!a.accessible.contains("first work")<<"\n";
    std::cout<<"missing "<<(b.pixels!=absent.pixels)<<" "<<absent.accessible.contains("Time unavailable")<<"\n";
    std::cout<<"dated "<<(first.pixels!=second.pixels)<<" "
             <<first.accessible.contains("Last activity · 2026-12-14 13:10 UTC")<<" "
             <<second.accessible.contains("Last activity · 2026-12-14 13:20 UTC")<<"\n";
}
