#pragma once

#include "social/social_data.h"
#include <QHash>

namespace pgn::social {
using LeaderboardNamesReply=std::function<void(QHash<QString,QString>,QString)>;
using LeaderboardNameReader=std::function<void(LeaderboardPeriod,QStringList,LeaderboardNamesReply)>;
}
