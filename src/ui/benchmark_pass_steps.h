#pragma once
// The passes of a measurement, one after the other: the one that runs is lit, with no invented progress inside it; a pass
// that ends fills its box, is checked, and its rate stands beside the others. At the end a line shows the result.
#include "ui/motion_material.h"
#include "ui/render/chart_bubble.h"

#include <QVector>
#include <QWidget>

namespace pgn::ui {
class BenchmarkPassSteps final : public QWidget {
public:
    static constexpr int PassMs = 800, EndMs = 800;
    explicit BenchmarkPassSteps(QWidget* parent = nullptr) : QWidget(parent), pass_(this), end_(this)
    {
        setObjectName("pgn-benchmark-cpu-steps");
        setFixedHeight(126);
        setMinimumWidth(320);
    }
    // planned: the warm-up and the passes the engine will run, as far as it knows.
    void begin(int planned) { planned_ = planned; rates_.clear(); running_ = true; result_ = 0; verdict_.clear(); spread_.clear(); pass_.finish(); end_.finish(); update(); }
    void add(double rate, const QString& text)
    {
        rates_.append({rate, text});
        planned_ = std::max<int>(planned_, rates_.size());
        pass_.play(PassMs, QEasingCurve::Linear);
        update();
    }
    // Every pass is done: the rate kept, and how close the passes are.
    void finish(double rate, bool steady, const QString& spread)
    {
        running_ = false;
        planned_ = int(rates_.size());
        result_ = rate;
        verdict_ = steady ? "Steady" : "Varies";
        spread_ = "within " + spread;
        steady_ = steady;
        end_.play(EndMs, QEasingCurve::Linear);
        update();
    }
    // Stopped before the end: nothing is running any more, what was measured stays.
    void stop() { running_ = false; update(); }
    int done() const { return int(rates_.size()); }
    bool moving() const { return pass_.moving() || end_.moving(); }
    void hold(int ms) { pass_.hold(ms); end_.hold(ms); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor mint("#69efc5"), quiet("#7d9aa0"), text("#9fc4c4"), strong("#e8fffb");
        const int n = std::max(1, planned_);
        const double gap = 10, wide = (width() - gap * (n - 1)) / n, base = height() - 2.5, room = 46;
        double best = 0;
        for (int i = 1; i < rates_.size(); ++i) best = std::max(best, rates_[i].rate);
        const double ms = pass_.moving() ? pass_.at() * PassMs : PassMs, last = end_.moving() ? end_.at() * EndMs : EndMs;
        p.setPen(QPen(QColor("#17434d"), 1));
        p.drawLine(QPointF(0, base), QPointF(width(), base));
        for (int i = 0; i < n; ++i) {
            const double x = i * (wide + gap);
            const bool done = i < rates_.size(), now = running_ && i == rates_.size(), latest = i + 1 == rates_.size();
            const double fill = !done ? 0 : latest ? motion::eased(motion::standard(), ms / 350) : 1, rise = !done ? 0 : latest ? motion::eased(motion::standard(), ms / 520) : 1;
            p.setPen(now ? QPen(motion::faded(mint, .6), 1) : QPen(Qt::NoPen));
            p.setBrush(now ? motion::faded(mint, .28) : QColor("#0d262c"));
            p.drawRoundedRect(QRectF(x + .5, 2.5, wide - 1, 8), 4, 4);
            if (fill > 0) { p.setPen(Qt::NoPen); p.setBrush(i ? mint : quiet); p.drawRoundedRect(QRectF(x, 2, std::max(8., wide * fill), 9), 4, 4); if (latest) material::gleam(p, QRectF(x, 2, wide, 9), 4, QColor("#ffffff"), motion::part(ms, 200, 780), .8); }
            p.setFont(ChartTextFont(12));
            p.setPen(done ? strong : now ? text : quiet);
            const auto name = i ? QString("Pass %1").arg(i) : QString(p.fontMetrics().horizontalAdvance("Warm-up (not counted)") < wide - 22 ? "Warm-up (not counted)" : "Warm-up");
            p.drawText(QRectF(x, 15, wide - 18, 18), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, int(wide - 18)));
            if (done) motion::drawCheck(p, QPointF(x + wide - 9, 24), .75, latest ? motion::part(ms, 60, 350) : 1, mint);
            if (!done || !i || best <= 0) continue;
            const double tall = room * rates_[i].rate / best * rise, bar = std::min(80., wide * .7);
            const QRectF body(x + (wide - bar) / 2, base - tall, bar, tall);
            const double fresh = latest ? motion::bump(ms, 0, PassMs) : 0;
            QLinearGradient lit(body.topLeft(), QPointF(body.left(), base));
            lit.setColorAt(0, motion::between(QColor("#3fb89a"), QColor("#a9ffe2"), fresh));
            lit.setColorAt(1, QColor("#0f4a48"));
            if (fresh > 0) motion::drawGlow(p, {body.center().x(), body.top()}, bar * .75, mint, .7 * fresh);
            p.setPen(Qt::NoPen);
            p.setBrush(lit);
            p.drawRoundedRect(body, 4, 4);
            p.setPen(QPen(motion::faded(QColor("#d8fff3"), .55 + .45 * fresh), 1.4));
            p.drawLine(QPointF(body.left() + 4, body.top() + .7), QPointF(body.right() - 4, body.top() + .7));
            p.setPen(motion::faded(strong, latest ? motion::part(ms, 0, 250) : 1));
            p.setFont(ChartTextFont(12));
            p.drawText(QRectF(x, base - room - 20, wide, 16), Qt::AlignCenter, p.fontMetrics().elidedText(rates_[i].text, Qt::ElideRight, int(wide)));
        }
        if (result_ <= 0 || best <= 0 || rates_.size() < 2) return;
        const double from = wide + gap, y = base - room * std::min(1., result_ / best);
        p.setPen(QPen(motion::faded(strong, .6), 1.2, Qt::DashLine));
        p.drawLine(QPointF(from, y), QPointF(from + (width() - from) * motion::eased(motion::standard(), last / 500), y));
        const double seen = motion::part(last, 300, 600);
        p.setFont(ChartTextFont(14, true));
        p.setPen(motion::faded(steady_ ? mint : QColor("#ffad4a"), seen));
        p.drawText(QRectF(0, base - 42, wide, 18), Qt::AlignLeft | Qt::AlignVCenter, verdict_);
        p.setFont(ChartTextFont(12));
        p.setPen(motion::faded(text, seen));
        p.drawText(QRectF(0, base - 24, wide, 17), Qt::AlignLeft | Qt::AlignVCenter, spread_);
    }

private:
    struct Rate { double rate; QString text; };
    QVector<Rate> rates_;
    int planned_{6};
    bool running_{}, steady_{};
    double result_{};
    QString verdict_, spread_;
    motion::Motion pass_, end_;
};
}  // namespace pgn::ui
