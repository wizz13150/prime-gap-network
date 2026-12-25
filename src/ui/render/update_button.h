#pragma once
// The updates button of the footer (Alex, 24 Dec 2026, model 12A). A light goes round while a signed check is really
// running; then the button fills with the bytes really received. Its words change at once, only their place moves.
#include "ui/motion_material.h"

#include <QPainterPath>
#include <QStyle>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>

namespace pgn::ui {
class UpdateButton final : public QToolButton {
public:
    explicit UpdateButton(QWidget* parent) : QToolButton(parent)
    {
        // The light turns for as long as the check lasts, and no longer.
        light_.onDone = [this] { if (checking() && motion::Motion::possible(this)) light_.play(TurnMs, QEasingCurve::Linear); else update(); };
    }
    // `received` is the part of the package that is here, 0 to 1; negative when nothing is being downloaded.
    void say(const QString& label, const QString& state, double received = -1)
    {
        const auto was = property("state").toString();
        const bool filling = received >= 0 && received_ >= 0;
        if (state != was) {
            before_ = text();
            colorBefore_ = ink(was);
            setProperty("state", state);
            style()->unpolish(this);
            style()->polish(this);
        }
        if (label != text()) setText(label);
        if (received != received_) {
            from_ = filling ? shownPart() : qMax(0., received);
            received_ = received;
            if (filling) fill_.play(motion::Move); else fill_.finish();
            update();
        }
        if (state != was && !was.isEmpty() && before_ != label) swap_.play(300, QEasingCurve::Linear);
        if (checking() && !light_.moving() && motion::Motion::possible(this)) light_.play(TurnMs, QEasingCurve::Linear);
        else if (!checking()) light_.finish();
    }
    motion::Motion& swapMotion() { return swap_; }
    motion::Motion& lightMotion() { return light_; }
    motion::Motion& fillMotion() { return fill_; }
    double shownPart() const { return motion::between(from_, qMax(0., received_), fill_.at()); }

protected:
    void showEvent(QShowEvent* event) override
    {
        QToolButton::showEvent(event);
        if (checking()) light_.play(TurnMs, QEasingCurve::Linear);
    }
    void paintEvent(QPaintEvent* event) override
    {
        const bool own = swap_.moving() || received_ >= 0;
        if (!own && !light_.moving()) return QToolButton::paintEvent(event);
        QStylePainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QStyleOptionToolButton look;
        initStyleOption(&look);
        if (own) look.text.clear();
        p.drawComplexControl(QStyle::CC_ToolButton, look);
        const auto state = property("state").toString();
        const QRectF inside = QRectF(rect()).adjusted(1, 1, -1, -1);
        if (received_ >= 0) {
            const double x = inside.left() + inside.width() * shownPart();
            QPainterPath shape;
            shape.addRoundedRect(inside, 4, 4);
            p.save();
            p.setClipPath(shape);
            const QColor mint(105, 239, 197);
            QLinearGradient body(inside.left(), 0, x + .1, 0);
            body.setColorAt(0, motion::faded(mint, .12));
            body.setColorAt(1, motion::faded(mint, .32));
            p.fillRect(QRectF(inside.left(), inside.top(), x - inside.left(), inside.height()), body);
            if (received_ < 1) { // what has just arrived, at the head
                QLinearGradient head(x - 22, 0, x, 0);
                head.setColorAt(0, motion::faded(mint, 0));
                head.setColorAt(.9, motion::faded(mint, .5));
                head.setColorAt(1, QColor(228, 255, 247, 235));
                p.fillRect(QRectF(std::max(inside.left(), x - 22), inside.top(), std::min(22., x - inside.left()), inside.height()), head);
            }
            p.restore();
        }
        if (own) {
            p.setFont(font());
            motion::swapText(p, rect(), Qt::AlignCenter, before_, text(), swap_.moving() ? swap_.at() : 1., colorBefore_, ink(state));
        }
        if (state == "ready" && swap_.moving()) material::gleam(p, inside, 4, QColor("#c9ffee"), swap_.at(), .5);
        if (light_.moving())
            motion::drawEdge(p, QRectF(rect()).adjusted(1, 1, -1, -1), 4.5, motion::part(light_.at() * 1.3 - .3, 0, 1), motion::part(light_.at() * 1.1, 0, 1),
                             QColor(141, 204, 255, 230), 2);
    }

private:
    static constexpr int TurnMs = 1200;
    bool checking() const { return property("state") == "checking"; }
    // The colours that the style sheet of the strip gives to the words.
    static QColor ink(const QString& state)
    {
        if (state.isEmpty() || state == "checking") return QColor("#a6c1c8");
        if (state == "current") return QColor("#9de1d1");
        if (state == "download") return QColor("#e8fffb");
        if (state == "ready") return QColor("#69efc5");
        return QColor("#edc17c");
    }
    QString before_;
    QColor colorBefore_;
    double received_{-1}, from_{};
    motion::Motion swap_{this}, light_{this}, fill_{this};
};
}
