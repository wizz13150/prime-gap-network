#pragma once
#include "ui/calm_motion.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <cmath>
#include <functional>
#include <utility>

namespace pgn::ui {
// A read in progress is never invisible (Alex, 20 Dec 2026): the button of the view writes the step under way inside the
// amber outline of tab 01's startup, then takes back its own text. A button that only has an icon keeps it and gets the
// outline alone. The view tells its real step through `step`; an empty answer means that nothing is being read.
// An animation always ends: a step that has not moved for two minutes gives the button back, and its tooltip says so. The
// tooltip also keeps how long the last reading took. A click is always answered, even by a reading too short to be seen.
class LoadingOutline final : public QWidget {
public:
    using Step = std::function<QString()>;
    enum class Presentation { Animated, Steady };
    static constexpr int PollMs = 100, FrameMs = 33, ShownAtLeastMs = 450;
    static inline int StalledMs = 120000;  // a test shortens it

    LoadingOutline(QPushButton* button, Step step, Presentation presentation = Presentation::Animated)
        : QWidget(button), button_(button), step_(std::move(step)), presentation_(presentation)
    {
        setObjectName("pgn-loading-outline");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        // The panels give every plain widget a dark background: here it showed as four black corners (Alex, 23 Dec 2026).
        setStyleSheet("QWidget#pgn-loading-outline{background:transparent;border:0;}");
        hide();
        button->installEventFilter(this);
        poll_.setInterval(PollMs);
        connect(&poll_, &QTimer::timeout, this, [this] { observe(); });
        frame_.setInterval(FrameMs);
        connect(&frame_, &QTimer::timeout, this, [this] { update(); });
        // After the view's own answer to the click, whatever the order of the connections.
        connect(button, &QPushButton::clicked, this, [this] { clicked_ = true; stalled_.clear(); observe(); }, Qt::QueuedConnection);
        if (button->isVisible() && presentation_ == Presentation::Animated) poll_.start();
    }
    // Empty when nothing is being read.
    QString current() const { return shown_; }

    void observe()
    {
        auto step = step_ ? step_() : QString{};
        const bool pressed = std::exchange(clicked_, false);
        // A real reading begins while a short click is still being answered: it is timed and followed like any other.
        if (answered_ && !step.isEmpty()) { answered_ = false; tookMs_ = -1; since_.start(); moved_.start(); }
        if (!stalled_.isEmpty()) {
            if (step == stalled_) return;  // still the same silence
            stalled_.clear();
            if (step.isEmpty() && !pressed) { tell({}); return; }
        }
        // Read and answered before it could be seen: the outline alone, around the button's own words.
        if (step.isEmpty() && pressed && shown_.isEmpty()) { answered_ = true; tookMs_ = 0; step = button_->text().isEmpty() ? QStringLiteral("Refreshed") : words(); }
        if (step == shown_) {
            if (!step.isEmpty() && !answered_ && moved_.hasExpired(StalledMs)) { finish(); stalled_ = step; tell(QStringLiteral("No answer for %1 minutes. Press to try again.").arg(std::max(1, StalledMs / 60000))); }
            return;
        }
        if (step.isEmpty()) {
            if (tookMs_ < 0 && since_.isValid()) tookMs_ = since_.elapsed();
            // Long enough to be read, never a flash.
            if (since_.isValid() && since_.elapsed() < ShownAtLeastMs) return;
            const auto took = answered_ ? -1 : tookMs_;
            finish();
            say(took);
            if (took >= 0) tell(QStringLiteral("Last reading: %1 s").arg(took / 1000., 0, 'f', took < 10000 ? 1 : 0));
            button_->setProperty("pgn_loading_last_ms", took >= 0 ? QVariant(took) : QVariant{});
            return;
        }
        if (!answered_) tookMs_ = -1;
        if (shown_.isEmpty()) {
            text_ = words();
            // The line added below by an earlier reading is not the button's own tooltip.
            tip_ = button_->toolTip() == told_ && !told_.isEmpty() ? base_ : button_->toolTip();
            minimum_ = button_->minimumWidth();
            sheet_ = button_->styleSheet();
            since_.start();
            clearButton();
        }
        shown_ = step;
        moved_.start();
        if (!text_.isEmpty()) {
            button_->setText(step);
            // The button grows with a longer step and never jumps back between two steps.
            button_->setMinimumWidth(std::max(button_->minimumWidth(), button_->sizeHint().width()));
        }
        button_->setToolTip(step);
        button_->setProperty("pgn_loading_step", step);
        setGeometry(button_->rect());
        raise();
        show();
        if (button_->isVisible() && presentation_ == Presentation::Steady && !poll_.isActive()) poll_.start();
        turn();
        update();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == button_) {
            if (event->type() == QEvent::Show) {
                if (presentation_ == Presentation::Animated || !shown_.isEmpty()) poll_.start();
                if (!shown_.isEmpty()) { moved_.start(); turn(); }
            }
            else if (event->type() == QEvent::Hide) { poll_.stop(); frame_.stop(); }
            else if (event->type() == QEvent::Resize) setGeometry(button_->rect());
        }
        return QWidget::eventFilter(watched, event);
    }
    void paintEvent(QPaintEvent*) override
    {
        // Same amber, same breath and same moving light as a starting card of tab 01.
        const auto now = QDateTime::currentMSecsSinceEpoch();
        const bool calm = presentation_ == Presentation::Steady || calmMotion();
        const double pulse = calm ? .8 : .5 + .5 * std::sin(double(now % 1400) / 1400. * 2. * 3.14159265358979323846);
        const auto amber = [](int alpha) { QColor color("#ffbd69"); color.setAlpha(alpha); return color; };
        const QRectF box = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        const double radius = std::min(8., box.height() / 2);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath outline;
        outline.addRoundedRect(box, radius, radius);
        if (!text_.isEmpty()) {
            painter.fillPath(outline, QColor("#1b2420"));
            painter.setFont(button_->font());
            painter.setPen(amber(qRound(185 + 70 * pulse)));
            painter.drawText(box, Qt::AlignCenter, painter.fontMetrics().elidedText(shown_, Qt::ElideRight, int(box.width() - 12)));
        }
        painter.setPen(QPen(amber(qRound(70 + 110 * pulse)), 1.6));
        painter.drawPath(outline);
        if (calm) return;  // the step is written and framed: nothing has to turn
        const double length = outline.length(), tail = std::min(70., length * .25);
        const double head = double(now % 1600) / 1600.;
        // From the tail to the head in opaque tones: translucent pieces would show every joint as a bead.
        const QColor tailTone("#4a3f2c"), headTone("#ffcf8a");
        constexpr int Parts = 24;
        for (int part = Parts; part > 0; --part) {
            const auto at = [&](double back) { double t = head - back * tail / length; t -= std::floor(t); return outline.pointAtPercent(t); };
            const double light = 1 - double(part) / Parts;
            const auto mix = [&](int from, int to) { return int(std::lerp(double(from), double(to), light)); };
            painter.setPen(QPen(QColor(mix(tailTone.red(), headTone.red()), mix(tailTone.green(), headTone.green()), mix(tailTone.blue(), headTone.blue())), 2.2, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(at(double(part) / Parts), at(double(part - 1) / Parts));
        }
    }

private:
    void turn() { if (presentation_ == Presentation::Animated && !calmMotion()) frame_.start(); }
    // The outline takes the place of the button's own frame, whose corners are not as round and would show around it.
    void clearButton()
    {
        const auto name = button_->objectName();
        QStringList rules;
        for (const auto& base : name.isEmpty() ? QStringList{"QPushButton"} : QStringList{"QPushButton", "QPushButton#" + name})
            for (const auto* state : {"", ":hover", ":focus", ":pressed", ":disabled"}) rules << base + state;
        const auto own = sheet_.isEmpty() || sheet_.contains('{') ? sheet_ : "QPushButton{" + sheet_ + "}";
        button_->setStyleSheet(own + rules.join(',') + "{background:transparent;border-color:transparent;}");
    }
    void finish()
    {
        button_->setStyleSheet(sheet_);
        if (presentation_ == Presentation::Steady) poll_.stop();
        frame_.stop();
        hide();
        shown_.clear();
        since_.invalidate();
        answered_ = false;
        tookMs_ = -1;
        button_->setProperty("pgn_loading_step", QVariant{});
        if (!text_.isEmpty()) {
            button_->setText(text_);
            button_->setMinimumWidth(minimum_);
        }
        button_->setToolTip(tip_);
    }
    // The button's own words, without the time this class added after them.
    QString words() const { return !said_.isEmpty() && button_->text() == said_ ? own_ : button_->text(); }
    // "Refresh · 1.4 s", only when the room is there already: the button and its neighbours keep their place.
    void say(qint64 took)
    {
        auto* rows = button_->parentWidget() ? button_->parentWidget()->layout() : nullptr;
        if (took < 0 || text_.isEmpty() || !rows || !button_->isVisible()) return;
        rows->activate();
        const auto before = button_->geometry();
        own_ = text_;
        said_ = QString::fromUtf8("%1 · %2 s").arg(own_).arg(took / 1000., 0, 'f', took < 10000 ? 1 : 0);
        button_->setText(said_);
        rows->activate();
        if (button_->geometry() == before && button_->sizeHint().width() <= before.width()) return;
        button_->setText(own_);
        said_.clear();
        rows->activate();
    }
    // One more line under the button's own tooltip.
    void tell(const QString& line)
    {
        const auto own = button_->toolTip() == told_ && !told_.isEmpty() ? base_ : button_->toolTip();
        base_ = own;
        told_ = line.isEmpty() ? QString{} : own.isEmpty() ? line : own + "\n" + line;
        button_->setToolTip(told_.isEmpty() ? own : told_);
        button_->setProperty("pgn_loading_stalled", !stalled_.isEmpty());
    }
    QPushButton* button_;
    Step step_;
    Presentation presentation_;
    QTimer poll_, frame_;
    QElapsedTimer since_, moved_;
    QString shown_, text_, tip_, sheet_, stalled_, base_, told_, said_, own_;
    qint64 tookMs_{-1};
    bool clicked_{}, answered_{};
    int minimum_{};
};
} // namespace pgn::ui
