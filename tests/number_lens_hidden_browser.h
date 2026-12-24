#pragma once
// The page of the Number Lens in the browser Horizon uses on Windows, without a window: the browser is held by a message-only
// window, so nothing can reach the screen, and mouse and keys go through its own test channel. Qt itself runs offscreen.
// The code of the tab is compiled here as it is; only the window it gives to the browser changes.
#include <QtConcurrent/QtConcurrent>
#include <QtWidgets/QtWidgets>
#include <windows.h>

class HiddenWidget : public QWidget {
public:
    using QWidget::QWidget;
    WId winId()
    {
        if (!hidden_) hidden_ = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        return WId(hidden_);
    }

private:
    HWND hidden_{};
};
#define QWidget HiddenWidget
#include "ui/number_lens_view.cpp"
#undef QWidget
#ifdef __MINGW32__
__CRT_UUID_DECL(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, 0x5c4889f0, 0x5ef6, 0x4c5a, 0x95, 0x2c, 0xd8, 0xf1, 0xb9, 0x2d, 0x05, 0x74)
#endif

namespace pgn::hidden_browser {
// The browser inside the surface, which the program itself never needs.
template <auto Member> struct Reach {
    friend ICoreWebView2* browser(audit3d::Surface& surface) { return surface.*Member; }
};
ICoreWebView2* browser(audit3d::Surface& surface);
template struct Reach<&audit3d::Surface::web_>;

inline audit3d::Surface* surfaceOf(HiddenWidget* view)
{
    for (auto* child : view->findChildren<::QWidget*>())
        if (auto* found = dynamic_cast<audit3d::Surface*>(child)) return found;
    return nullptr;
}
// Calls the browser and waits for its answer: a script, a picture, a press.
inline QString answer(const std::function<void(std::function<void(QString)>)>& ask)
{
    struct Wait { QString text; bool here = false; QEventLoop loop; };
    const auto wait = std::make_shared<Wait>();
    ask([wait](const QString& text) { wait->text = text; wait->here = true; wait->loop.quit(); });
    if (!wait->here) wait->loop.exec();
    return wait->text;
}
inline void command(audit3d::Surface& surface, const char* method, const QJsonObject& with)
{
    answer([&](std::function<void(QString)> done) {
        auto* web = browser(surface);
        if (!web) return done({});
        auto* callback = new audit3d::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([done](HRESULT, LPCWSTR json) { done(QString::fromWCharArray(json ? json : L"")); return S_OK; });
        const auto name = QString::fromLatin1(method).toStdWString(), text = QString::fromUtf8(QJsonDocument(with).toJson(QJsonDocument::Compact)).toStdWString();
        if (FAILED(web->CallDevToolsProtocolMethod(name.c_str(), text.c_str(), callback))) done({});
        callback->Release();
    });
}
inline QVariant evaluate(audit3d::Surface& surface, const QString& code)
{
    const auto json = answer([&](std::function<void(QString)> done) { surface.evaluate(code, std::move(done)); });
    return QJsonDocument::fromJson("[" + json.toUtf8() + "]").array().at(0).toVariant();
}
inline void press(audit3d::Surface& surface, const QPointF& at)
{
    for (const auto* type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
        const bool move = qstrcmp(type, "mouseMoved") == 0;
        command(surface, "Input.dispatchMouseEvent", {{"type", type}, {"x", at.x()}, {"y", at.y()}, {"button", move ? "none" : "left"}, {"clickCount", move ? 0 : 1}});
    }
}
inline void key(audit3d::Surface& surface, int code, Qt::KeyboardModifiers with, const QString& text)
{
    static const QHash<int, std::pair<const char*, int>> names{{Qt::Key_Tab, {"Tab", VK_TAB}}, {Qt::Key_Escape, {"Escape", VK_ESCAPE}}, {Qt::Key_Return, {"Enter", VK_RETURN}}, {Qt::Key_Down, {"ArrowDown", VK_DOWN}}};
    const auto named = names.value(code, {nullptr, code});
    QJsonObject event{{"windowsVirtualKeyCode", named.second}, {"key", named.first ? QString::fromLatin1(named.first) : text.isEmpty() ? QString(QChar(code)).toLower() : text},
                      {"code", named.first ? QString::fromLatin1(named.first) : QString()}, {"modifiers", with & Qt::ControlModifier ? 2 : 0}};
    auto down = event;
    down["type"] = text.isEmpty() ? "rawKeyDown" : "keyDown";
    if (!text.isEmpty()) down["text"] = text;
    if (code == Qt::Key_A && with & Qt::ControlModifier) down["commands"] = QJsonArray{"selectAll"};
    command(surface, "Input.dispatchKeyEvent", down);
    event["type"] = "keyUp";
    command(surface, "Input.dispatchKeyEvent", event);
}
}  // namespace pgn::hidden_browser
