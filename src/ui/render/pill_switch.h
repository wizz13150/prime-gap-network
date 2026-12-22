#pragma once
#include <QCheckBox>
#include <QPainter>

namespace pgn::ui {
// The wallet's switch: a rounded pill with a small track and its label (Alex, 10 Dec 2026: "un switch comme sous
// Light Mode"). Every on/off choice of a chart uses it, so that the wallet keeps a single switch (Alex, 16 Dec 2026:
// "tu m'as réinventé un bouton").
class PillSwitch : public QCheckBox {
public:
    explicit PillSwitch(QWidget* parent = nullptr) : QCheckBox(parent) {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(26);
    }
    QSize sizeHint() const override { return {fontMetrics().horizontalAdvance(widestLabel()) + 58, 26}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    // The longest text the switch may show, so that its width never changes when it is clicked.
    virtual QString widestLabel() const { return text(); }
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled()) p.setOpacity(0.55);
        p.setBrush(QColor(underMouse() ? "#122b33" : "#0c2027"));
        // The outline says on or off, never where the last click went (Alex, 22 Dec 2026).
        p.setPen(QPen(QColor(isChecked() ? "#90edda" : "#3e6973"), 1));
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
};
} // namespace pgn::ui
