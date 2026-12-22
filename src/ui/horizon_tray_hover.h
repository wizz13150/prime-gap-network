#pragma once
// The pointer on Horizon's own icon by the clock, as Windows itself reports it (Alex, 21 Dec 2026).
// The icon's place cannot answer that question: while the icon sits among the hidden icons, Windows gives the
// rectangle of the arrow "Show hidden icons" in its stead, and the card opened over the arrow.
#include <functional>

namespace pgn::ui {

// Calls hovered() for each pointer move Windows sends to the icon of this process. Safe to call again: it only
// attaches once, and attaches anew if Qt made its window again. False when there is no icon to listen to.
bool listenToTrayHover(std::function<void()> hovered);
void stopTrayHover();
// True only while the pointer is still on the notification area, next to where Windows last reported it on the icon.
// A slow PC handles the report late: by then the pointer may be anywhere, and the card must not open there.
bool trayPointerStillOnIcon();

}
