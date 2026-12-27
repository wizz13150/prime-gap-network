#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

// What a person does at the terminal, whatever the system: a key, or the mouse on a character of the screen.
namespace pgn::cli {

struct Event {
    enum Kind { Key, Press, Move, Wheel } kind{Key};
    QString key;      // UP, DOWN, LEFT, RIGHT, PGUP, PGDN, HOME, END, ENTER, ESC, LEAVE (Ctrl+C), or the character itself
    int x{}, y{};     // from 0, at the top left
    int turn{};       // of the wheel: -1 up, 1 down
};

// The bytes of a terminal, cut into events; a sequence may come in several pieces.
class KeyReader {
public:
    QList<Event> feed(const QByteArray& bytes)
    {
        waiting_ += bytes;
        QList<Event> out;
        while (!waiting_.isEmpty()) {
            const auto first = uchar(waiting_.at(0));
            if (first == 0x1b) {
                if (waiting_.size() == 1) break;
                if (waiting_.at(1) != '[' && waiting_.at(1) != 'O') { waiting_.remove(0, 1); out << key("ESC"); continue; }
                qsizetype end = 2;
                while (end < waiting_.size() && (uchar(waiting_.at(end)) < 0x40 || uchar(waiting_.at(end)) > 0x7e)) ++end;
                if (end == waiting_.size()) { if (end > 64) waiting_.clear(); break; }
                sequence(waiting_.left(end + 1), out);
                waiting_.remove(0, end + 1);
                continue;
            }
            const qsizetype size = first < 0x80 ? 1 : first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : first >= 0xc0 ? 2 : 1;
            if (waiting_.size() < size) break;
            const auto letter = QString::fromUtf8(waiting_.left(size));
            waiting_.remove(0, size);
            if (first == 0x03) out << key("LEAVE");
            else if (first == '\r' || first == '\n') out << key("ENTER");
            else if (first == 0x7f || first == 0x08) out << key("ESC"); // Backspace goes back too
            else if (first >= 0x20) out << Event{Event::Key, letter.toUpper()};
        }
        return out;
    }
    bool holdsEscape() const { return !waiting_.isEmpty(); }
    // Nothing followed for a moment: Esc alone was pressed.
    QList<Event> settle()
    {
        const bool alone = waiting_ == "\x1b";
        waiting_.clear();
        return alone ? QList<Event>{key("ESC")} : QList<Event>{};
    }

private:
    static Event key(const char* name) { return {Event::Key, QString::fromLatin1(name)}; }
    static void sequence(const QByteArray& all, QList<Event>& out)
    {
        const char last = all.back();
        if (all.startsWith("\x1b[<")) {
            const auto parts = all.mid(3, all.size() - 4).split(';');
            if (parts.size() != 3 || last != 'M') return; // a button let go says nothing
            const int code = parts.at(0).toInt(), x = parts.at(1).toInt() - 1, y = parts.at(2).toInt() - 1;
            if (x < 0 || y < 0) return;
            if (code & 64) { if ((code & 3) < 2) out << Event{Event::Wheel, {}, x, y, (code & 3) ? 1 : -1}; }
            else if (code & 32) out << Event{Event::Move, {}, x, y};
            else if ((code & 3) == 0) out << Event{Event::Press, {}, x, y};
            return;
        }
        static const QList<QPair<char, const char*>> letters{{'A', "UP"}, {'B', "DOWN"}, {'C', "RIGHT"}, {'D', "LEFT"}, {'H', "HOME"}, {'F', "END"}};
        for (const auto& [letter, name] : letters) if (last == letter) out << key(name);
        if (last != '~') return;
        static const QList<QPair<int, const char*>> numbers{{1, "HOME"}, {7, "HOME"}, {4, "END"}, {8, "END"}, {5, "PGUP"}, {6, "PGDN"}};
        for (const auto& [number, name] : numbers) if (all.mid(2, all.size() - 3).split(';').at(0).toInt() == number) out << key(name);
    }
    QByteArray waiting_;
};

}
