#pragma once

#include "ui/render/network_status_label.h"

namespace gallery {

inline QString chainLabelStyle(const char* color)
{
    return QString("QLabel{color:%1;font:12px Consolas;padding:3px 8px;}").arg(color);
}

struct ChainFooter : QWidget {
    pgn::ui::NetworkStatusLabel label{"NETWORK · CONNECTING", this};
    pgn::ui::ChainCatchUpLine line{this, &label};

    ChainFooter()
    {
        resize(1100, 34);
        label.setGeometry(12, 4, 900, 26);
    }

    void read(const char* height, const char* state, bool busy, qint64 tip)
    {
        label.setStyleSheet(chainLabelStyle(busy ? "#8dccff" : "#69efc5"));
        label.setBusy(busy);
        label.setHead(height, state, tip);
    }
};

}  // namespace gallery
