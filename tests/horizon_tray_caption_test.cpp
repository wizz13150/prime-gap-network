// Offscreen only. No shell icon, native frame or system pointer is needed here.
#include "ui/horizon_tray.h"
#include "ui/render/horizon_native_frame.h"
#include <QHBoxLayout>
#include <QKeyEvent>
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
    // One monitor to the left, with invisible frame offsets; all inputs before scale are physical.
    const QPoint frame(-1920, -180);
    const auto normal = HorizonTrayCaptionRect({1070, 8, 138, 30}, frame, frame + QPoint(8, 2),
                                               1200, 1, 36, 8, 350);
    require(normal == QRect(1016, 6, 46, 30), "the button starts after the resize border and ends before Minimise");
    const auto zoomed = HorizonTrayCaptionRect({1605, 12, 207, 45}, frame, frame + QPoint(12, 12),
                                               1200, 1.5, 30, 0, 350);
    require(zoomed == QRect(1016, 0, 46, 30), "maximised at 150 percent with negative monitor coordinates");
    const auto partial = HorizonTrayCaptionRect({1327, 0, 173, 41}, {}, {}, 1200, 1.25, 30, 9, 350);
    require(partial.top() == 8 && partial.bottom() == 29 && partial.right() == 1060,
            "at 125 percent, round inwards from the controls, top resize band and content");
    const auto at = [](QRect buttons, int safe, int title) {
        return HorizonTrayCaptionRect(buttons, {}, {}, 1200, 1, safe, 8, title);
    };
    require(at({}, 32, 350).isEmpty(), "missing caption bounds use the top bar");
    require(at({1062, 0, 138, 32}, 0, 350).isEmpty(), "no safe margin keeps the top bar");
    require(at({1062, 0, 138, 32}, 32, 1020).isEmpty(), "a long title wins");
    require(at({200, 0, 138, 32}, 32, 100).isEmpty(), "old bounds during resize are not a placement");
    require(at({1062, 20, 138, 32}, 32, 350).isEmpty(), "insufficient height never overlaps the content");
}

static void placement()
{
    QMainWindow host;
    auto* bar = new QWidget;
    auto* top = new QHBoxLayout(bar);
    host.setCentralWidget(bar);
    host.setContentsMargins(0, 32, 0, 0);
    auto* button = new QToolButton;
    button->setFixedSize(34, 30);
    button->setIcon(pgn::ui::hideIcon());
    button->setToolTip(pgn::ui::hideTip());
    button->setFocusPolicy(Qt::StrongFocus);
    const auto originalIcon = button->icon().cacheKey();
    int clicks = 0;
    QObject::connect(button, &QToolButton::clicked, &host, [&] { ++clicks; });
    HorizonTrayPlacement placement;
    placement.attach(button, top);
    host.resize(800, 360);
    host.show();
    QApplication::processEvents();
    button->setFocus();
    const QRect target(616, 8, 46, 24);
    for (int i = 0; i < 2; ++i) {
        placement.place(&host, target);
        require(placement.current(&host) == target && button->parentWidget() == &host && top->indexOf(button) < 0,
                "move the actual button into the reserved band, outside the layout");
        require(button->toolTip() == pgn::ui::hideTip() && button->hasFocus(), "tooltip and keyboard focus survive");
        const auto line = button->icon().pixmap(button->iconSize()).toImage();
        require(!line.isNull() && line.pixelColor(line.width()/2, line.height()/2).alpha() == 0 &&
                line.pixelColor(line.width()/2, line.height()*6/7).alpha() > 0, "the line is below the centre");
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(button, &press);
        QApplication::sendEvent(button, &release);
        require(clicks == i+1, "one keyboard activation, one original action");
        placement.place(&host, {});
        require(top->count() == 1 && top->indexOf(button) == 0 && button->parentWidget() == bar &&
                button->size() == QSize(34, 30) && button->icon().cacheKey() == originalIcon && button->hasFocus(),
                "one original button returns to the bar with its icon, size and focus");
    }
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    require(app.platformName() == "offscreen", "run this test with -platform offscreen");
    geometry();
    placement();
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
    require(top->count() == 1 && top->indexOf(button) == 0 && !button->icon().isNull(),
            "the original button remains available in the fallback bar");
    std::puts("PASS tray caption: DPI geometry, focus, single action, no-tray fallback");
}
