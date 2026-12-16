#pragma once
#include <QCheckBox>
#include <QPainter>
#include <QSettings>

namespace pgn::ui {
// Local time or UTC for the times written in a chart (Alex, 10 Dec 2026: "l'heure de l'utilisateur… un switch comme
// sous Light Mode"). Unchecked = this computer's time, the default; checked = UTC. The choice is kept on this computer.
class TimeZoneSwitch final : public QCheckBox {
public:
    explicit TimeZoneSwitch(QWidget* parent = nullptr) : QCheckBox(parent) {
        setObjectName("pgn-chart-time-zone-switch");
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(26);
        setChecked(QSettings().value("display/chartTimesUtc", false).toBool());
        relabel();
        connect(this, &QCheckBox::toggled, this, [this](bool utc) {
            QSettings().setValue("display/chartTimesUtc", utc);
            relabel();
        });
    }
    QSize sizeHint() const override { return {fontMetrics().horizontalAdvance("Local time") + 58, 26}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor(underMouse() ? "#122b33" : "#0c2027"));
        p.setPen(QPen(QColor(hasFocus() ? "#90edda" : "#3e6973"), 1));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 12, 12);
        const QRectF track(9, (height() - 14) / 2., 28, 14);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(isChecked() ? "#2c7269" : "#375c6d"));
        p.drawRoundedRect(track, 7, 7);
        p.setBrush(QColor(isChecked() ? "#9ef5dc" : "#c3dce6"));
        p.drawEllipse(QPointF(isChecked() ? track.right() - 7 : track.left() + 7, track.center().y()), 5, 5);
        p.setPen(QColor("#d2eee9"));
        p.drawText(rect().adjusted(44, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

private:
    void relabel() {
        setText(isChecked() ? "UTC" : "Local time");
        setToolTip(isChecked() ? "Times are in UTC. Click for this computer's time."
                               : "Times are this computer's time. Click for UTC.");
        updateGeometry();
        update();
    }
};
} // namespace pgn::ui
