#pragma once
#include "social/social_data.h"

namespace pgn::social {
// The channels every Horizon ships with. A channel is only a name signed
// inside each message: the network already carries any of them, so a new
// one needs no change outside this list. "global" is the first channel the
// network ever had; it keeps its id and is shown as "general".
inline const QVector<Channel>& shippedChannels(){
    static const QVector<Channel> list{
        {"global","general","Everything about the network"},
        {"mining","mining","Rigs, settings and results"},
        {"help","help","Questions and answers between miners"},
        {"dev","dev","Building and testing PGN"},
    };
    return list;
}
inline bool shippedChannel(const QString& id){
    for(const auto& channel:shippedChannels())if(channel.id==id)return true;
    return false;
}
} // namespace pgn::social
