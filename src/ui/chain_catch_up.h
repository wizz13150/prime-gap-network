#pragma once
#include <QtGlobal>

namespace pgn::ui {
// Is this computer still reading the chain? The node takes it part by part, and between two parts it says that it has
// everything it was told of: on 24 Dec 2026 it said so at block 961, and 33 more came in the next 36 seconds. Blocks are
// found minutes apart: several of them within seconds are read, not found. The word "up to date" waits for the end of that run.
class ChainCatchUp {
public:
    static constexpr int Run = 3;              // blocks that arrived one after the other
    static constexpr qint64 QuietMs = 15000;   // without a new block, the run is over
    static constexpr qint64 OldQuietMs = 60000; // the same when the last block is over an hour old: more is likely to come

    // height: the last block this node verified; blockTime: its hour in seconds, 0 when unknown.
    bool observe(qint64 height, qint64 blockTime, qint64 nowMs, qint64 nowSeconds)
    {
        if (height < 0) return reading_;
        if (last_ < 0 || height < last_) {
            last_ = from_ = height;
            moved_ = nowMs;
        } else if (height > last_) {
            if (nowMs - moved_ > quiet_) from_ = last_;
            last_ = height;
            moved_ = nowMs;
        }
        quiet_ = blockTime > 0 && nowSeconds - blockTime > 3600 ? OldQuietMs : QuietMs;
        return reading_ = last_ - from_ >= Run && nowMs - moved_ <= quiet_;
    }
    bool reading() const { return reading_; }

private:
    qint64 last_{-1}, from_{-1}, moved_{}, quiet_{QuietMs};
    bool reading_{};
};
} // namespace pgn::ui
