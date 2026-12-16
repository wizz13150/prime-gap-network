#pragma once
#include "ui/render/pill_switch.h"
#include <QSettings>

namespace pgn::ui {
// Local time or UTC for the times written in a chart (Alex, 10 Dec 2026: "l'heure de l'utilisateur… un switch comme
// sous Light Mode"). Unchecked = this computer's time, the default; checked = UTC. The choice is kept on this computer
// and shared by every chart.
class TimeZoneSwitch final : public PillSwitch {
public:
    explicit TimeZoneSwitch(QWidget* parent = nullptr) : PillSwitch(parent) {
        setObjectName("pgn-chart-time-zone-switch");
        setChecked(QSettings().value("display/chartTimesUtc", false).toBool());
        relabel();
        connect(this, &QCheckBox::toggled, this, [this](bool utc) {
            QSettings().setValue("display/chartTimesUtc", utc);
            relabel();
        });
    }

protected:
    QString widestLabel() const override { return "Local time"; }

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
