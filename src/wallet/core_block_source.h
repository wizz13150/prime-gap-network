#pragma once

// The node's own blocks as a science::ChainBlockSource, for the published-gap
// index. Full Node mode only: the network gateway serves no block contents.
//
//   auto index = science::PublishedGapIndex::create(genesis, wallet::coreBlockSource(core));
//   index->refresh(progress, [](science::PublishedGapSnapshot snapshot, QString error) { ... });

#include "science/published_gaps.h"
#include "wallet/core_runtime.h"

#include <QPointer>

namespace pgn::wallet {

inline science::ChainBlockSource coreBlockSource(CoreRuntime* core)
{
    const QPointer<CoreRuntime> runtime(core);
    const auto gone = QStringLiteral("The local Core is not running");
    science::ChainBlockSource source;
    source.tip = [runtime, gone](std::function<void(int, QString, QString)> reply) {
        if (!runtime) return reply(-1, {}, gone);
        runtime->readChainTip(std::move(reply));
    };
    source.hashAt = [runtime, gone](int height, std::function<void(QString, QString)> reply) {
        if (!runtime) return reply({}, gone);
        runtime->readBlockHash(height, std::move(reply));
    };
    source.blockAt = [runtime, gone](int height, std::function<void(science::ChainBlock, QString)> reply) {
        if (!runtime) return reply({}, gone);
        runtime->readCoinbase(height, [reply = std::move(reply)](QJsonObject value, QString error) {
            if (!error.isEmpty()) return reply({}, error);
            science::ChainBlock block;
            block.height = value.value("height").toInt(-1);
            block.hash = value.value("hash").toString();
            block.previous = value.value("previousblockhash").toString();
            block.coinbaseHex = value.value("coinbase_hex").toString();
            block.targetQ16 = value.value("merit_target_q16").toInt(-1);
            reply(block, {});
        });
    };
    return source;
}

// The same, for a Core found only at read time (it may start after the reader is made).
inline science::ChainBlockSource lazyCoreBlockSource(std::function<CoreRuntime*()> find)
{
    science::ChainBlockSource source;
    source.tip = [find](std::function<void(int, QString, QString)> reply) {
        coreBlockSource(find ? find() : nullptr).tip(std::move(reply));
    };
    source.hashAt = [find](int height, std::function<void(QString, QString)> reply) {
        coreBlockSource(find ? find() : nullptr).hashAt(height, std::move(reply));
    };
    source.blockAt = [find](int height, std::function<void(science::ChainBlock, QString)> reply) {
        coreBlockSource(find ? find() : nullptr).blockAt(height, std::move(reply));
    };
    return source;
}

}  // namespace pgn::wallet
