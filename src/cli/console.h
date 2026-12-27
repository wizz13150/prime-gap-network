#pragma once

#include "cli/keys.h"

#include <QObject>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <memory>
#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#include <windows.h>
#else
#include <QSocketNotifier>
#include <csignal>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

// The whole terminal, taken for a full screen and given back exactly as it was.
namespace pgn::cli {

class Console final : public QObject {
public:
    using QObject::QObject;
    ~Console() override { close(); }
    std::function<void(const Event&)> heard;

    bool open()
    {
        if (open_) return true;
#ifdef Q_OS_WIN
        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        if (!GetConsoleMode(input, &before_)) return false;
        // Without the quick selection of the console, which would keep the mouse for itself.
        if (!SetConsoleMode(input, ENABLE_EXTENDED_FLAGS | ENABLE_MOUSE_INPUT | ENABLE_WINDOW_INPUT)) return false;
        notifier_ = std::make_unique<QWinEventNotifier>(input);
        connect(notifier_.get(), &QWinEventNotifier::activated, this, [this] { read(); });
#else
        if (tcgetattr(STDIN_FILENO, &before()) != 0) return false;
        auto raw = before();
        raw.c_iflag &= ~tcflag_t(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_lflag &= ~tcflag_t(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        settle_.setSingleShot(true);
        settle_.setInterval(60);
        settle_.callOnTimeout(this, [this] { tell(keys_.settle()); });
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return false;
        for (const int each : Ends) std::signal(each, [](int number) {
            [[maybe_unused]] const auto written = ::write(STDOUT_FILENO, Leave, sizeof Leave - 1);
            tcsetattr(STDIN_FILENO, TCSANOW, &before());
            _exit(128 + number);
        });
        notifier_ = std::make_unique<QSocketNotifier>(STDIN_FILENO, QSocketNotifier::Read);
        connect(notifier_.get(), &QSocketNotifier::activated, this, [this] { read(); });
#endif
        open_ = true;
        shown_.clear();
        write(Enter);
        return true;
    }
    void close()
    {
        if (!open_) return;
        open_ = false;
        if (notifier_) {
            notifier_->setEnabled(false);
            notifier_.release()->deleteLater(); // it may be the one that called
        }
        write(Leave);
#ifdef Q_OS_WIN
        SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), before_);
#else
        for (const int each : Ends) std::signal(each, SIG_DFL);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &before());
#endif
    }
    QSize size() const
    {
#ifdef Q_OS_WIN
        CONSOLE_SCREEN_BUFFER_INFO now{};
        if (!screen(now)) return {80, 24};
        return {now.srWindow.Right - now.srWindow.Left + 1, now.srWindow.Bottom - now.srWindow.Top + 1};
#else
        winsize now{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &now) != 0 || !now.ws_col || !now.ws_row) return {80, 24};
        return {now.ws_col, now.ws_row};
#endif
    }
    // Only the lines that changed are written, all at once.
    void paint(QStringList lines)
    {
        if (!open_) return;
        const auto now = size();
        const bool all = now != size_ || shown_.size() != lines.size();
        size_ = now;
        QString out = all ? QStringLiteral("\x1b[0m\x1b[2J") : QString{};
        for (int y = 0; y < std::min<int>(int(lines.size()), now.height()); ++y) {
            if (narrow()) for (const auto& [from, to] : {std::pair{0x256d, 0x250c}, {0x256e, 0x2510}, {0x2570, 0x2514}, {0x256f, 0x2518}, {0x2501, 0x2500}, {0x203a, 0x3e}, {0x2026, 0x2e}})
                lines[y].replace(QChar(from), QChar(to));
            if (all || shown_.at(y) != lines.at(y)) out += QStringLiteral("\x1b[%1;1H").arg(y + 1) + lines.at(y);
        }
        shown_ = lines;
        if (!out.isEmpty()) write("\x1b[?2026h" + out.toUtf8() + "\x1b[?2026l");
    }

private:
    // Another page of the terminal, no cursor, no line folding, and the mouse told character by character.
    static constexpr char Enter[] = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[?1000h\x1b[?1003h\x1b[?1006h";
    static constexpr char Leave[] = "\x1b[?1006l\x1b[?1003l\x1b[?1000l\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";
    static void write(const QByteArray& bytes)
    {
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
        std::fflush(stdout);
    }
    // The bare console of Linux has a small set of characters.
    static bool narrow() { static const bool one = qgetenv("TERM") == "linux"; return one; }
    void tell(const QList<Event>& events) { for (const auto& event : events) if (open_ && heard) heard(event); }
#ifdef Q_OS_WIN
    static bool screen(CONSOLE_SCREEN_BUFFER_INFO& now) { return GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &now); }
    void read()
    {
        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        QList<Event> events;
        for (DWORD count{}; GetNumberOfConsoleInputEvents(input, &count) && count > 0;) {
            INPUT_RECORD rows[64];
            DWORD taken{};
            if (!ReadConsoleInputW(input, rows, 64, &taken) || taken == 0) break;
            for (DWORD i = 0; i < taken; ++i) {
                if (rows[i].EventType == KEY_EVENT && rows[i].Event.KeyEvent.bKeyDown) key(rows[i].Event.KeyEvent, events);
                else if (rows[i].EventType == MOUSE_EVENT) mouse(rows[i].Event.MouseEvent, events);
            }
        }
        tell(events);
    }
    static void key(const KEY_EVENT_RECORD& row, QList<Event>& out)
    {
        static const QList<QPair<int, const char*>> names{{VK_UP, "UP"}, {VK_DOWN, "DOWN"}, {VK_LEFT, "LEFT"}, {VK_RIGHT, "RIGHT"}, {VK_PRIOR, "PGUP"},
            {VK_NEXT, "PGDN"}, {VK_HOME, "HOME"}, {VK_END, "END"}, {VK_RETURN, "ENTER"}, {VK_ESCAPE, "ESC"}, {VK_BACK, "ESC"}};
        for (const auto& [code, name] : names) if (row.wVirtualKeyCode == code) { out << Event{Event::Key, QString::fromLatin1(name)}; return; }
        const QChar letter(row.uChar.UnicodeChar);
        if (letter == QChar(3)) out << Event{Event::Key, QStringLiteral("LEAVE")};
        else if (letter.isPrint()) out << Event{Event::Key, QString(letter).toUpper()};
    }
    void mouse(const MOUSE_EVENT_RECORD& row, QList<Event>& out)
    {
        CONSOLE_SCREEN_BUFFER_INFO now{};
        if (!screen(now)) return;
        const bool down = row.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED;
        if (row.dwEventFlags == MOUSE_WHEELED) { out << Event{Event::Wheel, {}, 0, 0, short(HIWORD(row.dwButtonState)) > 0 ? -1 : 1}; return; }
        const int x = row.dwMousePosition.X - now.srWindow.Left, y = row.dwMousePosition.Y - now.srWindow.Top;
        if (row.dwEventFlags == MOUSE_MOVED) out << Event{Event::Move, {}, x, y};
        else if (down && !down_) out << Event{Event::Press, {}, x, y};
        down_ = down;
    }
    std::unique_ptr<QWinEventNotifier> notifier_;
    DWORD before_{};
    bool down_{};
#else
    static constexpr int Ends[] = {SIGINT, SIGQUIT, SIGTERM, SIGHUP};
    static termios& before() { static termios one{}; return one; }
    void read()
    {
        char room[512];
        const auto size = ::read(STDIN_FILENO, room, sizeof room);
        if (size <= 0) return tell({{Event::Key, QStringLiteral("LEAVE")}}); // the terminal is gone
        tell(keys_.feed(QByteArray(room, size)));
        keys_.holdsEscape() ? settle_.start() : settle_.stop();
    }
    std::unique_ptr<QSocketNotifier> notifier_;
    KeyReader keys_;
    QTimer settle_;
#endif
    bool open_{};
    QSize size_;
    QStringList shown_;
};

}
