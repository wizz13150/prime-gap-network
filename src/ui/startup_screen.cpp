#include "ui/startup_window.h"

#include <QElapsedTimer>
#include <QPainter>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <condition_variable>
#include <mutex>
#include <thread>
#include <windows.h>
#else
#include <QTimer>
#include <QWidget>
#endif

namespace pgn::ui {
namespace {
constexpr int Frame = 33, Leave = 150;    // Milliseconds.
constexpr qreal Rise = 420;

// Where the mark is between the step it left and the one it reached.
struct Climb {
    qreal from{}, to{};
    QElapsedTimer since, breath;
    Climb() { since.start(); breath.start(); }
    qreal height() const { return from + (to - from) * motion::soft(since.elapsed() / Rise); }
    void reach(int step) { if (step == to) return; from = height(); to = step; since.restart(); }
    qreal breathing() const { return .5 + .5 * std::sin(2 * M_PI * breath.elapsed() / 1000.); }
};

#ifdef Q_OS_WIN
class ThreadedScreen final : public StartupScreen {
    std::mutex guard_;
    std::condition_variable changed_;
    StartupPicture picture_;
    int step_{};
    bool leaving_{};
    std::thread thread_;

    static void draw(HWND window, POINT at, SIZE size, HDC memory, QImage& image, const StartupPicture& picture, const Climb& climb, BYTE opacity)
    {
        image.fill(Qt::transparent);
        {
            QPainter p(&image);
            picture.paint(p, climb.height(), climb.breathing());
        }
        GdiFlush();
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
        UpdateLayeredWindow(window, nullptr, &at, &size, memory, &origin, 0, &blend, ULW_ALPHA);
    }

    void run(QRect place, qreal ratio)
    {
        const SIZE size{LONG(std::lround(place.width() * ratio)), LONG(std::lround(place.height() * ratio))};
        const POINT at{LONG(std::lround(place.x() * ratio)), LONG(std::lround(place.y() * ratio))};
        const HWND window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"Static",
            L"Starting PGN Horizon", WS_POPUP, at.x, at.y, size.cx, size.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) return;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void* bits{};
        const HDC memory = CreateCompatibleDC(nullptr);
        const HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (memory && bitmap && bits) {
            const auto previous = SelectObject(memory, bitmap);
            QImage image(static_cast<uchar*>(bits), size.cx, size.cy, size.cx * 4, QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(ratio);
            Climb climb;
            QElapsedTimer leave;
            bool shown = false;
            for (;;) {
                StartupPicture picture;
                {
                    std::unique_lock lock(guard_);
                    if (shown) changed_.wait_for(lock, std::chrono::milliseconds(Frame));
                    else changed_.wait(lock, [this] { return leaving_ || !picture_.words.isNull(); });
                    picture = picture_;
                    climb.reach(step_);
                    if (leaving_ && !leave.isValid()) leave.start();
                }
                MSG message;
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
                const qreal gone = leave.isValid() ? std::min(1., leave.elapsed() / qreal(Leave)) : 0;
                if (gone >= 1) break;
                draw(window, at, size, memory, image, picture, climb, BYTE(std::lround(255 * (1 - gone))));
                if (!std::exchange(shown, true)) ShowWindow(window, SW_SHOWNOACTIVATE);
            }
            SelectObject(memory, previous);
        }
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        DestroyWindow(window);
    }

public:
    ThreadedScreen(const QRect& place, qreal ratio) : thread_([this, place, ratio] { run(place, ratio); }) {}
    ~ThreadedScreen() override
    {
        leave();
        thread_.join();
    }
    void leave() override
    {
        { const std::lock_guard lock(guard_); leaving_ = true; }
        changed_.notify_one();
    }
    void show(const StartupPicture& picture, int step) override
    {
        { const std::lock_guard lock(guard_); picture_ = picture; step_ = step; }
        changed_.notify_one();
    }
};
#else
class WidgetScreen final : public StartupScreen {
    struct Window final : QWidget {
        StartupPicture picture;
        Climb climb;
        QTimer frames;
        Window() : QWidget(nullptr, Qt::SplashScreen | Qt::FramelessWindowHint)
        {
            setAttribute(Qt::WA_TranslucentBackground);
            setWindowTitle(QStringLiteral("Starting PGN Horizon"));
            QObject::connect(&frames, &QTimer::timeout, this, [this] { update(); });
            frames.start(Frame);
        }
        void paintEvent(QPaintEvent*) override
        {
            QPainter p(this);
            picture.paint(p, climb.height(), climb.breathing());
        }
    } window_;
public:
    explicit WidgetScreen(const QRect& place) { window_.setGeometry(place); }
    void show(const StartupPicture& picture, int step) override
    {
        window_.picture = picture;
        window_.climb.reach(step);
        window_.show();
        window_.repaint();
    }
    void leave() override { window_.frames.stop(); window_.hide(); }
};
#endif
}

std::unique_ptr<StartupScreen> StartupScreen::open(const QRect& place, [[maybe_unused]] qreal ratio)
{
#ifdef Q_OS_WIN
    return std::make_unique<ThreadedScreen>(place, ratio);
#else
    return std::make_unique<WidgetScreen>(place);
#endif
}
}
