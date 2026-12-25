// The one look of every slider in Horizon: a thin teal line, a light handle.
#pragma once

#include <QString>

namespace pgn::ui {

inline QString sliderStyle()
{
    return QStringLiteral("QSlider::groove:horizontal{height:4px;background:#17434d;border-radius:2px}"
                          "QSlider::sub-page:horizontal{background:#69efc5;border-radius:2px}"
                          "QSlider::handle:horizontal{background:#e8fffb;width:12px;margin:-4px 0;border-radius:6px}"
                          "QSlider:focus{border:1px solid #e8fffb;border-radius:5px}");
}

}
