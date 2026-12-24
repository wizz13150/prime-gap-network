#pragma once
// The gestures the Wallet pages share, drawn with ui/motion.h: a contour that closes, a check, words that take the
// place of others, figures that roll. Nothing here decides anything: each one is told a fact, and shows it.
#include "ui/motion.h"
#include <QLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <cmath>
#include <new>
#include <numbers>

namespace pgn::ui {
// Somebody looks over the shoulder: one press covers every sum of the wallet, and the choice stays until it is undone.
// What the user types or reviews in Send stays in clear: nobody can approve a sum that is not seen.
// Nothing of a covered wallet moves either: a movement would tell that a sum has changed.
inline bool& walletAmountsHidden()
{
    static bool hidden = QSettings().value("wallet/hide_amounts", false).toBool();
    return hidden;
}
namespace ink {
inline const QColor Mint("#69efc5"), Amber("#ffad4a"), Leaving("#7fd0ff"), Text("#e8fffb"), Second("#9fc4c4"), Raised("#0a2830"), Line("#256573"), Dark("#04161b"), Gold("#ffd46b");
}
inline QColor withAlpha(QColor color, qreal alpha) { color.setAlphaF(float(std::clamp(alpha, 0., 1.))); return color; }
inline qreal softly(qreal x) { x = std::clamp(x, 0., 1.); return x * x * (3 - 2 * x); }
// A part of the line around a rounded rectangle, from the middle of its top, clockwise: 0 nothing, 1 closed.
inline void drawContour(QPainter& p, const QRectF& r, qreal radius, qreal from, qreal to, const QColor& color, qreal width = 2)
{
    if (to <= from) return;
    QPainterPath path(QPointF(r.center().x(), r.top()));
    path.arcTo(QRectF(r.right() - 2 * radius, r.top(), 2 * radius, 2 * radius), 90, -90);
    path.arcTo(QRectF(r.right() - 2 * radius, r.bottom() - 2 * radius, 2 * radius, 2 * radius), 0, -90);
    path.arcTo(QRectF(r.left(), r.bottom() - 2 * radius, 2 * radius, 2 * radius), 270, -90);
    path.arcTo(QRectF(r.left(), r.top(), 2 * radius, 2 * radius), 180, -90);
    path.closeSubpath();
    QPen pen(color, width, Qt::SolidLine, to - from >= 1 ? Qt::FlatCap : Qt::RoundCap);
    if (to - from < 1) {
        const qreal whole = path.length() / width;
        pen.setDashPattern({whole * (to - from), whole * 2});
        pen.setDashOffset(-whole * from);
    }
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}
// The check, drawn as a hand does it: 0 nothing, 1 whole.
inline void drawCheck(QPainter& p, QPointF at, qreal size, qreal done, const QColor& color, qreal width = 1.8)
{
    if (done <= 0) return;
    const QPointF a = at + QPointF(-4.4, .2) * size, b = at + QPointF(-1.4, 3.4) * size, c = at + QPointF(4.8, -3.6) * size;
    QPainterPath path(a);
    path.lineTo(a + (b - a) * motion::part(done, 0, .36));
    if (done > .36) path.lineTo(b + (c - b) * motion::part(done, .36, 1));
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}
// Words that take the place of others: the former go up, the new ones come from below.
inline void drawSwap(QPainter& p, const QRectF& r, const QString& before, const QString& now, qreal done, const QColor& beforeInk, const QColor& nowInk)
{
    const qreal step = p.fontMetrics().height() * .75;
    if (done < 1) { p.setPen(withAlpha(beforeInk, 1 - done * 1.6)); p.drawText(r.translated(0, -step * done), Qt::AlignCenter, before); }
    if (done > 0) { p.setPen(withAlpha(nowInk, done >= 1 ? 1 : done * 1.6 - .6)); p.drawText(r.translated(0, step * (1 - done)), Qt::AlignCenter, now); }
}

// The button that sends tells what becomes of the payment, where the eyes already are (8A): its contour is drawn while
// the wallet signs and closes when it has signed; it says "Payment sent" when the node has taken it. Each step stays a
// third of a second at least, so that it can be read; it is never ahead of the fact, and the words of the page, the form
// and the button itself do not wait for it. A refusal stops it where it is.
class WalletSendButton final : public QPushButton {
public:
    enum class Fact { None, Signing, Sending, Sent, Refused, Unknown };
    explicit WalletSendButton(const QString& text) : QPushButton(text), motion_(this)
    {
        motion_.onStep = [this] { if (behind() && motion_.moving() && motion_.at() < 1 && elapsed() >= Least) next(); update(); };
        motion_.onDone = [this] { if (behind()) next(); else if (step_ == Step::Refused || step_ == Step::Unknown) rest(); };
    }
    // A picture must never stop a payment: without memory for it, there is none.
    void tell(Fact fact) noexcept
    {
        if (fact == fact_) return;
        try {
            const auto was = std::exchange(fact_, fact);
            if (fact == Fact::None) return step_ == Step::Refused || step_ == Step::Unknown ? void() : rest(); // a refusal ends by itself
            if (fact == Fact::Refused || fact == Fact::Unknown) {
                if (was != Fact::Signing && was != Fact::Sending) return rest();
                reached_ = contour();
                return play(fact == Fact::Refused ? Step::Refused : Step::Unknown);
            }
            if (step_ == Step::None || step_ == Step::Refused || step_ == Step::Unknown) {
                step_ = Step::None;
                unsigned_ = fact != Fact::Signing; // the Mining wallet signs and sends in one answer: nothing to draw for its signature
                return play(fact == Fact::Signing ? Step::Signing : fact == Fact::Sending ? Step::Sending : Step::Sent);
            }
            if (!motion_.moving() && behind()) next();
        } catch (const std::bad_alloc&) { step_ = Step::None; }
    }
    void forget() { fact_ = Fact::None; rest(); } // another wallet is on screen
    QString shown() const { return step_ == Step::None ? text() : words(step_); } // what is painted now
    motion::Motion& movement() { return motion_; }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (step_ == Step::None || (step_ == Step::Sent && isEnabled())) return QPushButton::paintEvent(event);
        const bool stopped = step_ == Step::Refused || step_ == Step::Unknown;
        if (stopped) QPushButton::paintEvent(event); // the button is ready again under the word, and answers a click
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal ms = elapsed();
        if (stopped) p.setOpacity(1 - motion::part(ms, StoppedMs - 260, StoppedMs));
        const QRectF r = QRectF(rect()).adjusted(1.2, 1.2, -1.2, -1.2);
        const qreal turn = before_ == Step::None ? motion::standard().valueForProgress(motion::part(ms, 0, 220)) : 1, sent = step_ == Step::Sent ? motion::standard().valueForProgress(motion::part(ms, 0, 320)) : 0;
        p.setPen(QPen(motion::between(motion::between(ink::Mint, ink::Line, turn), ink::Mint, sent), 1.2));
        p.setBrush(motion::between(motion::between(ink::Mint, ink::Raised, turn), QColor("#0c3a34"), sent));
        p.drawRoundedRect(r, 8, 8);
        const QColor line = stopped ? ink::Amber : withAlpha(ink::Mint, 1 - sent);
        drawContour(p, r, 8, 0, contour(), line, 2.4);
        QPainterPath inside;
        inside.addRoundedRect(r, 8, 8);
        p.setClipPath(inside);
        if (step_ == Step::Sending && motion_.moving()) { // one light goes with the payment, and only one
            const qreal x = r.left() + r.width() * (ms / SendingMs * 1.6 - .6);
            QLinearGradient light(x, 0, x + r.width() * .6, 0);
            light.setColorAt(0, withAlpha(ink::Leaving, 0));
            light.setColorAt(1, withAlpha(ink::Leaving, .4));
            p.fillRect(QRectF(x, r.top(), r.width() * .6, r.height()), light);
        }
        const qreal change = motion::standard().valueForProgress(motion::part(ms, 0, step_ == Step::Sent ? 320 : 240));
        drawSwap(p, r.translated(9 * sent, 0), words(before_), words(step_), change, before_ == Step::None ? motion::between(ink::Dark, ink::Text, turn) : ink::Text,
                 stopped ? ink::Amber : step_ == Step::Sent ? ink::Mint : ink::Text);
        if (step_ == Step::Sent) drawCheck(p, QPointF(r.center().x() - p.fontMetrics().horizontalAdvance(words(step_)) / 2. - 8, r.center().y()), 1, motion::part(ms, 130, 490), ink::Mint, 2);
    }
    bool event(QEvent* event) override
    {
        // The hand is on it: it is the button again at once.
        if ((step_ == Step::Refused || step_ == Step::Unknown) && isEnabled() && (event->type() == QEvent::HoverEnter || event->type() == QEvent::MouseButtonPress)) rest();
        return QPushButton::event(event);
    }

private:
    enum class Step { None, Signing, Signed, Sending, Sent, Refused, Unknown };
    static constexpr int Least = 333, SigningMs = 1300, SendingMs = 1050, SentMs = 520, StoppedMs = 1500;
    static QString words(Step step)
    {
        static const char* const all[]{"Review payment…", "Signing…", "Signing…", "Sending…", "Payment sent", "Not sent", "No answer yet"};
        return QString::fromUtf8(all[int(step)]);
    }
    int length() const { return step_ == Step::Signing ? SigningMs : step_ == Step::Signed ? 160 + int(340 * (1 - reached_)) : step_ == Step::Sending ? SendingMs : step_ == Step::Sent ? SentMs : StoppedMs; }
    qreal elapsed() const { return motion_.at() * length(); }
    // Four fifths at most while it is being signed: the last part is drawn by the answer.
    qreal contour() const
    {
        switch (step_) {
        case Step::Signing: return .8 * softly(motion::part(elapsed(), 120, SigningMs));
        case Step::Signed: return motion::between(reached_, 1, motion_.at());
        case Step::Sending: case Step::Sent: return unsigned_ ? 0 : 1;
        case Step::Refused: case Step::Unknown: return reached_;
        default: return 0;
        }
    }
    bool behind() const { return (step_ == Step::Signing && fact_ != Fact::Signing) || step_ == Step::Signed || (step_ == Step::Sending && fact_ == Fact::Sent); }
    void next()
    {
        if (step_ == Step::Signing) { reached_ = contour(); return play(Step::Signed); }
        play(step_ == Step::Signed ? Step::Sending : Step::Sent);
    }
    void play(Step step)
    {
        before_ = std::exchange(step_, step);
        if (step == Step::Signed) before_ = Step::Signing;
        motion_.play(length(), QEasingCurve::Linear);
        update();
    }
    void rest() { step_ = before_ = Step::None; motion_.finish(); update(); }
    Fact fact_{Fact::None};
    Step step_{Step::None}, before_{Step::None};
    bool unsigned_{};
    qreal reached_{};
    motion::Motion motion_;
};
// The three seconds before a payment can be sent, drawn around the button at their real pace.
class WalletCountdownButton final : public QPushButton {
public:
    explicit WalletCountdownButton(int milliseconds) : ms_(milliseconds), motion_(this) {}
    motion::Motion& movement() { return motion_; }
protected:
    void showEvent(QShowEvent* event) override { QPushButton::showEvent(event); if (!isEnabled()) motion_.play(ms_, QEasingCurve::Linear); }
    void paintEvent(QPaintEvent* event) override
    {
        QPushButton::paintEvent(event);
        if (!motion_.moving() || isEnabled()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        drawContour(p, QRectF(rect()).adjusted(1.2, 1.2, -1.2, -1.2), 8, 0, motion_.at(), ink::Mint, 2);
    }
private:
    const int ms_;
    motion::Motion motion_;
};

// A widget whose picture changes: the picture before and the one after are kept as they were drawn, and the gesture
// goes from one to the other. When it is over the widget draws itself, as it always did.
class WalletGesture final : public QObject {
public:
    using Draw = std::function<void(QPainter&, const QPixmap& before, const QPixmap& after, qreal at)>;
    WalletGesture(QWidget* on, Draw draw) : QObject(on), on_(on), draw_(std::move(draw)), motion_(on)
    {
        on->installEventFilter(this);
        motion_.onDone = [this] { before_ = after_ = {}; };
    }
    // `apply` changes the widget; it is done at once, moving or not.
    template <class Apply> void change(Apply&& apply, int ms, const QEasingCurve& curve = QEasingCurve::Linear)
    {
        motion_.finish();
        const bool moves = !walletAmountsHidden() && motion::Motion::possible(on_);
        if (moves) before_ = shot();
        apply();
        if (!moves) return;
        if (auto* parent = on_->parentWidget(); parent && parent->layout()) parent->layout()->activate();
        after_ = shot();
        motion_.play(ms, curve);
        on_->update();
    }
    motion::Motion& movement() { return motion_; }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != on_ || drawing_ || !motion_.moving()) return false;
        if (event->type() == QEvent::Resize) after_ = shot();
        if (event->type() != QEvent::Paint) return false;
        QPainter p(on_);
        p.setRenderHint(QPainter::Antialiasing);
        draw_(p, before_, after_, motion_.at());
        return true;
    }
private:
    QPixmap shot()
    {
        const auto scale = on_->devicePixelRatioF();
        QPixmap image((QSizeF(on_->size()) * scale).toSize());
        image.setDevicePixelRatio(scale);
        image.fill(Qt::transparent);
        drawing_ = true;
        on_->render(&image, {}, {}, QWidget::DrawChildren);
        drawing_ = false;
        return image;
    }
    QWidget* on_;
    Draw draw_;
    QPixmap before_, after_;
    bool drawing_{};
    motion::Motion motion_;
};
// Columns of a line of figures: where each character stands, so that only those that change roll.
struct WalletColumn { QString character; qreal x{}, width{}; };
inline void drawRoll(QPainter& p, const QPixmap& before, const QPixmap& after, const QList<WalletColumn>& from, const QList<WalletColumn>& to, qreal at, const QRectF& area)
{
    const auto piece = [&](const QPixmap& image, qreal x, qreal width, qreal dy, qreal opacity) {
        const qreal scale = image.devicePixelRatio();
        const QRectF slot(x, area.top(), width, area.height());
        p.setOpacity(std::clamp(opacity, 0., 1.));
        p.drawPixmap(slot.translated(0, dy), image, QRectF(slot.topLeft() * scale, slot.size() * scale));
    };
    const qreal wide = area.right();
    // Another number of figures: they do not stand one above the other any more, the whole line turns.
    bool same = from.size() == to.size() && !from.isEmpty();
    for (qsizetype i = 0; same && i < to.size(); ++i) same = std::abs(from[i].x - to[i].x) < 1;
    p.save();
    p.setClipRect(area);
    if (!same) {
        const qreal u = softly(at);
        piece(before, 0, wide, -area.height() * u, 1 - u);
        piece(after, 0, wide, area.height() * (1 - u), u);
        p.restore();
        return;
    }
    piece(after, 0, to.first().x, 0, 1);
    for (qsizetype i = 0; i < to.size(); ++i) {
        // The last figure first, as a counter does.
        const qreal late = to.size() > 1 ? .35 * qreal(to.size() - 1 - i) / qreal(to.size() - 1) : 0;
        const qreal u = from[i].character == to[i].character ? 1 : softly((at - late) / .65);
        const qreal width = i + 1 < to.size() ? to[i + 1].x - to[i].x : wide - to[i].x;
        if (u < 1) piece(before, to[i].x, width, -area.height() * u, 1 - u);
        piece(after, to[i].x, width, area.height() * (1 - u), u);
    }
    p.restore();
}
// Figures of one size, in a label: "Today", "Pending", "Immature".
inline QList<WalletColumn> walletColumns(const QString& text, const QFont& font, qreal x)
{
    QList<WalletColumn> all;
    const QFontMetricsF metrics(font);
    for (qsizetype i = 0; i < text.size(); ++i) { const qreal wide = metrics.horizontalAdvance(text[i]); all.append({text.mid(i, 1), x, wide}); x += wide; }
    return all;
}
}
