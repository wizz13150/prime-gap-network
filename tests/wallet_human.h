#pragma once
// A person at the window, for the walks through the Wallet: real mouse and key events on what is visible, nothing else.
// A click refuses a hidden, disabled or covered control, so a walk that passes is a path the user has.
#include "wallet/address_check.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTableWidget>
#include <QTabBar>
#include <QThread>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace human {
inline int checks = 0, clicks = 0, keys = 0, pictures = 0;
inline QString folder; // where the pictures go; empty: none
inline void need(bool good, const std::string& what)
{
    ++checks;
    if (!good) throw std::runtime_error(what);
}
inline void settle(int milliseconds = 40)
{
    QElapsedTimer clock;
    clock.start();
    do { QApplication::processEvents(QEventLoop::AllEvents, 10); QThread::msleep(2); } while (clock.elapsed() < milliseconds);
}
inline void until(const std::function<bool()>& done, int milliseconds, const std::string& what)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < milliseconds) settle(10);
    need(done(), what);
}
template <class T = QWidget> T* see(QWidget& root, const char* name)
{
    for (auto* found : root.findChildren<QWidget*>(name)) if (auto* it = dynamic_cast<T*>(found); it && found->isVisible()) return it;
    throw std::runtime_error(std::string("not on screen: ") + name);
}
inline bool visible(QWidget& root, const char* name)
{
    for (auto* found : root.findChildren<QWidget*>(name)) if (found->isVisible()) return true;
    return false;
}
inline void clickAt(QWidget* widget, QPoint at, Qt::MouseButton button = Qt::LeftButton, bool twice = false)
{
    if (!widget->isVisible() || !widget->isEnabled()) throw std::runtime_error("cannot be clicked: " + widget->objectName().toStdString());
    auto* window = widget->window();
    const auto place = widget->mapTo(window, at);
    auto* under = window->childAt(place);
    if (!window->rect().contains(place) || !(under == widget || (under && widget->isAncestorOf(under)) || (!under && window == widget)))
        throw std::runtime_error("covered or outside the window: " + widget->objectName().toStdString());
    if (auto* modal = QApplication::activeModalWidget(); modal && modal != window && !QApplication::activePopupWidget())
        throw std::runtime_error("a window is open in front of: " + widget->objectName().toStdString());
    ++clicks;
    if (!window->isActiveWindow()) { window->activateWindow(); QApplication::setActiveWindow(window); settle(5); }
    const auto screen = widget->mapToGlobal(at);
    const QPointer<QWidget> alive(widget);
    if (widget->focusPolicy() & Qt::ClickFocus) widget->setFocus(Qt::MouseFocusReason);
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
        if (type == QEvent::MouseButtonDblClick && !twice) break;
        if (!alive) break;
        QMouseEvent event(type, at, screen, button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    }
    settle();
}
// A box answers on its square and its words, not on the empty rest of its row.
inline void click(QWidget* widget) { clickAt(widget, qobject_cast<QCheckBox*>(widget) ? QPoint(10, widget->height() / 2) : widget->rect().center()); }
inline void click(QWidget& root, const char* name) { click(see(root, name)); }
inline void tab(QWidget& root, const QString& title)
{
    for (auto* bar : root.findChildren<QTabBar*>()) for (int i = 0; i < bar->count(); ++i)
        if (bar->isVisible() && bar->tabText(i) == title) return clickAt(bar, bar->tabRect(i).center());
    throw std::runtime_error("no tab " + title.toStdString());
}
// Keys go where they would: the popup in front, then the focused control.
inline bool shortcut(QWidget* target, int key, Qt::KeyboardModifiers modifiers)
{
    const QKeySequence typed(QKeyCombination(modifiers, Qt::Key(key)));
    for (auto* at = target; at; at = at->isWindow() ? nullptr : at->parentWidget())
        for (auto* one : at->findChildren<QShortcut*>(Qt::FindDirectChildrenOnly))
            if (one->isEnabled() && one->key() == typed) { emit one->activated(); return true; }
    return false;
}
inline void press(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier, const QString& text = {})
{
    ++keys;
    auto* target = QApplication::activePopupWidget() ? QApplication::activePopupWidget() : QApplication::focusWidget();
    if (!target) target = QApplication::activeModalWidget() ? QApplication::activeModalWidget() : QApplication::activeWindow();
    if (!target) throw std::runtime_error("no place for a key");
    const QPointer<QWidget> alive(target);
    // What a real keyboard does first: shortcuts get their chance.
    QKeyEvent early(QEvent::ShortcutOverride, key, modifiers, text);
    early.ignore();
    QApplication::sendEvent(target, &early);
    if (!early.isAccepted() && shortcut(target, key, modifiers)) { settle(); return; }
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        if (!alive) break;
        QKeyEvent event(type, key, modifiers, text);
        QApplication::sendEvent(target, &event);
    }
    settle(15);
}
inline void type(const QString& text)
{
    for (const auto letter : text) press(letter.toUpper().unicode() < 128 ? letter.toUpper().unicode() : 0, letter.isUpper() ? Qt::ShiftModifier : Qt::NoModifier, letter);
}
// The window as the user sees it, with the window or the list open in front of it.
inline void picture(QWidget& window, const QString& name)
{
    if (folder.isEmpty()) return;
    settle(80);
    QImage image(window.size(), QImage::Format_ARGB32);
    image.fill(QColor("#010b10"));
    window.render(&image);
    QPainter p(&image);
    for (auto* front : QApplication::topLevelWidgets()) {
        if (!front->isVisible() || front == &window || front->size().isEmpty()) continue;
        const bool popup = front->windowType() == Qt::Popup || front->windowType() == Qt::ToolTip;
        if (!popup) p.fillRect(image.rect(), QColor(0, 6, 10, 150));
        p.drawPixmap(popup ? window.mapFromGlobal(front->mapToGlobal(QPoint())) : QPoint((image.width() - front->width()) / 2, (image.height() - front->height()) / 2), front->grab());
    }
    p.end();
    need(image.save(QDir(folder).filePath(QString("%1-%2.png").arg(++pictures, 2, 10, QChar('0')).arg(name))), "picture saved");
}
// The other spelling of the same address, the one Core prints ("tpgnf…" for "tpgn1q…").
inline QString otherSpelling(const QString& address)
{
    const auto policy = pgn::core::PgnTestnetAddressPolicy();
    const auto& version = policy.keyhash_alias->version;
    auto bytes = QByteArray(reinterpret_cast<const char*>(version.data()), qsizetype(version.size())) + QByteArray::fromHex(pgn::wallet::addressScript(address, policy).sliced(4).toLatin1());
    bytes += QCryptographicHash::hash(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256), QCryptographicHash::Sha256).first(4);
    static const QByteArray alphabet("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz");
    QByteArray digits;
    for (const char byte : bytes) {
        int carry = quint8(byte);
        for (qsizetype i = digits.size() - 1; i >= 0; --i) { carry += 256 * digits[i]; digits[i] = char(carry % 58); carry /= 58; }
        while (carry) { digits.prepend(char(carry % 58)); carry /= 58; }
    }
    QString text;
    for (const char digit : digits) text += QChar(alphabet[digit]);
    return text;
}
// An address that is right on the testnet, made of a number: nobody owns it.
inline QString address(quint64 seed, const QByteArray& start = {}, const QByteArray& end = {})
{
    static const QByteArray letters("qpzry9x8gf2tvdw0s3jn54khce6mua7l");
    QByteArray body = QCryptographicHash::hash(QByteArray::number(seed), QCryptographicHash::Sha256).first(20);
    const auto spell = [&](const QByteArray& program) {
        QByteArray five(1, 0);
        int bits = 0;
        quint32 held = 0;
        for (const char byte : program) { held = (held << 8) | quint8(byte); bits += 8; while (bits >= 5) { bits -= 5; five.append(char((held >> bits) & 31)); } }
        const QByteArray prefix("tpgn");
        QByteArray all;
        for (const char c : prefix) all.append(char(c >> 5));
        all.append(char(0));
        for (const char c : prefix) all.append(char(c & 31));
        all += five + QByteArray(6, 0);
        quint32 sum = 1;
        static const quint32 generator[]{0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
        for (const char value : all) { const auto top = sum >> 25; sum = ((sum & 0x1ffffff) << 5) ^ quint8(value); for (int i = 0; i < 5; ++i) if ((top >> i) & 1) sum ^= generator[i]; }
        sum ^= 1;
        QByteArray text = prefix + '1';
        for (const char value : five) text.append(letters[int(value)]);
        for (int i = 0; i < 6; ++i) text.append(letters[int((sum >> (5 * (5 - i))) & 31)]);
        return text;
    };
    // The look-alike of an address: tried until both ends match, as a swindler does.
    for (quint32 attempt = 0;; ++attempt) {
        auto program = body;
        for (int i = 0; i < 4; ++i) program[10 + i] = char(attempt >> (8 * i));
        if (!start.isEmpty()) for (int i = 0; i < start.size(); ++i) {
            const int value = int(letters.indexOf(start[i])), at = i * 5;
            for (int bit = 0; bit < 5; ++bit) { const int place = at + bit; const quint8 mask = quint8(0x80 >> (place % 8)); program[place / 8] = char((quint8(program[place / 8]) & ~mask) | ((value >> (4 - bit)) & 1 ? mask : 0)); }
        }
        const auto text = spell(program);
        if (end.isEmpty() || text.endsWith(end)) return QString::fromLatin1(text);
    }
}
}
