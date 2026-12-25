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
#include <QSet>
#include <QTimer>
#include <QWidget>
#include <functional>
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

// Every window of Horizon wears the same dark frame: installed once on the application, it follows the main window, the
// first-start window, each dialog and each message box, today's and tomorrow's. The Network window kept a white title bar
// because only two windows had been named here (Alex, 25 Dec 2026). Menus, tooltips and frameless tools have no frame.
class HorizonNativeFrameTheme final : public QObject {
public:
    explicit HorizonNativeFrameTheme(QObject* scope) : QObject(scope) { scope->installEventFilter(this); }
    std::function<void(QWidget*)> opening;  // told of each framed window just before its first image
    static bool framed(const QWidget* window)
    {
        const auto type = window->windowType();
        return window->isWindow() && (type == Qt::Window || type == Qt::Dialog) && !(window->windowFlags() & Qt::FramelessWindowHint);
    }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Show:
        case QEvent::WinIdChange:
        case QEvent::WindowActivate:
        case QEvent::WindowStateChange:
            if (watched->isWidgetType() && framed(static_cast<QWidget*>(watched))) follow(static_cast<QWidget*>(watched), event->type() == QEvent::Show);
            break;
        default:
            break;
        }
        return QObject::eventFilter(watched, event);
    }
private:
    void follow(QWidget* window, bool first)
    {
        if (first && opening) opening(window);
        // Qt says "show" just before Windows draws the frame: dark from its first image, never a white flash.
        if (first && window->internalWinId()) ApplyFrontierNativeFrame(window);
        if (pending_.contains(window)) return;
        pending_.insert(window);
        QTimer::singleShot(0, this, [this, window, alive = QPointer<QWidget>(window)] {
            pending_.remove(window);
            if (alive && alive->internalWinId()) ApplyFrontierNativeFrame(alive);
        });
    }
    QSet<QWidget*> pending_;
};

// Place of a fourth caption button, left of Minimise. Every value is in physical pixels; buttons is relative to the frame.
inline QRect HorizonTitleButtonRect(QRect buttons, QRect frame, QRect client, int titleReserve)
{
    if (!buttons.isValid() || !frame.isValid() || !client.isValid()) return {};
    const int width = buttons.width() / 3;
    buttons.translate(frame.topLeft());
    // The caption sits above the client area. When maximised, the frame starts outside the screen, the buttons do not.
    const int height = qMin(buttons.bottom() + 1, client.top()) - buttons.top();
    const int left = buttons.left() - width;
    if (width < 24 || width > 200 || height < 14 || height > 160 || qAbs(buttons.right() - client.right()) > 40
        || left < client.left() + titleReserve)
        return {};
    return QRect(left, buttons.top(), width, height);
}

// The look of the button laid on the title bar: its ground is the title bar itself. Alpha 2 of 255 cannot be seen and still
// receives the pointer: a fully clear pixel would let the click through. Never an alpha of 1 here: a style sheet reads it
// as 100 percent, and the button was a white square (Alex, 22 Dec 2026).
inline void HorizonTitleButtonLook(QToolButton* button)
{
    button->setAttribute(Qt::WA_TranslucentBackground);
    button->setStyleSheet("QToolButton{border:0;border-radius:0;padding:0;background:rgba(255,255,255,2);}"
                          "QToolButton:hover{background:rgba(255,255,255,28);}QToolButton:pressed{background:rgba(255,255,255,18);}"
                          "QToolTip{background:#061b22;color:#e8fffb;border:1px solid #256573;padding:5px 9px;font:14px 'Segoe UI';}");
    QPixmap line(24, 24);
    line.setDevicePixelRatio(2);
    line.fill(Qt::transparent);
    QPainter painter(&line);
    painter.fillRect(QRectF(1, 9.5, 10, 1.5), QColor("#a0f4e3"));
    painter.end();
    button->setIcon(QIcon(line));
    button->setIconSize(QSize(12, 12));
}

// The main window keeps its own Windows title bar (theme, drag, Snap, system buttons). The hide button of the top bar is
// shown there by a small owned window laid on the caption; whenever it cannot be placed, the one in the top bar stays.
class HorizonMainWindow final : public QMainWindow {
public:
    void attachTrayButton(QToolButton* button, QHBoxLayout* bar)
    {
        bar->addWidget(button);
#ifdef Q_OS_WIN
        if (!button->isEnabled() || QGuiApplication::platformName() != "windows") return;
        button_ = button;
        title_ = new QToolButton(this);
        title_->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus);
        title_->setAttribute(Qt::WA_ShowWithoutActivating);
        title_->setObjectName("pgn-hide-to-tray-title");
        title_->setAccessibleName(button->accessibleName());
        title_->setToolTip(button->toolTip());
        title_->setFocusPolicy(Qt::NoFocus);
        title_->setMinimumSize(1, 1);
        HorizonTitleButtonLook(title_);
        connect(title_, &QToolButton::clicked, button, &QToolButton::click);
#endif
    }
    bool trayButtonInTitle() const { return title_ && title_->isVisible(); }

#ifdef Q_OS_WIN
protected:
    bool event(QEvent* event) override
    {
        const auto type = event->type();
        const bool handled = QMainWindow::event(event);
        if (!title_) return handled;
        switch (type) {
        case QEvent::Move:
            place(); // Follows the drag without a frame of delay.
            break;
        case QEvent::Hide:
        case QEvent::Close:
            if (!isVisible()) title_->hide();
            break;
        case QEvent::Show:
        case QEvent::Resize:
        case QEvent::WinIdChange:
        case QEvent::WindowActivate:
        case QEvent::WindowStateChange:
        case QEvent::WindowTitleChange:
        case QEvent::DevicePixelRatioChange:
            QTimer::singleShot(0, this, [this] { place(); });
            break;
        default:
            break;
        }
        return handled;
    }

private:
    void place()
    {
        if (!title_ || !button_) return;
        const QRect target = captionRect();
        if (target.isValid()) {
            const auto handle = reinterpret_cast<HWND>(title_->winId());
            SetWindowPos(handle, nullptr, target.x(), target.y(), target.width(), target.height(),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
            if (!title_->isVisible()) {
                title_->show();
                SetWindowPos(handle, nullptr, target.x(), target.y(), target.width(), target.height(),
                             SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
            }
        } else if (title_->isVisible()) {
            title_->hide();
        }
        // Exactly one of the two is offered. A hidden or minimised window keeps its last choice.
        if (isVisible() && !isMinimized()) button_->setVisible(!target.isValid());
    }

    QRect captionRect() const
    {
        if (!isVisible() || isMinimized() || isFullScreen() || isRightToLeft()) return {};
        const auto handle = reinterpret_cast<HWND>(internalWinId());
        if (!handle || !IsWindowVisible(handle) || IsIconic(handle)) return {};
        using GetAttribute = HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD);
        static QLibrary dwm(QStringLiteral("dwmapi"));
        static const auto attribute = reinterpret_cast<GetAttribute>(dwm.resolve("DwmGetWindowAttribute"));
        constexpr DWORD captionButtonBounds = 5; // DWMWA_CAPTION_BUTTON_BOUNDS
        RECT bounds{}, frame{}, client{};
        POINT origin{};
        if (!attribute || FAILED(attribute(handle, captionButtonBounds, &bounds, sizeof(bounds))) ||
            !GetWindowRect(handle, &frame) || !GetClientRect(handle, &client) || !ClientToScreen(handle, &origin))
            return {};
        const auto rect = [](const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); };
        const int reserve = qCeil((fontMetrics().horizontalAdvance(windowTitle()) + 64) * devicePixelRatioF());
        return HorizonTitleButtonRect(rect(bounds), rect(frame), QRect(origin.x, origin.y, client.right, client.bottom), reserve);
    }
    QPointer<QToolButton> button_;
#endif
private:
    QPointer<QToolButton> title_;
};
