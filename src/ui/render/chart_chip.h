#pragma once
#include <QPushButton>

namespace pgn::ui {
// A small rounded button of a chart's toolbar, readable at 12 px: the periods (1 h, 24 h, 7 d, All) of every chart.
class ChartChip final : public QPushButton {
public:
    explicit ChartChip(const QString& text, bool checkable = true) : QPushButton(text) {
        setCheckable(checkable);setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::TabFocus);
        setStyleSheet(
            "QPushButton{font:12px 'Segoe UI';min-height:0;min-width:0;padding:3px 11px;margin:0;border:1px solid #17434d;"
            "border-radius:11px;background:transparent;color:#9fc4c4;}"
            "QPushButton:hover{border-color:#256573;color:#e8fffb;}"
            "QPushButton:checked{background:#0a2830;border-color:#69efc5;color:#e8fffb;}"
            "QPushButton:disabled{border-color:#12343d;color:#6f9296;}");
    }
};
} // namespace pgn::ui
