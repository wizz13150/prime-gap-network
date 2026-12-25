#pragma once

#include "ui/peer_map_widget.h"

namespace gallery::peer_fixture {

inline constexpr qint64 T0=1766580000;
inline QJsonObject peer(qint64 id,bool inbound,bool light,double ping,qint64 since,qint64 work,qint64 blocks,qint64 height)
{
 return {{"id",id},{"addr","192.0.2.5:48933"},{"subver",light?"/PGN Light Miner:1/":"/PGN-Core:2026.11.23.34/"},{"inbound",inbound},{"conntime",T0-since},{"pingtime",ping},
  {"synced_blocks",light?-1:height},{"last_block",T0-900},{"bytesrecv",work+blocks+6000},{"bytessent",work+blocks+4000},
  {"bytesrecv_per_msg",QJsonObject{{"*other*",work},{"block",blocks},{"ping",600},{"tx",5400}}},{"bytessent_per_msg",QJsonObject{{"pgnwork",work},{"cmpctblock",blocks},{"inv",3400},{"pong",600}}}};
}
inline void more(QJsonObject& p,bool received,const char* message,qint64 bytes)
{
 const QString total=received?"bytesrecv":"bytessent",kinds=total+"_per_msg";auto counts=p[kinds].toObject();
 counts[message]=counts[message].toInteger()+bytes;p[kinds]=counts;p[total]=p[total].toInteger()+bytes;
}

inline QJsonArray startingRows()
{
 return {peer(4,true,true,.042,30000,900000,0,976),peer(9,true,false,.12,11520,400000,380000,976),peer(12,true,true,.018,9000,70000,0,976),
  peer(1,false,false,.023,90000,3000000,2000000,976),peer(2,false,false,.096,70000,500000,700000,976),peer(7,false,false,.24,43000,0,900000,970)};
}

inline std::vector<pgn::ui::PeerFacts> facts(const QJsonArray& rows)
{
    const QSet<qint64> work{1, 2, 9};
    std::vector<pgn::ui::PeerFacts> result;
    result.reserve(rows.size());
    for (const auto& row : rows) result.push_back(pgn::ui::peerFacts(row.toObject(), &work));
    return result;
}

inline void editPeer(QJsonArray& rows, int at, auto edit)
{
    auto peer = rows[at].toObject();
    edit(peer);
    rows[at] = peer;
}

inline void packetBurst(QJsonArray& rows)
{
 editPeer(rows, 0,[](auto& p){more(p,true,"*other*",18000);});
 for(int i:{1,3,4}) editPeer(rows, i,[](auto& p){more(p,false,"pgnwork",17000);});
 editPeer(rows, 2,[](auto& p){more(p,true,"pong",64);more(p,false,"ping",64);});
 editPeer(rows, 3,[](auto& p){more(p,true,"*other*",458000);}); editPeer(rows, 5,[](auto& p){more(p,false,"headers",310);});
}

}  // namespace gallery::peer_fixture
