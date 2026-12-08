#pragma once
#include "app/horizon_home.h"
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>
namespace pgn::update {
// Short directory locators keep Windows runtime/library paths usable. The
// complete network/root/manifest digests remain verified in their receipts.
inline QString updateStateDirectory(const QString& genesis){
 if(!QRegularExpression("^[0-9a-f]{64}$").match(genesis).hasMatch())return {};
 // Task 82: installed versions live in the Horizon home (horizon_home.h).
 const auto base=pgn::app::horizonStateRoot();
 return base.isEmpty()?QString{}:base+"/updates/"+genesis.left(20);
}
}
