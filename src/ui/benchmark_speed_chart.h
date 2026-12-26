#pragma once
// Benchmark, Overview: every saved measurement of the cards of this computer. One line for each card, on a scale fitted
// to the card shown, with what is usual for it as a dashed line inside the band where its measurements agree. The line
// of words above has the exact values of the measurement under the pointer, or of the latest one, as in Network.
#include "ui/benchmark_overview.h"
#include "ui/motion_material.h"
#include "ui/render/chart_bubble.h"
#include "ui/render/horizon_device_visuals.h"

#include <QMouseEvent>
#include <QPainterPath>
#include <QWidget>

namespace pgn::ui {
// A card keeps its colour of tab 01.
inline QColor benchmarkCardColor(const QString& id)
{
    static QHash<QString, QColor> known;
    return HorizonDeviceVisuals::identityColor(known, id);
}
// The speed of each card beside the fastest one, from zero: a bar twice as long is a card twice as fast.
class BenchmarkCardBars final : public QWidget {
public:
    static constexpr int RowPx = 34;
    explicit BenchmarkCardBars(QWidget* parent = nullptr) : QWidget(parent) { setObjectName("pgn-benchmark-cards"); setStyleSheet("QWidget#pgn-benchmark-cards{background:transparent;}"); }
    void show(QList<BenchmarkCard> cards)
    {
        std::sort(cards.begin(), cards.end(), [](const BenchmarkCard& a, const BenchmarkCard& b) { return a.usual > b.usual; });
        cards_ = cards.mid(0, 4);
        setFixedHeight(std::max(1, int(cards_.size())) * RowPx);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (cards_.isEmpty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < cards_.size(); ++i) {
            const auto& card = cards_[i];
            const QRectF row(0, i * RowPx, width(), RowPx);
            p.setFont(ChartTextFont(12, true));
            p.setPen(QColor("#e8fffb"));
            p.drawText(row.adjusted(0, 0, 0, -14), Qt::AlignLeft | Qt::AlignVCenter, card.name);
            p.setPen(QColor("#9fc4c4"));
            p.setFont(ChartNumberFont(12));
            p.drawText(row.adjusted(0, 0, 0, -14), Qt::AlignRight | Qt::AlignVCenter, benchmarkSpeedText(card.usual));
            const QRectF rail(0, row.top() + 22, width(), 6);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#0d262c"));
            p.drawRoundedRect(rail, 3, 3);
            p.setBrush(benchmarkCardColor(card.id));
            p.drawRoundedRect(QRectF(rail.topLeft(), QSizeF(std::max(6., rail.width() * card.usual / cards_[0].usual), 6)), 3, 3);
        }
    }

private:
    QList<BenchmarkCard> cards_;
};

class BenchmarkSpeedChart final : public QWidget {
public:
    static constexpr int Most = 60, InfoPx = 28, AxisPx = 22, LeftPx = 78;
    explicit BenchmarkSpeedChart(QWidget* parent = nullptr) : QWidget(parent), arrival_(this)
    {
        setObjectName("pgn-benchmark-speeds");
        setMouseTracking(true);
        setMinimumHeight(150);
    }
    // `fresh`: a measurement has just been saved: its piece of the line is drawn, then its point lights up.
    void show(const BenchmarkCard& card, bool fresh = false)
    {
        const bool another = card.id != card_.id;
        card_ = card;
        if (card_.runs.size() > Most) card_.runs = card_.runs.mid(card_.runs.size() - Most);
        if (another || hover_ >= card_.runs.size()) hover_ = -1;
        if (fresh && card_.runs.size() > 1) arrival_.play(900, QEasingCurve::Linear);
        setProperty("pgn_benchmark_points", int(card_.runs.size()));
        update();
    }
    int selected() const { return hover_ >= 0 ? hover_ : int(card_.runs.size()) - 1; }
    bool moving() const { return arrival_.moving(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF info(.5, .5, width() - 1, InfoPx - 6);
        const int n = int(card_.runs.size());
        if (!n) {
            p.setFont(ChartTextFont(13));
            p.setPen(QColor("#8fb9bd"));
            p.drawText(rect(), Qt::AlignCenter, "No measurement yet.\nWhile mining runs, press Measure 30 seconds: each measurement adds a point here.");
            return;
        }
        p.setPen(QPen(QColor("#1d4a55"), 1));
        p.setBrush(QColor("#07191f"));
        p.drawRoundedRect(info, 6, 6);
        const QColor ink = benchmarkCardColor(card_.id);
        const auto& chosen = card_.runs[selected()];
        double x = 12;
        const auto say = [&](const QString& text, const QColor& color, bool strong) {
            p.setFont(ChartTextFont(12, strong));
            p.setPen(color);
            p.drawText(QRectF(x, info.top(), std::max(0., info.right() - x - 8), info.height()), Qt::AlignLeft | Qt::AlignVCenter, text);
            x += p.fontMetrics().horizontalAdvance(text);
        };
        const QColor quiet("#8fb9bd"), strong("#e8fffb");
        say(localDateText(chosen.at.toSecsSinceEpoch()), strong, true);
        say(QStringLiteral("   \u00b7   "), quiet, false);
        say(benchmarkSpeedText(chosen.rate), ink, true);
        const double percent = 100 * (chosen.rate / card_.usual - 1);
        if (n > 1) say(QStringLiteral("   %1 %2 % from usual").arg(percent < 0 ? QStringLiteral("\u2212") : QStringLiteral("+")).arg(std::abs(percent), 0, 'f', 1), quiet, false);
        if (!chosen.engine.isEmpty()) { say(QStringLiteral("   \u00b7   engine "), quiet, false); say(chosen.engine, strong, false); }

        const QRectF plot = area();
        const auto [low, high] = scale();
        const auto y = [&, low = low, high = high](double rate) { return plot.bottom() - plot.height() * (rate - low) / (high - low); };
        p.setFont(ChartNumberFont(12));
        for (int i = 0; i < 4; ++i) {
            const double rate = low + (high - low) * i / 3, at = y(rate);
            p.setPen(QPen(QColor("#10303a"), 1));
            p.drawLine(QPointF(plot.left(), at), QPointF(plot.right(), at));
            p.setPen(quiet);
            p.drawText(QRectF(0, at - 9, LeftPx - 10, 18), Qt::AlignRight | Qt::AlignVCenter, benchmarkSpeedText(rate, false));
        }
        if (n > 1) {
            const double around = card_.usual * pgn::mining::bench::MaxSpreadPercent / 100;
            p.setPen(Qt::NoPen);
            p.setBrush(motion::faded(ink, .07));
            p.drawRect(QRectF(QPointF(plot.left(), std::max(plot.top(), y(card_.usual + around))), QPointF(plot.right(), std::min(plot.bottom(), y(card_.usual - around)))));
            p.setPen(QPen(motion::faded(strong, .55), 1.2, Qt::DashLine));
            p.drawLine(QPointF(plot.left(), y(card_.usual)), QPointF(plot.right(), y(card_.usual)));
        }
        // The newest piece of the line is drawn first, then its point opens.
        const double drawn = arrival_.moving() ? motion::eased(motion::standard(), std::min(1., arrival_.at() / .6)) : 1;
        const double opens = arrival_.moving() ? motion::part(arrival_.at() * 900, 495, 900) : 1;
        QPainterPath line;
        for (int i = 0; i < n; ++i) {
            QPointF at(place(i), y(card_.runs[i].rate));
            if (i == n - 1 && i) { const QPointF from(place(i - 1), y(card_.runs[i - 1].rate)); at = from + (at - from) * drawn; }
            i ? line.lineTo(at) : line.moveTo(at);
        }
        p.setPen(QPen(motion::faded(ink, .75), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
        const int chosenAt = selected();
        p.setPen(QPen(motion::faded(ink, .3), 1));
        p.drawLine(QPointF(place(chosenAt), plot.top()), QPointF(place(chosenAt), plot.bottom()));
        for (int i = 0; i < n; ++i) {
            const double grown = i == n - 1 ? opens : 1, r = (i == chosenAt ? 5. : 3.2) * grown;
            const QPointF at(place(i), y(card_.runs[i].rate));
            if (i == n - 1 && arrival_.moving()) motion::drawGlow(p, at, 22 * grown, ink, .8 * motion::bump(arrival_.at() * 900, 450, 900));
            p.setPen(QPen(QColor("#010b10"), 1.5));
            p.setBrush(i == chosenAt ? QColor("#ffffff") : ink);
            p.drawEllipse(at, r, r);
        }
        p.setPen(quiet);
        p.setFont(ChartNumberFont(12));
        const QRectF axis(plot.left(), plot.bottom() + 4, plot.width(), AxisPx - 4);
        p.drawText(axis, Qt::AlignLeft | Qt::AlignVCenter, localDateText(card_.runs.front().at.toSecsSinceEpoch()));
        if (n > 1) p.drawText(axis, Qt::AlignRight | Qt::AlignVCenter, localDateText(card_.runs.back().at.toSecsSinceEpoch()));
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        const int n = int(card_.runs.size());
        if (!n) return;
        int nearest = 0;
        for (int i = 1; i < n; ++i) if (std::abs(place(i) - event->position().x()) < std::abs(place(nearest) - event->position().x())) nearest = i;
        if (nearest != hover_) { hover_ = nearest; update(); }
    }
    void leaveEvent(QEvent*) override { if (hover_ >= 0) { hover_ = -1; update(); } }

private:
    QRectF area() const { return QRectF(LeftPx, InfoPx + 10, width() - LeftPx - 14, height() - InfoPx - AxisPx - 14); }
    double place(int i) const
    {
        const auto plot = area();
        const int n = int(card_.runs.size());
        return n < 2 ? plot.center().x() : plot.left() + 10 + (plot.width() - 20) * i / (n - 1);
    }
    std::pair<double, double> scale() const
    {
        double low = card_.usual, high = card_.usual;
        for (const auto& run : card_.runs) { low = std::min(low, run.rate); high = std::max(high, run.rate); }
        const double room = std::max((high - low) * .18, card_.usual * .015);
        return {std::max(0., low - room), high + room};
    }
    BenchmarkCard card_;
    int hover_{-1};
    motion::Motion arrival_;
};
}  // namespace pgn::ui
