#pragma once
// Two pictures of what protects a wallet: the padlock beside "Locked" and "Unlocked", which moves when the wallet has
// answered and not at the click; and the copy of a backup, with its check when Horizon has read the copy again.
#include "ui/wallet_motion.h"
#include <QLabel>

namespace pgn::ui {
class WalletLockChip final : public QLabel {
public:
    enum class Lock { None, Closed, Open };
    static constexpr int OpenMs = 420, CloseMs = 380;
    WalletLockChip() : motion_(this) {}
    // As the wallet has just said it. The first time is no event.
    void tell(Lock lock)
    {
        const auto before = std::exchange(lock_, lock);
        if (before == lock && known_) return;
        setIndent(lock == Lock::None ? -1 : 18); // the room of the padlock
        if (known_ && before != Lock::None && lock != Lock::None && !walletAmountsHidden()) motion_.play(lock == Lock::Open ? OpenMs : CloseMs, motion::enter());
        else motion_.finish();
        known_ = true;
        update();
    }
    void forget() { known_ = false; motion_.finish(); }
    motion::Motion& movement() { return motion_; }
protected:
    void paintEvent(QPaintEvent* event) override
    {
        QLabel::paintEvent(event);
        if (lock_ == Lock::None) return;
        const qreal open = lock_ == Lock::Open ? motion_.at() : 1 - motion_.at();
        const QColor color = motion::between(ink::Second, ink::Amber, open); // the colours of the two words
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(15.5, height() / 2. + 1.2);
        p.scale(.58, .58);
        p.setPen(QPen(color, 1.9));
        p.setBrush(motion::faded(color, .2));
        p.drawRoundedRect(QRectF(-8, -1, 16, 12), 2.6, 2.6);
        p.save();
        p.translate(4.6, -1);
        p.rotate(35.5 * open);
        p.translate(-4.6, 1 - 2.4 * open);
        QPainterPath shackle(QPointF(-4.6, -1));
        shackle.lineTo(-4.6, -4);
        shackle.arcTo(QRectF(-4.6, -8.6, 9.2, 9.2), 180, -180);
        shackle.lineTo(4.6, -1);
        p.setBrush(Qt::NoBrush);
        p.drawPath(shackle);
        p.restore();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(0, 5), 1.7, 1.7);
    }
private:
    Lock lock_ = Lock::None;
    bool known_{};
    motion::Motion motion_;
};

class WalletCopyPicture final : public QWidget {
public:
    enum class State { Ready, Writing, Saved, Failed };
    static constexpr int CopyMs = 900, CheckMs = 460;
    WalletCopyPicture() : motion_(this)
    {
        setObjectName("pgn-wallet-backup-picture");
        setProperty("walletPlain", true);
        setFixedHeight(66);
        setAccessibleName("The wallet and its copy");
        motion_.onDone = [this] { if (shown_ == State::Writing && state_ == State::Saved) turnTo(State::Saved, CheckMs); };
    }
    // What has just happened. The lines pass once, whatever the time the copy takes; the check never comes before the answer.
    void tell(State state)
    {
        state_ = state;
        if (state == State::Saved && shown_ == State::Writing && motion_.moving()) return; // after the lines
        turnTo(state, state == State::Writing ? CopyMs : state == State::Saved ? CheckMs : 0);
    }
    State shown() const { return shown_; }
    motion::Motion& movement() { return motion_; }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal ms = motion_.at() * (shown_ == State::Writing ? CopyMs : CheckMs), second = width() / 2. + 40, first = width() / 2. - 126;
        const qreal there = shown_ == State::Saved ? 1 : shown_ == State::Writing ? .4 + .35 * motion::part(ms, 0, 300) : .4;
        const auto folder = [&](qreal x, const QString& name, qreal seen, const QColor& edge) {
            p.save();
            p.setOpacity(seen);
            p.setPen(QPen(edge, 1.3));
            p.setBrush(ink::Raised);
            p.drawRoundedRect(QRectF(x, 8, 34, 14), 4, 4);
            p.drawRoundedRect(QRectF(x, 14, 86, 44), 6, 6);
            QFont font("Segoe UI");
            font.setPixelSize(12);
            p.setFont(font);
            p.setPen(ink::Text);
            p.drawText(QRectF(x, 14, 86, 44), Qt::AlignCenter, name);
            p.restore();
        };
        const qreal checked = shown_ == State::Saved ? motion::part(ms, 0, 360) : 0;
        folder(first, "wallet", 1, ink::Line);
        folder(second, "backup", there, motion::between(ink::Line, ink::Mint, checked));
        if (shown_ == State::Writing && motion_.moving()) {
            p.setPen(Qt::NoPen);
            p.setBrush(ink::Mint);
            for (int i = 0; i < 3; ++i) {
                const qreal q = motion_.at() * 1.4 - i * .2;
                if (q > 0 && q < 1) p.drawRoundedRect(QRectF(motion::between(first + 88, second - 16, motion::soft(q)), 28 + i * 6, 14, 3), 1.5, 1.5);
            }
        }
        motion::drawCheck(p, QPointF(second + 102, 36), 1.2, checked, ink::Mint, 2.4);
    }
private:
    void turnTo(State state, int ms)
    {
        shown_ = state;
        if (ms && !walletAmountsHidden()) motion_.play(ms, QEasingCurve::Linear); else motion_.finish();
        update();
    }
    State state_ = State::Ready, shown_ = State::Ready;
    motion::Motion motion_;
};
}
