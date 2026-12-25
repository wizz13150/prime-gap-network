#pragma once

#include "ui/home_state.h"
#include "ui/motion.h"
#include "ui/motion_paint.h"

#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>
#include <algorithm>
#include <cmath>

namespace pgn::ui {

// The Dashboard tab of the tray card: the chain, this computer and the day, in the tiles of the Mining tab.
// A figure that changes while the card is open rolls to its new value; a new block lights its tile once.
class HomeSummary final : public QWidget {
public:
    explicit HomeSummary(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName("homeSummary");
        setAccessibleName(QStringLiteral("Dashboard"));
    }
    QSize sizeHint() const override { return {356, Head + 3 * Pitch + Chart + (state_.gold.isEmpty() ? 0 : Line)}; }

    void present(const HomeState& state, HomeMode mode)
    {
        const bool mining = mode == HomeMode::Mining || (mode == HomeMode::Auto && state.mining);
        const auto number = [](const std::optional<qint64>& value) {
            return value ? QLocale(QLocale::English).toString(*value) : QStringLiteral("—");
        };
        QStringList now{number(state.height), state.blockAge ? age(*state.blockAge) : QStringLiteral("—"), number(state.peers)};
        labels_ = {QStringLiteral("CHAIN HEIGHT"), QStringLiteral("SINCE THE LAST BLOCK"), QStringLiteral("PEERS")};
        if (mining && !state.ticket.isEmpty()) {
            labels_ << QStringLiteral("TICKET ") + state.ticket;
            now << (state.progress ? QStringLiteral("%1 %").arg(qRound(*state.progress * 100)) : QStringLiteral("—"));
        } else {
            labels_ << QStringLiteral("LIGHT MINERS SERVED");
            now << number(state.light);
        }
        labels_ << QStringLiteral("TICKETS TODAY") << QStringLiteral("BLOCKS TODAY");
        now << number(state.tickets) << number(state.blocks);
        const bool taller = state.gold.isEmpty() != state_.gold.isEmpty();
        // The age of the block runs with the clock: it is written, it does not roll.
        const bool moved = known_ && isVisible() && [&] { for (int i = 0; i < now.size(); ++i) if (i != 1 && now[i] != values_[i]) return true; return false; }();
        const bool block = moved && now[0] != values_[0];
        before_ = moved ? values_ : now;
        values_ = now;
        state_ = state;
        title_ = mining ? QStringLiteral("Mining") : QStringLiteral("Full node");
        known_ = true;
        if (taller) updateGeometry();
        if (moved) roll_.play(380, QEasingCurve::Linear);
        if (block) light_.play(1100, QEasingCurve::Linear);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor dim("#7fa9ad"), ink("#e8fffb"), line("#17434d"), mint("#69efc5"), gold("#ffd700");
        const QFont caption("Segoe UI", 7, QFont::Bold), figure("Segoe UI", 12, QFont::DemiBold), body("Segoe UI", 9);
        const double wide = width() - 8;
        p.setPen(ink);
        p.setFont(QFont("Segoe UI", 11, QFont::DemiBold));
        p.drawText(QRectF(4, 0, 180, 28), Qt::AlignLeft | Qt::AlignVCenter, title_);
        p.setPen(dim);
        p.setFont(caption);
        p.drawText(QRectF(4, 0, wide, 28), Qt::AlignRight | Qt::AlignVCenter, state_.chain.toUpper());
        p.setPen(line);
        p.drawLine(QPointF(4, 33), QPointF(4 + wide, 33));
        const double w = (wide - 8) / 2;
        for (int i = 0; i < values_.size(); ++i) {
            const QRectF tile(4 + (i % 2) * (w + 8), Head + (i / 2) * Pitch, w, 46);
            const double lit = i == 0 && light_.moving() ? 1 - motion::soft(light_.at()) : 0;
            p.setPen(QPen(motion::between(line, gold, lit), 1));
            p.setBrush(motion::between(QColor(13, 58, 66, 120), QColor("#3b2c0b"), lit));
            p.drawRoundedRect(tile, 8, 8);
            p.setFont(caption);
            p.setPen(dim);
            p.drawText(tile.adjusted(10, 5, -8, -24), Qt::AlignLeft | Qt::AlignVCenter, labels_[i]);
            p.setFont(figure);
            p.setPen(ink);
            const auto place = tile.adjusted(10, 18, -8, -4);
            if (i != 1 && roll_.moving() && before_.value(i) != values_[i]) motion::rollText(p, place, before_[i], values_[i], roll_.at(), ink);
            else p.drawText(place, Qt::AlignLeft | Qt::AlignVCenter, values_[i]);
        }
        // The tickets of today, hour by hour.
        const double top = Head + 3 * Pitch;
        p.setFont(caption);
        p.setPen(dim);
        p.drawText(QRectF(4, top, wide, 14), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("TICKETS PER HOUR · TODAY, UTC"));
        const QRectF chart(28, top + 20, wide - 24, 58);
        qint64 most = 0;
        for (const auto value : state_.hours) most = std::max(most, value);
        const qint64 scale = most > 0 ? round(most) : 0;
        p.setFont(QFont("Segoe UI", 7));
        for (int i = 0; i <= 2; ++i) {
            const double y = chart.bottom() - chart.height() * i / 2.;
            p.setPen(QPen(line, 1, i ? Qt::DashLine : Qt::SolidLine));
            p.drawLine(QPointF(chart.left(), y), QPointF(chart.right(), y));
            if (scale > 0 && scale * i % 2 == 0) {
                p.setPen(dim);
                p.drawText(QRectF(0, y - 7, 23, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(scale * i / 2));
            }
        }
        const double pitch = chart.width() / 24;
        for (int hour = 0; hour < 24; ++hour) {
            if (hour % 6 == 0) {
                p.setPen(dim);
                p.drawText(QRectF(chart.left() + hour * pitch - 12, chart.bottom() + 3, 24 + pitch, 12), Qt::AlignCenter, QStringLiteral("%1 h").arg(hour));
            }
            const auto value = state_.hours.value(hour);
            if (value <= 0 || scale <= 0) continue;
            const double high = std::max(2., chart.height() * double(value) / double(scale));
            QRectF bar(chart.left() + hour * pitch + 2, chart.bottom() - high, pitch - 4, high);
            QLinearGradient fill(bar.topLeft(), bar.bottomLeft());
            fill.setColorAt(0, mint);
            fill.setColorAt(1, QColor("#2bb3a0"));
            QPainterPath shape;
            const double r = std::min({3., bar.width() / 2, high});
            shape.moveTo(bar.bottomLeft());
            shape.lineTo(bar.left(), bar.top() + r);
            shape.quadTo(bar.topLeft(), {bar.left() + r, bar.top()});
            shape.lineTo(bar.right() - r, bar.top());
            shape.quadTo(bar.topRight(), {bar.right(), bar.top() + r});
            shape.lineTo(bar.bottomRight());
            shape.closeSubpath();
            p.fillPath(shape, fill);
        }
        if (most == 0) {
            p.setFont(body);
            p.setPen(QColor("#5f8a8e"));
            p.drawText(chart, Qt::AlignCenter, state_.tickets ? QStringLiteral("No ticket yet today") : QStringLiteral("Reading the chain"));
        }
        if (state_.gold.isEmpty()) return;
        const double y = top + Chart;
        p.setPen(line);
        p.drawLine(QPointF(4, y), QPointF(4 + wide, y));
        p.setFont(caption);
        p.setPen(gold);
        p.drawText(QRectF(4, y + 6, 80, 18), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("LAST GOLD"));
        p.setFont(body);
        p.setPen(ink);
        p.drawText(QRectF(74, y + 6, wide - 70, 18), Qt::AlignRight | Qt::AlignVCenter, QFontMetrics(body).elidedText(state_.gold, Qt::ElideRight, int(wide - 70)));
    }

private:
    static constexpr int Head = 42, Pitch = 54, Chart = 102, Line = 28;
    static QString age(qint64 seconds)
    {
        if (seconds < 60) return QStringLiteral("%1 s").arg(seconds);
        if (seconds < 3600) return QStringLiteral("%1 min").arg(seconds / 60);
        return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds / 60 % 60);
    }
    // A round even top: the middle line is a whole number of tickets.
    static qint64 round(qint64 most)
    {
        for (qint64 power = 1;; power *= 10)
            for (const qint64 step : {2, 4, 6, 10}) if (most <= step * power) return step * power;
    }

    HomeState state_;
    QStringList labels_, values_, before_;
    QString title_;
    bool known_{};
    motion::Motion roll_{this}, light_{this};
};

} // namespace pgn::ui
