#include "ui/startup_window.h"

#include <QElapsedTimer>
#include <QPainter>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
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

// The mockup's motion(): the height of the step reached, at once, and a breath that starts again with each step.
struct Climb {
    int step{};
    QElapsedTimer since;
    Climb() { since.start(); }
    qreal height() const { return StartupPicture::stage(step); }
    void reach(int to) { if (step == std::exchange(step, to)) return; since.restart(); }
    qreal breathing() const { return .5 + .5 * std::sin(2 * M_PI * since.elapsed() / 1000.); }
};
// CSS ease-in, for the card that leaves.
QEasingCurve easeIn() { QEasingCurve curve(QEasingCurve::BezierSpline); curve.addCubicBezierSegment({.42, 0}, {1, 1}, {1, 1}); return curve; }
QRectF waterOf(const QRect& place)
{
    return {qreal(place.x() + StartupPicture::Margin), place.y() + StartupPicture::Margin + StartupPicture::Water, qreal(StartupPicture::Width), 1};
}

#ifdef Q_OS_WIN
class ThreadedScreen final : public StartupScreen {
    std::mutex guard_;
    std::condition_variable changed_;
    StartupPicture picture_;
    int step_{};
    bool leaving_{};
    QRect edge_;
    std::thread thread_;

    static void draw(HWND window, POINT at, SIZE size, HDC memory, QImage& image, const StartupPicture& picture, const Climb& climb, BYTE opacity)
    {
        image.fill(Qt::transparent);
        {
            QPainter p(&image);
            p.translate(StartupPicture::Margin, StartupPicture::Margin);
            picture.paint(p, climb.height(), climb.breathing());
        }
        GdiFlush();
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
        UpdateLayeredWindow(window, nullptr, &at, &size, memory, &origin, 0, &blend, ULW_ALPHA);
    }

    // The waterline on its way: a window of its own, over Horizon, one colour from end to end.
    struct Line {
        HWND window{};
        HDC memory{};
        HBITMAP bitmap{};
        HGDIOBJ previous{};
        quint32* pixels{};
        SIZE size{};
        ~Line()
        {
            if (memory && previous) SelectObject(memory, previous);
            if (bitmap) DeleteObject(bitmap);
            if (memory) DeleteDC(memory);
            if (window) DestroyWindow(window);
        }
        bool open(int width, int height)
        {
            size = {width, height};
            window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST, L"Static", L"",
                WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            void* bits{};
            memory = CreateCompatibleDC(nullptr);
            bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!window || !memory || !bitmap || !bits) return false;
            previous = SelectObject(memory, bitmap);
            pixels = static_cast<quint32*>(bits);
            return true;
        }
        void draw(const QRectF& at, const QColor& color, qreal ratio)
        {
            std::fill_n(pixels, size_t(size.cx) * size_t(size.cy), quint32(color.rgba()));
            GdiFlush();
            POINT place{LONG(std::lround(at.x() * ratio)), LONG(std::lround(at.y() * ratio))}, origin{};
            SIZE now{std::clamp(LONG(std::lround(at.width() * ratio)), LONG(1), size.cx), size.cy};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            UpdateLayeredWindow(window, nullptr, &place, &now, memory, &origin, 0, &blend, ULW_ALPHA);
            if (!IsWindowVisible(window)) ShowWindow(window, SW_SHOWNOACTIVATE);
        }
    };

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
            const auto fade = easeIn();
            bool shown = false;
            QRect edge;
            std::unique_ptr<Line> line;
            for (;;) {
                StartupPicture picture;
                {
                    std::unique_lock lock(guard_);
                    if (shown) changed_.wait_for(lock, std::chrono::milliseconds(leave.isValid() ? 8 : Frame), [this, &leave] { return leaving_ && !leave.isValid(); });
                    else changed_.wait(lock, [this] { return leaving_ || !picture_.words.isNull(); });
                    picture = picture_;
                    climb.reach(step_);
                    if (leaving_ && !leave.isValid()) { leave.start(); edge = edge_; }
                }
                // Horizon is up by now: what leaves is seen over it.
                if (leave.isValid() && !edge.isEmpty() && !line) {
                    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    line = std::make_unique<Line>();
                    const int width = int(std::ceil(std::max(place.width(), edge.width()) * ratio)), height = std::max(1, int(std::lround(StartupTravel::Thick * ratio)));
                    if (!line->open(width, height)) edge = {};
                }
                MSG message;
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
                const qreal past = leave.isValid() ? leave.elapsed() : 0, gone = std::min(1., past / Leave);
                if (line && !edge.isEmpty()) {
                    const StartupTravel travel{waterOf(place), edge};
                    const qreal u = std::min(1., past / StartupTravel::Ms);
                    line->draw(travel.line(u), StartupTravel::color(u), ratio);
                }
                if (gone >= 1 && (edge.isEmpty() || past >= StartupTravel::Ms)) break;
                draw(window, at, size, memory, image, picture, climb, BYTE(std::lround(255 * (1 - motion::eased(fade, gone)))));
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
        leave({});
        thread_.join();
    }
    void leave(const QRect& edge) override
    {
        { const std::lock_guard lock(guard_); if (!leaving_) edge_ = edge; leaving_ = true; }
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
            p.translate(StartupPicture::Margin, StartupPicture::Margin);
            picture.paint(p, climb.height(), climb.breathing());
        }
    } window_;
    struct Line final : QWidget {
        StartupTravel travel;
        QElapsedTimer since;
        QTimer frames;
        Line() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint)
        {
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_ShowWithoutActivating);
            QObject::connect(&frames, &QTimer::timeout, this, [this] { step(); });
        }
        void go(const StartupTravel& way) { travel = way; since.start(); step(); show(); frames.start(16); }
        void step()
        {
            const qreal u = since.elapsed() / qreal(StartupTravel::Ms);
            if (u >= 1) { frames.stop(); hide(); return; }
            setGeometry(travel.line(u).toRect());
            update();
        }
        void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), StartupTravel::color(since.elapsed() / qreal(StartupTravel::Ms))); }
    } line_;
public:
    explicit WidgetScreen(const QRect& place) { window_.setGeometry(place); }
    void show(const StartupPicture& picture, int step) override
    {
        window_.picture = picture;
        window_.climb.reach(step);
        window_.show();
        window_.repaint();
    }
    void leave(const QRect& edge) override
    {
        if (!edge.isEmpty() && window_.isVisible())
            line_.go({waterOf(window_.geometry()), edge});
        window_.frames.stop();
        window_.hide();
    }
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
