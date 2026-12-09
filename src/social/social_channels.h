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
        {"records-golds","records-golds","Golds found and merit records, told by the chain"},
        {"support","support","Questions and answers between miners"},
        {"testers","testers","Trying new versions before everyone else"},
        {"research","research","Prime gaps, numbers and ideas"},
        {"lounge","lounge","Everything else"},
    };
    return list;
}
inline bool shippedChannel(const QString& id){
    for(const auto& channel:shippedChannels())if(channel.id==id)return true;
    return false;
}
} // namespace pgn::social
