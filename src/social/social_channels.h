#pragma once
#include "social/social_data.h"

namespace pgn::social {
// The channels every Horizon ships with. A channel is only a name signed
// inside each message: the network already carries any of them, so a new
// one needs no change outside this list. "global" is the first channel the
// network ever had; it keeps its id and is shown as "general".
// No "announcements" yet: until role keys exist anyone could write there.
inline const QVector<Channel>& shippedChannels(){
    static const QVector<Channel> list{
        {"global","general","Everything about the network"},
        {"mining","mining","Rigs, settings and results"},
        {"support","support","Questions and answers between miners"},
        {"testers","testers","Trying new versions before everyone else"},
        {"research","research","Prime gaps, numbers and ideas"},
        {"lounge","lounge","Everything else"},
        // What the chain tells, apart and last: the Golds no longer bury the records (Alex, 20 Dec 2026). The
        // records keep the id both shared until then, so what was written there stays.
        {"records-golds","merit-records","Merit records of the hour, day, week, month and of all time, told by the chain",0,"On the chain"},
        {"golds","golds","Every Gold found, told by the chain",0,"On the chain"},
    };
    return list;
}
inline bool shippedChannel(const QString& id){
    for(const auto& channel:shippedChannels())if(channel.id==id)return true;
    return false;
}
} // namespace pgn::social
