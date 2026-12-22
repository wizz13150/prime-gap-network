// Offscreen only. No shell icon, native frame or system pointer is needed here.
#include "ui/horizon_tray.h"
#include "ui/render/horizon_native_frame.h"
#include <QHBoxLayout>
#include <QImage>
#include <QMainWindow>
#include <cstdio>
#include <cstdlib>

static void require(bool ok, const char* message)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", message);
    std::exit(1);
}

static void geometry()
{
    // Values read on a real Windows 11 window, 22 Dec 2026: frame 1216x679, buttons 1063,0-1209,30.
    const QRect frame(-6000, 200, 1216, 679), client(-5992, 231, 1200, 640), buttons(1063, 0, 146, 30);
    require(HorizonTitleButtonRect(buttons, frame, client, 350) == QRect(-4985, 200, 48, 30), "left of Minimise, same height");
    // Maximised at 150 percent on a monitor at the left: the frame starts 12 pixels outside the screen.
    require(HorizonTitleButtonRect({2695, 12, 207, 45}, {-2892, -12, 2904, 1644}, {-2880, 45, 2880, 1575}, 500)
            == QRect(-266, 0, 69, 45), "maximised, negative coordinates");
    require(HorizonTitleButtonRect({}, frame, client, 350).isEmpty(), "no bounds, no button in the title");
    require(HorizonTitleButtonRect(buttons, frame, client, 1020).isEmpty(), "a long title wins");
    require(HorizonTitleButtonRect({200, 0, 146, 30}, frame, client, 100).isEmpty(), "old bounds during a resize are refused");
    require(HorizonTitleButtonRect(buttons, frame, {-5992, 205, 1200, 640}, 350).isEmpty(), "never over the content");
}

static void look()
{
    QToolButton button;
    HorizonTitleButtonLook(&button);
    button.setFixedSize(48, 30);
    QImage drawn(48, 30, QImage::Format_ARGB32);
    drawn.fill(Qt::transparent);
    button.render(&drawn, {}, {}, QWidget::DrawChildren);
    const int ground = qAlpha(drawn.pixel(3, 3));
    std::printf("title button ground: alpha %d of 255\n", ground);
    require(ground >= 1 && ground <= 4, "the ground of the title button is the title bar, and still takes the pointer");
    int bright = 0;
    for (int y = 0; y < 30; ++y) for (int x = 0; x < 48; ++x) bright += qAlpha(drawn.pixel(x, y)) > 150;
    require(bright >= 8 && bright <= 60, "only its low line is drawn");
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    require(app.platformName() == "offscreen", "run this test with -platform offscreen");
    geometry();
    look();
    HorizonMainWindow host;
    auto* bar = new QWidget;
    auto* top = new QHBoxLayout(bar);
    host.setCentralWidget(bar);
    pgn::ui::HorizonTray tray(&host, [] { return QJsonObject{}; });
    auto* button = tray.hideButton();
    host.attachTrayButton(button, top);
    host.show();
    QApplication::processEvents();
    tray.hideToTray();
    require(host.isVisible(), "without a notification area the hide action keeps the window visible");
    require(button->accessibleName() == "Hide beside the clock", "the tray button has a name even when drawn as a low line");
    require(button->focusPolicy() == Qt::StrongFocus, "the tray button stays in the keyboard focus chain");
    require(!button->isEnabled() && !tray.icon(), "no tray cannot hide Horizon");
    require(!host.trayButtonInTitle(), "nothing is laid on the title without a notification area");
    require(top->count() == 1 && top->indexOf(button) == 0 && !button->icon().isNull(),
            "the original button remains available in the fallback bar");
    std::puts("PASS tray caption: geometry, no-tray fallback");
}
