#pragma once
#include <QAbstractButton>
#include <QApplication>
#include <QKeyEvent>
#include <QPointer>
#include <QVector>
#include <QWindow>
#include <algorithm>
#include <functional>

namespace pgn::ui {
// The large tabs from the keyboard: Ctrl+1 to Ctrl+9 in their order on the screen, Ctrl+Tab and Ctrl+Shift+Tab for the
// next and the one before. Each key does what a click on the tab does. No letter is ever taken: only Ctrl alone with a
// digit or Tab, in the main window, with nothing above the tab (a menu, a question, the first setup).
class TabKeys final : public QObject {
public:
    struct Tab {
        QPointer<QAbstractButton> button; // clicked; a tab whose button is not on the screen yet is given its own bar first
        std::function<bool()> current;
        QPointer<QAbstractButton> bar;    // the primary tab this one belongs to; empty when it is a primary tab itself
    };
    explicit TabKeys(QWidget* window) : QObject(window), window_(window) { qApp->installEventFilter(this); }
    void add(QAbstractButton* button, std::function<bool()> current, QAbstractButton* bar = nullptr)
    {
        tabs_.append({button, std::move(current), bar});
        if (bar && tabs_.size() <= 9) button->setToolTip((button->toolTip() + QStringLiteral(" Ctrl+%1").arg(tabs_.size())).trimmed());
    }
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress) return false;
        const auto* key = static_cast<QKeyEvent*>(event);
        const int step = key->key() == Qt::Key_Tab ? 1 : key->key() == Qt::Key_Backtab ? -1 : 0, number = step ? 0 : digit(*key);
        const auto held = key->modifiers() & ~Qt::KeypadModifier;
        if ((!step && !number) || !(held == Qt::ControlModifier || (step && held == (Qt::ControlModifier | Qt::ShiftModifier)))) return false;
        if (!ours(watched)) return false;
        // Qt asks first whether the key is wanted; then the key itself comes.
        if (event->type() == QEvent::ShortcutOverride) { event->accept(); return true; }
        if (!key->isAutoRepeat()) step ? move(held.testFlag(Qt::ShiftModifier) ? -1 : 1) : open(number - 1);
        return true;
    }

private:
    // The row of digits: on a French keyboard its keys write & é " without Shift, so the key itself is read, not its letter.
    static int digit(const QKeyEvent& key)
    {
        if (key.key() >= Qt::Key_1 && key.key() <= Qt::Key_9) return key.key() - Qt::Key_0;
#ifdef Q_OS_WIN
        const auto code = key.nativeVirtualKey();
        return code >= '1' && code <= '9' ? int(code - '0') : 0;
#else
        const auto code = key.nativeScanCode(); // evdev under X11 and Wayland
        return code >= 10 && code <= 18 ? int(code - 9) : 0;
#endif
    }
    bool ours(QObject* watched) const
    {
        if (QApplication::activeModalWidget() || QApplication::activePopupWidget()) return false;
        if (auto* widget = qobject_cast<QWidget*>(watched)) return widget->window() == window_;
        return watched && watched == window_->windowHandle();
    }
    // What a click would meet: a page laid over the window keeps its tabs out of reach of the keys too.
    bool reachable(const QAbstractButton* button) const
    {
        if (!button || !button->isVisible() || !button->isEnabled()) return false;
        auto* met = window_->childAt(button->mapTo(window_, button->rect().center()));
        return met && (met == button || button->isAncestorOf(met));
    }
    void open(int index)
    {
        if (index >= tabs_.size()) return;
        const auto tab = tabs_[index];
        if (tab.bar) {
            if (!reachable(tab.bar)) return;
            if (!tab.bar->isChecked()) tab.bar->click();
            if (tab.button && tab.button->isEnabled()) tab.button->click();
        } else if (reachable(tab.button)) tab.button->click();
    }
    void move(int step)
    {
        const auto count = int(tabs_.size());
        const auto at = int(std::find_if(tabs_.begin(), tabs_.end(), [](const Tab& tab) { return tab.current && tab.current(); }) - tabs_.begin());
        if (count) open(at == count ? 0 : (at + step + count) % count);
    }
    QWidget* window_;
    QVector<Tab> tabs_;
};
} // namespace pgn::ui
