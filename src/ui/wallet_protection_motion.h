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
        material::ripple(p, QPointF(0, 4), 9, 21, color, motion_.moving() ? motion_.at() : 0, 2.2);
    }
private:
    Lock lock_ = Lock::None;
    bool known_{};
    motion::Motion motion_;
};

class WalletCopyPicture final : public QWidget {
public:
    enum class State { Ready, Writing, Checking, Saved, Failed };
    static constexpr int CopyMs = 900, ReadMs = 760, CheckMs = 460;
    WalletCopyPicture() : motion_(this)
    {
        setObjectName("pgn-wallet-backup-picture");
        setProperty("walletPlain", true);
        setFixedHeight(66);
        setAccessibleName("The wallet and its copy");
        // What came meanwhile is told next: the copy that is read again, then the check.
        motion_.onDone = [this] { if (shown_ != state_) { const auto next = state_; shown_ == State::Writing || shown_ == State::Checking ? turnTo(next) : void(); } };
    }
    // What has just happened. The lines pass once, whatever the time the copy takes; the check never comes before the answer.
    void tell(State state)
    {
        state_ = state;
        if ((state == State::Saved || state == State::Checking) && (shown_ == State::Writing || shown_ == State::Checking) && motion_.moving()) return; // after the lines
        turnTo(state);
    }
    State shown() const { return shown_; }
    motion::Motion& movement() { return motion_; }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal ms = motion_.at() * lasts(shown_), second = width() / 2. + 40, first = width() / 2. - 126;
        const qreal there = shown_ == State::Saved ? 1 : shown_ == State::Checking ? .75 + .25 * motion::part(ms, 0, 300) : shown_ == State::Writing ? .4 + .35 * motion::part(ms, 0, 300) : .4;
        const qreal checked = shown_ == State::Saved ? motion::part(ms, 0, 360) : 0;
        const auto folder = [&](qreal x, const QString& name, qreal seen, const QColor& edge) {
            p.save();
            p.setOpacity(seen);
            const QRectF front(x, 15, 86, 43);
            material::shadow(p, front, 6, 5, .8);
            p.setPen(QPen(motion::faded(edge, .7), 1.2));
            p.setBrush(QColor("#0b3038"));
            p.drawRoundedRect(QRectF(x, 8, 36, 16), 4, 4);
            material::plate(p, front, 6, edge, 1.3, ink::Mint, edge == ink::Line ? 0 : .5 * checked);
            QFont font("Segoe UI");
            font.setPixelSize(12);
            p.setFont(font);
            p.setPen(ink::Text);
            p.drawText(QRectF(x, 14, 86, 44), Qt::AlignCenter, name);
            p.restore();
        };
        folder(first, "wallet", 1, ink::Line);
        folder(second, "backup", there, motion::between(ink::Line, ink::Mint, checked));
        if (shown_ == State::Writing && motion_.moving()) {
            for (int i = 0; i < 4; ++i) { // the lines of the wallet, one after the other, each on its own arc
                const qreal q = motion_.at() * 1.45 - i * .15;
                if (q > 0 && q < 1) material::comet(p, [&](int back) { const qreal u = motion::soft(q - back * .02); return QPointF(motion::between(first + 90, second - 4, u), 30 + i * 5 - (15 - i * 3) * std::sin(M_PI * u)); }, ink::Mint, 2.4, std::min(1., 6 * std::min(q, 1 - q)));
            }
        }
        if (shown_ == State::Checking && motion_.moving()) { // Horizon reads the copy: a line of light goes down it, and what it has read stays lit
            const QRectF front(second + 1, 16, 84, 41);
            const qreal u = motion::soft(motion::part(ms, 60, ReadMs)), y = front.top() + front.height() * u, light = std::min(1., 5 * std::min(u, 1 - u));
            QLinearGradient read(0, y - 24, 0, y);
            read.setColorAt(0, motion::faded(ink::Mint, 0));
            read.setColorAt(1, motion::faded(ink::Mint, .32 * light));
            QPainterPath inside;
            inside.addRoundedRect(front, 5.5, 5.5);
            p.save();
            p.setClipPath(inside);
            p.fillRect(QRectF(front.left(), y - 24, front.width(), 24), read);
            p.fillRect(QRectF(front.left(), y - .8, front.width(), 1.6), motion::faded(QColor("#e4fff8"), .95 * light));
            p.restore();
            motion::drawGlow(p, QPointF(front.left(), y), 10, ink::Mint, .7 * light);
            motion::drawGlow(p, QPointF(front.right(), y), 10, ink::Mint, .7 * light);
        }
        if (checked > 0) material::gleam(p, QRectF(second, 15, 86, 43), 6, QColor("#c9ffee"), motion::part(ms, 60, CheckMs), .5);
        motion::drawCheck(p, QPointF(second + 102, 36), 1.2, checked, ink::Mint, 2.4);
    }
private:
    static int lasts(State state) { return state == State::Writing ? CopyMs : state == State::Checking ? ReadMs : state == State::Saved ? CheckMs : 0; }
    void turnTo(State state)
    {
        const int ms = lasts(state);
        shown_ = state;
        if (ms && !walletAmountsHidden()) motion_.play(ms, QEasingCurve::Linear); else motion_.finish();
        update();
    }
    State state_ = State::Ready, shown_ = State::Ready;
    motion::Motion motion_;
};
}
