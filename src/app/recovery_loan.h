#pragma once

#include "app/card_name.h"
#include "ui/recovery_state.h"

#include <QString>
#include <algorithm>
#include <functional>
#include <utility>

namespace pgn::app {

// The card a choice names; for "any card" one of this computer first, free if possible. Null: it is not there.
inline const ui::RecoveryDevice* recoveryCard(const ui::RecoveryState& state, const std::string& wanted)
{
    const auto rank = [](const auto& each) { return (each.elsewhere ? 2 : 0) + (each.idle ? 0 : 1); };
    const ui::RecoveryDevice* found = nullptr;
    for (const auto& each : state.devices) {
        if (!wanted.empty() ? QString::fromStdString(each.id).compare(QString::fromStdString(wanted), Qt::CaseInsensitive) != 0
                            : found && rank(*found) <= rank(each)) continue;
        found = &each;
    }
    return found;
}

inline QString recoveryCardName(const ui::RecoveryState& state, const QString& id)
{
    const auto* card = recoveryCard(state, id.toStdString());
    return card && !card->name.empty() ? shortCardName(QString::fromStdString(card->name)) : QStringLiteral("The card");
}

// Recovery on a card that mines (Robert and Alex, 31 Dec 2026: "busy" left a card that always mines without any way in).
// Start means now: mining stops at once, the card rebuilds, then it mines again by itself, however Recovery ended.
// Whoever starts or stops the card meanwhile ends the loan: nothing then restarts by itself (forget).
class RecoveryLoan final {
public:
    using Answer = std::function<void(bool done, const QString& reason)>;
    // Starts or stops a card: the door of the ON/OFF switch, with its refusals.
    std::function<void(const QString& card, bool on, Answer)> mine;
    std::function<void()> changed;
    // The card held, before its mining stops; empty once it is over. A restart of Horizon gives a held card back to mining.
    std::function<void(const QString& card)> held;

    // `launch` runs once the card is free. `mining` false: the person already switched it off, it is only waited for,
    // and it stays off afterwards. False when this card cannot be asked now.
    bool ask(const QString& card, bool mining, std::function<void()> launch)
    {
        if (card.isEmpty() || !mine || step_ != Step::None) return false;
        card_ = card;
        launch_ = std::move(launch);
        reason_.clear();
        step_ = Step::Stopping;
        waited_ = 0;
        giveBack_ = mining;
        if (mining) {
            if (held) held(card_);
            const auto turn = ++turn_;
            mine(card, false, [this, turn](bool done, const QString& reason) {
                if (turn != turn_ || done || step_ != Step::Stopping) return;
                end(reason);
            });
        }
        tell();
        return true;
    }

    // Changed one's mind, or Recovery is turned off: the card goes back to mining.
    void cancel()
    {
        if (step_ == Step::None) return;
        launch_ = {};
        if (!giveBack_) return end({});
        if (step_ != Step::Returning) { step_ = Step::Returning; waited_ = 0; }
        tell();
    }

    // Somebody started or stopped this card: their choice stands. A start asked while its miner is still ending
    // would be refused: it mines again as soon as it can.
    void forget(bool on = false)
    {
        if (step_ == Step::None) return;
        if (!on || step_ != Step::Stopping) return end({});
        if (!std::exchange(giveBack_, true) && held) held(card_);
        cancel();
    }
    void forgetReason() { reason_.clear(); }

    // Every second, with what Recovery says now.
    void look(const ui::RecoveryState& state)
    {
        if (step_ == Step::None) return;
        const auto* device = recoveryCard(state, card_.toStdString());
        const bool working = state.phase == ui::RecoveryPhase::Running || state.phase == ui::RecoveryPhase::Resumed;
        if (step_ == Step::Stopping) {
            if (device && device->idle) {
                step_ = Step::Launching;
                waited_ = 0;
                refused_ = state.refusedCommand;
                started_ = state.startedCommand;
                if (const auto launch = std::exchange(launch_, {})) launch();
                tell();
            } else if (++waited_ > StopSeconds) {
                cancel();
                reason_ = QStringLiteral("The card did not stop mining. Nothing was rebuilt.");
                tell();
            }
        } else if (step_ == Step::Launching) {
            if (working) step_ = Step::Rebuilding;
            else if ((!state.refusedCommand.empty() && state.refusedCommand != refused_) || state.startedCommand != started_ || ++waited_ > LaunchSeconds)
                step_ = Step::Returning, waited_ = 0; // refused, over between two readings, or nothing left to rebuild
        } else if (step_ == Step::Rebuilding && !working) {
            step_ = Step::Returning;
            waited_ = 0;
        }
        if (step_ != Step::Returning) return;
        if (!giveBack_) return end({});
        if (asking_) return; // accepted: it waits for its first ticket
        if (++waited_ > ReturnSeconds) return end(QStringLiteral("Mining did not start again. Press Start on the card."));
        // Asked again each second: a card that changes answers "Try again in a moment".
        asking_ = true;
        const auto turn = ++turn_;
        mine(card_, true, [this, turn](bool done, const QString&) {
            if (turn != turn_) return;
            asking_ = false;
            if (done && step_ == Step::Returning) end({});
        });
    }

    bool stopping() const { return step_ == Step::Stopping; }
    bool holds() const { return step_ != Step::None; }
    bool works() const { return holds() && step_ != Step::Returning; } // for Recovery still, not mining again yet
    QString card() const { return card_; }
    QString reason() const { return reason_; } // why the last request did not go through; empty when it did

private:
    enum class Step { None, Stopping, Launching, Rebuilding, Returning };
    static constexpr int StopSeconds = 60;
    static constexpr int LaunchSeconds = 120; // the service answers between two comparisons with the chain
    static constexpr int ReturnSeconds = 120;

    void end(const QString& reason)
    {
        ++turn_;
        step_ = Step::None;
        card_.clear();
        launch_ = {};
        asking_ = false;
        if (!reason.isEmpty()) reason_ = reason; // it stays until the next request
        if (std::exchange(giveBack_, false) && held) held({});
        tell();
    }
    void tell() { if (changed) changed(); }

    Step step_{Step::None};
    QString card_, reason_;
    std::string refused_, started_; // what the service had refused and started before this start
    std::function<void()> launch_;
    unsigned turn_{};
    int waited_{};
    bool asking_{}, giveBack_{};
};

}
