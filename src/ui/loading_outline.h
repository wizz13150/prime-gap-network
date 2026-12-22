#pragma once
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <cmath>
#include <functional>

namespace pgn::ui {
// A read in progress is never invisible (Alex, 20 Dec 2026): the button of the view writes the step under way inside the
// amber outline of tab 01's startup, then takes back its own text. A button that only has an icon keeps it and gets the
// outline alone. The view tells its real step through `step`; an empty answer means that nothing is being read.
class LoadingOutline final : public QWidget {
public:
    using Step = std::function<QString()>;
    static constexpr int PollMs = 100, FrameMs = 33, ShownAtLeastMs = 450;

    LoadingOutline(QPushButton* button, Step step) : QWidget(button), button_(button), step_(std::move(step))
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
        if (button->isVisible()) poll_.start();
    }
    // Empty when nothing is being read.
    QString current() const { return shown_; }

    void observe()
    {
        const auto step = step_ ? step_() : QString{};
        if (step == shown_) return;
        if (step.isEmpty()) {
            // Long enough to be read, never a flash.
            if (since_.isValid() && since_.elapsed() < ShownAtLeastMs) return;
            finish();
            return;
        }
        if (shown_.isEmpty()) {
            text_ = button_->text();
            tip_ = button_->toolTip();
            minimum_ = button_->minimumWidth();
            sheet_ = button_->styleSheet();
            since_.start();
            clearButton();
        }
        shown_ = step;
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
        frame_.start();
        update();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == button_) {
            if (event->type() == QEvent::Show) { poll_.start(); if (!shown_.isEmpty()) frame_.start(); }
            else if (event->type() == QEvent::Hide) { poll_.stop(); frame_.stop(); }
            else if (event->type() == QEvent::Resize) setGeometry(button_->rect());
        }
        return QWidget::eventFilter(watched, event);
    }
    void paintEvent(QPaintEvent*) override
    {
        // Same amber, same breath and same moving light as a starting card of tab 01.
        const auto now = QDateTime::currentMSecsSinceEpoch();
        const double pulse = .5 + .5 * std::sin(double(now % 1400) / 1400. * 2. * 3.14159265358979323846);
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
        frame_.stop();
        hide();
        shown_.clear();
        since_.invalidate();
        button_->setProperty("pgn_loading_step", QVariant{});
        if (!text_.isEmpty()) {
            button_->setText(text_);
            button_->setMinimumWidth(minimum_);
        }
        button_->setToolTip(tip_);
    }
    QPushButton* button_;
    Step step_;
    QTimer poll_, frame_;
    QElapsedTimer since_;
    QString shown_, text_, tip_, sheet_;
    int minimum_{};
};
} // namespace pgn::ui
