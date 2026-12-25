#pragma once
// The steps of a first start, linked by a thread (Alex, 24 Dec 2026, model 47A). A step is checked only when it is really
// done; the node, the wallet, the name and mining start after this screen has gone, so they say "Pending" here.
// Horizon is building its window meanwhile and cannot draw between two steps: each state is drawn whole, at once.
// The card of the main window (first_start_card.h) shows the same thread; there a check is drawn and the thread goes down.
#include "ui/motion_material.h"

#include <QFont>
#include <QList>
#include <QPainter>
#include <QStringList>
#include <QWidget>
#include <vector>

namespace pgn::ui {
class LaunchThread final : public QWidget {
public:
    enum class State { Pending, Running, Done, Noted };
    struct Step { QString name, says; State state{State::Pending}; };

    // With a `ground` colour the thread fills its own background, and its checks move.
    explicit LaunchThread(QWidget* parent, QColor ground = {}) : QWidget(parent), ground_(ground)
    {
        setObjectName(ground.isValid() ? "pgn-launch-thread" : "pgn-first-run-launch-thread");
        if (ground.isValid()) setAttribute(Qt::WA_OpaquePaintEvent);
    }
    void setSteps(QList<Step> steps)
    {
        steps_ = std::move(steps);
        setFixedHeight(int(steps_.size()) * Row);
        if (ground_.isValid())
            while (checks_.size() < std::size_t(steps_.size())) {
                const int i = int(checks_.size());
                checks_.push_back(new motion::Motion(this, [this, i] { return QRect(0, i * Row, 24, 2 * Row); }));
            }
        present();
    }
    void set(int index, State state, const QString& says)
    {
        if (index < 0 || index >= steps_.size() || (steps_[index].state == state && steps_[index].says == says)) return;
        const auto was = std::exchange(steps_[index].state, state);
        steps_[index].says = says;
        present(index);
        if (ground_.isValid() && was != state) { if (state == State::Done) checks_[std::size_t(index)]->play(CheckMs, QEasingCurve::Linear); else checks_[std::size_t(index)]->finish(); }
    }
    motion::Motion* check(int index) const { return checks_.at(std::size_t(index)); }
    const QList<Step>& steps() const { return steps_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (ground_.isValid()) p.fillRect(rect(), ground_);
        QFont plain(QStringLiteral("Segoe UI")), strong = plain;
        plain.setPixelSize(13);
        strong.setPixelSize(14);
        strong.setWeight(QFont::DemiBold);
        const QColor mint("#69efc5"), gold("#ffd46b"), amber("#ffbd69");
        for (int i = 0; i < steps_.size(); ++i) {
            const auto& step = steps_[i];
            const bool done = step.state == State::Done, waits = step.state == State::Pending;
            const double ms = i < int(checks_.size()) ? checks_[std::size_t(i)]->at() * CheckMs : CheckMs;
            const QPointF at(12, i * Row + Row / 2.);
            if (i + 1 < steps_.size()) {
                p.setPen(QPen(done && ms >= CheckMs ? mint : QColor("#17434d"), 2));
                p.drawLine(at + QPointF(0, 10), at + QPointF(0, Row - 10));
                if (done && ms > 200 && ms < CheckMs) {
                    const QPointF head = at + QPointF(0, 10 + (Row - 20) * motion::soft((ms - 200) / 400));
                    p.setPen(QPen(mint, 2));
                    p.drawLine(at + QPointF(0, 10), head);
                    motion::drawGlow(p, head, 11, mint, .95 * motion::bump(ms, 200, CheckMs));
                }
            }
            const QColor edge = done ? mint : step.state == State::Running ? gold : step.state == State::Noted ? amber : QColor("#256573");
            if (done && ms < CheckMs) {
                motion::drawGlow(p, at, 16, mint, .8 * motion::bump(ms, 0, 460));
                material::ripple(p, at, 9, 16, mint, ms / 460, 2);
            }
            QRadialGradient glass(at - QPointF(3, 4), 15);
            glass.setColorAt(0, motion::between(QColor("#0b3038"), mint, done ? .38 : 0));
            glass.setColorAt(1, motion::between(QColor("#04161b"), mint, done ? .10 : 0));
            p.setPen(QPen(edge, 1.6));
            p.setBrush(glass);
            p.drawEllipse(at, 9, 9);
            if (done) motion::drawCheck(p, at, .9, motion::soft(ms / 320), mint, 2);
            else if (!waits) {
                p.setPen(Qt::NoPen);
                p.setBrush(edge);
                p.drawEllipse(at, 3, 3);
            }
            p.setFont(strong);
            p.setPen(QColor(waits ? "#81aeb7" : "#e8fffb"));
            p.drawText(QRectF(36, i * Row, Names, Row), Qt::AlignVCenter | Qt::AlignLeft, step.name);
            p.setFont(plain);
            p.setPen(done ? QColor("#a7c8d1") : waits ? QColor("#81aeb7") : edge);
            const QRectF says(36 + Names, i * Row, width() - 36 - Names, Row);
            p.drawText(says, Qt::AlignVCenter | Qt::AlignLeft, QFontMetricsF(plain).elidedText(step.says, Qt::ElideRight, says.width()));
        }
    }

private:
    static constexpr int Row = 34, Names = 126, CheckMs = 620;
    void present(int index = -1)
    {
        QStringList words;
        for (const auto& step : steps_) words << step.name + QStringLiteral(": ") + step.says;
        setAccessibleName(words.join(QStringLiteral(". ")));
        if (!ground_.isValid()) repaint();
        else if (index < 0) update();
        else update(0, index * Row, width(), 2 * Row);
    }
    QList<Step> steps_;
    QColor ground_;
    std::vector<motion::Motion*> checks_;
};
}
