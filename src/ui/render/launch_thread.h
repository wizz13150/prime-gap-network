#pragma once
// The steps of a first start, linked by a thread (Alex, 24 Dec 2026, model 47A). A step is checked only when it is really
// done; the node, the wallet, the name and mining start after this screen has gone, so they say "Pending" here.
// Horizon is building its window meanwhile and cannot draw between two steps: each state is drawn whole, at once.
#include "ui/motion_paint.h"

#include <QFont>
#include <QList>
#include <QPainter>
#include <QStringList>
#include <QWidget>

namespace pgn::ui {
class LaunchThread final : public QWidget {
public:
    enum class State { Pending, Running, Done, Noted };
    struct Step { QString name, says; State state{State::Pending}; };

    explicit LaunchThread(QWidget* parent) : QWidget(parent) { setObjectName("pgn-first-run-launch-thread"); }
    void setSteps(QList<Step> steps)
    {
        steps_ = std::move(steps);
        setFixedHeight(int(steps_.size()) * Row);
        present();
    }
    void set(int index, State state, const QString& says)
    {
        if (index < 0 || index >= steps_.size() || (steps_[index].state == state && steps_[index].says == says)) return;
        steps_[index].state = state;
        steps_[index].says = says;
        present();
    }
    const QList<Step>& steps() const { return steps_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QFont plain(QStringLiteral("Segoe UI")), strong = plain;
        plain.setPixelSize(13);
        strong.setPixelSize(14);
        strong.setWeight(QFont::DemiBold);
        const QColor mint("#69efc5"), gold("#ffd46b"), amber("#ffbd69");
        for (int i = 0; i < steps_.size(); ++i) {
            const auto& step = steps_[i];
            const bool done = step.state == State::Done, waits = step.state == State::Pending;
            const QPointF at(12, i * Row + Row / 2.);
            if (i + 1 < steps_.size()) {
                p.setPen(QPen(done ? mint : QColor("#17434d"), 2));
                p.drawLine(at + QPointF(0, 10), at + QPointF(0, Row - 10));
            }
            const QColor edge = done ? mint : step.state == State::Running ? gold : step.state == State::Noted ? amber : QColor("#256573");
            p.setPen(QPen(edge, 1.6));
            p.setBrush(done ? QColor(105, 239, 197, 41) : QColor("#061b22"));
            p.drawEllipse(at, 9, 9);
            if (done) motion::drawCheck(p, at, .9, 1, mint, 2);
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
    static constexpr int Row = 34, Names = 126;
    void present()
    {
        QStringList words;
        for (const auto& step : steps_) words << step.name + QStringLiteral(": ") + step.says;
        setAccessibleName(words.join(QStringLiteral(". ")));
        repaint();
    }
    QList<Step> steps_;
};
}
