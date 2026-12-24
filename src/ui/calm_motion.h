#pragma once
// One question for every animation of Horizon: may it move? No when Windows is set to show no animations
// (Settings, Accessibility, Visual effects). Qt's Windows style always answers 200 ms, so the setting itself is read.
// Called without windows.h, whose macros (near, far, small) would reach every screen that includes this file.
#include <QApplication>
#include <QLibrary>
#include <QStyle>

namespace pgn::ui {
inline bool calmMotion()
{
    if (QApplication::style()->styleHint(QStyle::SH_Widget_Animation_Duration) == 0) return true;
#ifdef Q_OS_WIN
    using Ask = int(__stdcall*)(unsigned, unsigned, void*, unsigned);
    static const auto ask = reinterpret_cast<Ask>(QLibrary::resolve(QStringLiteral("user32"), "SystemParametersInfoW"));
    constexpr unsigned ClientAreaAnimation = 0x1042;  // SPI_GETCLIENTAREAANIMATION
    int shown = 1;
    return ask && ask(ClientAreaAnimation, 0, &shown, 0) && !shown;
#else
    return false;
#endif
}
}  // namespace pgn::ui
