#pragma once

#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QPainter>
#include <QToolButton>
#include <QWindow>
#include <QtMath>
#include <QLibrary>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

// Native frame implementation extracted from Horizon frontier/main.cpp.
// Keep native snap, sizing, system buttons and accessibility behavior.
inline void ApplyFrontierNativeFrame(QWidget* window)
{
#ifdef Q_OS_WIN
    if (!window) return;
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    // A recreated native window can lose its shell icon while Qt still owns
    // a non-null QIcon. Repair that exact HWND from our compiled PE resource.
    struct AppIcons {
        HICON small=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),0));
        HICON large=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,GetSystemMetrics(SM_CXICON),GetSystemMetrics(SM_CYICON),0));
        ~AppIcons(){if(small)DestroyIcon(small);if(large)DestroyIcon(large);}
    };
    static AppIcons icons;
    if(!SendMessageW(handle,WM_GETICON,ICON_SMALL,0)&&icons.small)SendMessageW(handle,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icons.small));
    if(!SendMessageW(handle,WM_GETICON,ICON_BIG,0)&&icons.large)SendMessageW(handle,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(icons.large));
    window->setProperty("pgn_native_small_icon",bool(SendMessageW(handle,WM_GETICON,ICON_SMALL,0)));
    window->setProperty("pgn_native_large_icon",bool(SendMessageW(handle,WM_GETICON,ICON_BIG,0)));
    QLibrary dwm(QStringLiteral("dwmapi"));
    using SetWindowAttribute = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto setAttribute = reinterpret_cast<SetWindowAttribute>(
        dwm.resolve("DwmSetWindowAttribute"));
    if (!setAttribute) return;
    const BOOL dark = TRUE;
    constexpr DWORD useImmersiveDarkMode = 20;
    constexpr DWORD useImmersiveDarkModeLegacy = 19;
    if (FAILED(setAttribute(handle, useImmersiveDarkMode, &dark, sizeof(dark)))) {
        setAttribute(handle, useImmersiveDarkModeLegacy, &dark, sizeof(dark));
    }
    constexpr DWORD borderColorAttribute = 34;
    constexpr DWORD captionColorAttribute = 35;
    constexpr DWORD textColorAttribute = 36;
    const COLORREF border = RGB(23, 70, 83);
    const COLORREF caption = RGB(1, 10, 15);
    const COLORREF text = RGB(219, 255, 249);
    setAttribute(handle, borderColorAttribute, &border, sizeof(border));
    setAttribute(handle, captionColorAttribute, &caption, sizeof(caption));
    setAttribute(handle, textColorAttribute, &text, sizeof(text));
    // Windows 10 (WIZZ, 22H2, 9 Dec 2026) applies the dark caption only where it next repaints the frame:
    // Alex saw a white title bar with only the title text dark. Make it recompute and repaint the whole frame
    // once per native window, then on every call repaint it (no geometry change, so no new Qt event).
    const auto frameKey = QByteArrayLiteral("pgn_dark_frame_hwnd");
    if (window->property(frameKey.constData()).toULongLong() != reinterpret_cast<quintptr>(handle)) {
        window->setProperty(frameKey.constData(), QVariant::fromValue<qulonglong>(reinterpret_cast<quintptr>(handle)));
        SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    RedrawWindow(handle, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
#else
    Q_UNUSED(window);
#endif
}

// QMainWindow adapters use Horizon's same lifecycle triggers without having
// to replace their own window class or any mining lifecycle behavior.
class HorizonNativeFrameTheme final : public QObject {
public:
    explicit HorizonNativeFrameTheme(QWidget* window) : QObject(window), window_(window)
    {
        window->installEventFilter(this);
        schedule();
    }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == window_) {
            switch (event->type()) {
            case QEvent::Show:
            case QEvent::WinIdChange:
            case QEvent::WindowActivate:
            case QEvent::WindowStateChange:
                schedule();
                break;
            default:
                break;
            }
        }
        return QObject::eventFilter(watched, event);
    }
private:
    void schedule()
    {
        if (pending_) return;
        pending_ = true;
        QTimer::singleShot(0, this, [this] {
            pending_ = false;
            if (window_) ApplyFrontierNativeFrame(window_);
        });
    }
    QPointer<QWidget> window_;
    bool pending_{};
};

// DWM reports a physical, window-relative rectangle. Qt lays out children in client DIPs.
inline QRect HorizonTrayCaptionRect(QRect buttons, QPoint frameOrigin, QPoint clientOrigin,
                                    int clientWidth, qreal scale, int safeTop, int resizeTop, int titleReserve)
{
    if (!buttons.isValid() || !(scale > 0) || safeTop <= 0 || clientWidth <= 0) return {};
    const auto offset = frameOrigin - clientOrigin;
    buttons.translate(offset);
    const int left = qFloor(buttons.x() / scale);
    const int width = qFloor(buttons.width() / (3 * scale));
    const int top = qCeil(qMax(0, qMax(buttons.y(), resizeTop + offset.y())) / scale);
    const int bottom = qMin(safeTop, qFloor((buttons.y() + buttons.height()) / scale));
    // Reject transient, mirrored or non-caption bounds instead of guessing a position.
    if (qAbs((buttons.x() + buttons.width()) / scale - clientWidth) > 16
        || width < 24 || width > 80 || left - width < titleReserve || bottom - top < 14 || bottom - top > 64)
        return {};
    return QRect(left - width, top, width, bottom - top);
}

// A single Qt control owns the tooltip, focus and existing hide action in both positions.
class HorizonTrayPlacement {
public:
    void attach(QToolButton* button, QHBoxLayout* bar)
    {
        button_ = button;
        bar_ = bar;
        icon_ = button->icon();
        iconSize_ = button->iconSize();
        size_ = button->size();
        style_ = button->styleSheet();
        bar_->addWidget(button);
    }

    void place(QWidget* host, const QRect& target)
    {
        if (!bar_ || !button_) return;
        const bool inTitle = button_->parentWidget() == host;
        const bool focused = button_->hasFocus();
        if (!target.isValid()) {
            if (!inTitle) return;
            button_->setParent(bar_->parentWidget());
            button_->setStyleSheet(style_);
            button_->setFixedSize(size_);
            button_->setIconSize(iconSize_);
            button_->setIcon(icon_);
            bar_->addWidget(button_);
        } else {
            if (inTitle && button_->geometry() == target) return;
            if (!inTitle) {
                bar_->removeWidget(button_);
                button_->setParent(host);
                button_->setStyleSheet(style_ + QStringLiteral(
                    "QToolButton#pgn-hide-to-tray{min-width:0;min-height:0;border:0;border-radius:0;padding:0;background:transparent;}"
                    "QToolButton#pgn-hide-to-tray:hover{background:#203740;}"
                    "QToolButton#pgn-hide-to-tray:pressed{background:#0d4948;}"
                    "QToolButton#pgn-hide-to-tray:focus{border:1px solid #69efc5;}"));
            }
            if (!inTitle || button_->size() != target.size()) {
                const QSize size(12, target.height() - 2);
                QPixmap line(size * 2);
                line.setDevicePixelRatio(2);
                line.fill(Qt::transparent);
                QPainter painter(&line);
                painter.fillRect(1, size.height() - 4, 10, 2, QColor("#a0f4e3"));
                painter.end();
                button_->setIcon(QIcon(line));
                button_->setIconSize(size);
                button_->setFixedSize(target.size());
            }
            button_->move(target.topLeft());
        }
        button_->show();
        if (focused) button_->setFocus(Qt::OtherFocusReason);
    }

    QRect current(QWidget* host) const
    {
        return button_ && button_->parentWidget() == host && button_->isVisible() ? button_->geometry() : QRect{};
    }
private:
    QPointer<QToolButton> button_;
    QPointer<QHBoxLayout> bar_;
    QIcon icon_;
    QSize iconSize_, size_;
    QString style_;
};

// Only the main Horizon window can extend into the title bar. Other windows keep their native frame.
class HorizonMainWindow final : public QMainWindow {
public:
    void attachTrayButton(QToolButton* button, QHBoxLayout* bar)
    {
        tray_.attach(button, bar);
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        if (!button->isEnabled() || QGuiApplication::platformName() != "windows" || isVisible()) return;
        setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea);
        setWindowFlag(Qt::ExpandedClientAreaHint);
#endif
    }

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
protected:
    bool event(QEvent* event) override
    {
        const auto type = event->type();
        const bool handled = QMainWindow::event(event);
        if (!pending_ && windowFlags().testFlag(Qt::ExpandedClientAreaHint)) {
            switch (type) {
            case QEvent::Show:
            case QEvent::Resize:
            case QEvent::LayoutRequest:
            case QEvent::WinIdChange:
            case QEvent::WindowStateChange:
            case QEvent::WindowTitleChange:
            case QEvent::SafeAreaMarginsChange:
            case QEvent::DevicePixelRatioChange:
                pending_ = true;
                QTimer::singleShot(0, this, [this] {
                    pending_ = false;
                    if (isVisible() && !isMinimized()) tray_.place(this, captionRect());
                });
                break;
            default:
                break;
            }
        }
        return handled;
    }

    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override
    {
        // Leave the system buttons, caption drag, double click, Snap and borders to Windows and Qt.
        const auto* msg = static_cast<MSG*>(message);
        if (msg && msg->message == WM_NCHITTEST && result && !pending_) {
            const QRect button = tray_.current(this);
            POINT point{static_cast<short>(LOWORD(msg->lParam)), static_cast<short>(HIWORD(msg->lParam))};
            if (button.isValid() && ScreenToClient(msg->hwnd, &point)) {
                const auto scale = devicePixelRatioF();
                if (button.contains(qFloor(point.x / scale), qFloor(point.y / scale)) && button == captionRect()) {
                    *result = HTCLIENT;
                    return true;
                }
            }
        }
        return QMainWindow::nativeEvent(type, message, result);
    }

private:
    QRect captionRect() const
    {
        if (!windowHandle() || !centralWidget() || isFullScreen() || isRightToLeft()) return {};
        const int safeTop = windowHandle()->safeAreaMargins().top();
        if (safeTop <= 0 || centralWidget()->geometry().top() < safeTop) return {};
        const auto handle = reinterpret_cast<HWND>(internalWinId());
        if (!handle || !IsWindowVisible(handle) || IsIconic(handle)) return {};

        using GetAttribute = HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD);
        using WindowDpi = UINT (WINAPI*)(HWND);
        using Metric = int (WINAPI*)(int, UINT);
        static QLibrary dwm(QStringLiteral("dwmapi")), user(QStringLiteral("user32"));
        static const auto attribute = reinterpret_cast<GetAttribute>(dwm.resolve("DwmGetWindowAttribute"));
        static const auto dpiFor = reinterpret_cast<WindowDpi>(user.resolve("GetDpiForWindow"));
        static const auto metric = reinterpret_cast<Metric>(user.resolve("GetSystemMetricsForDpi"));
        if (!attribute || !dpiFor || !metric) return {};
        constexpr DWORD captionButtonBounds = 5; // DWMWA_CAPTION_BUTTON_BOUNDS
        RECT bounds{}, frame{}, client{};
        POINT origin{};
        if (FAILED(attribute(handle, captionButtonBounds, &bounds, sizeof(bounds))) ||
            !GetWindowRect(handle, &frame) || !GetClientRect(handle, &client) || !ClientToScreen(handle, &origin))
            return {};
        const auto dpi = dpiFor(handle);
        const auto scale = windowHandle()->devicePixelRatio();
        if (!dpi || qAbs(client.right - width() * scale) > 1) return {};
        const int resizeTop = IsZoomed(handle) ? 0 : metric(SM_CYSIZEFRAME, dpi) + metric(SM_CXPADDEDBORDER, dpi);
        const int reserve = fontMetrics().horizontalAdvance(windowTitle()) + 64;
        return HorizonTrayCaptionRect(QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top),
                                      QPoint(frame.left, frame.top), QPoint(origin.x, origin.y),
                                      width(), scale, safeTop, resizeTop, reserve);
    }
    bool pending_{};
#endif
private:
    HorizonTrayPlacement tray_;
};
