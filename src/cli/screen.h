#pragma once

#include "cli/state.h"

#include <QDateTime>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <cmath>

// The full screen of `pgn`: the frames, colours and buttons of Scout's terminal, on what Horizon measures.
// A page is drawn in a sheet of characters, with the places a mouse can press; the loop that reads the keys is in console.h.
namespace pgn::cli::screen {

namespace ink {
inline constexpr auto Plain = "37", Strong = "1;97", Accent = "1;36", Edge = "36", Quiet = "90", Soft = "38;5;251", Good = "32", GoodTitle = "1;32", Warn = "1;33", Bad = "1;31",
    Button = "1;97;48;2;22;65;91", Key = "1;96;48;2;22;65;91", ButtonOver = "1;97;104", KeyOver = "1;96;104", ButtonOff = "38;5;244;48;2;24;36;43",
    Chosen = "1;97;48;2;18;51;75", ChosenKey = "1;36;48;2;18;51;75", ChosenHint = "38;5;251;48;2;18;51;75";
// The colours of merit are those of the window (src/ui/merit_palette.h).
inline const char* merit(double value, double target)
{
    if (!(target > 0) || value < target - 3) return "32";
    return value >= target ? "1;38;2;255;215;0" : value >= target - 1 ? "1;38;2;192;192;192" : value >= target - 2 ? "1;38;2;205;127;50" : "1;38;2;255;100;116";
}
}

struct Place {
    int x{}, y{}, width{}, height{1};
    QString key;
    bool holds(int column, int row) const { return column >= x && column < x + width && row >= y && row < y + height; }
};

class Sheet {
public:
    Sheet(int width, int height) : width_(width), height_(height), cells_(qsizetype(width) * height) {}
    int width() const { return width_; }
    int height() const { return height_; }
    const QVector<Place>& places() const& { return places_; }
    QVector<Place> places() && { return std::move(places_); }  // of a sheet not kept: never a reference into it
    void press(Place place) { places_.append(std::move(place)); }

    // Writes at most `most` characters and says where it stopped. A text that is too long ends with "…".
    int put(int x, int y, QString text, const char* style = ink::Plain, int most = -1)
    {
        const int room = std::max(0, std::min(most < 0 ? width_ : most, width_ - x));
        if (text.size() > room) text = room > 1 ? text.left(room - 1) + QChar(0x2026) : text.left(room);
        if (y >= 0 && y < height_ && x >= 0)
            for (int i = 0; i < text.size(); ++i) cells_[qsizetype(y) * width_ + x + i] = {text.at(i).isPrint() ? text.at(i) : QChar(' '), style};
        return x + int(text.size());
    }
    void right(int end, int y, const QString& text, const char* style = ink::Plain) { put(std::max(0, end - int(text.size())), y, text, style); }
    void middle(int x, int y, int width, const QString& text, const char* style = ink::Plain)
    {
        const auto shown = text.left(std::max(0, width));
        put(x + (width - int(shown.size())) / 2, y, shown, style);
    }
    void box(int x, int y, int width, int height, const QString& title = {}, const char* edge = ink::Quiet, const char* name = ink::Quiet, bool centred = false)
    {
        const QString line(std::max(0, width - 2), QChar(0x2500));
        put(x, y, QChar(0x256d) + line + QChar(0x256e), edge);
        for (int row = 1; row < height - 1; ++row) {
            put(x, y + row, QString(QChar(0x2502)), edge);
            put(x + width - 1, y + row, QString(QChar(0x2502)), edge);
        }
        put(x, y + height - 1, QChar(0x2570) + line + QChar(0x256f), edge);
        if (title.isEmpty()) return;
        const auto text = ' ' + title.left(std::max(0, width - 6)) + ' ';
        put(centred ? x + (width - int(text.size())) / 2 : x + 2, y, text, name);
    }
    QStringList lines() const
    {
        QStringList out;
        for (int y = 0; y < height_; ++y) {
            QString line;
            const char* style = nullptr;
            for (int x = 0; x < width_; ++x) {
                const auto& cell = cells_[qsizetype(y) * width_ + x];
                if (cell.style != style) line += QStringLiteral("\x1b[0;%1m").arg(QLatin1String(cell.style));
                style = cell.style;
                line += cell.letter;
            }
            out << line + QStringLiteral("\x1b[0m");
        }
        return out;
    }

private:
    struct Cell { QChar letter{' '}; const char* style{ink::Plain}; };
    int width_, height_;
    QVector<Cell> cells_;
    QVector<Place> places_;
};

struct Button { QString label, shortcut, key; bool enabled{true}; };

// What the person looks at: the page, the card and the line chosen, and where the mouse is.
struct View {
    QString page{QStringLiteral("board")};
    int card{}, line{}, first{};
    int mouseX{-1}, mouseY{-1};
    QString note;
    bool noteBad{};
    QDateTime now{QDateTime::currentDateTime()};
};

inline void header(Sheet& sheet, const QString& title, const QJsonObject& state, const View& view)
{
    sheet.box(0, 0, sheet.width(), 3, {}, ink::Edge);
    int x = sheet.put(2, 1, QStringLiteral("HORIZON"), ink::Accent);
    x = sheet.put(x, 1, QStringLiteral("  /  ") + title, ink::Strong);
    QStringList about;
    for (const auto& word : {state.value("version").toString(), state.value("network").toString(), state.value("node").toObject().value("mode").toString()})
        if (!word.isEmpty()) about << word;
    int on = 0, waiting = 0, stopping = 0;
    for (const auto& item : state.value("cards").toArray()) {
        const auto card = item.toObject();
        on += card.value("mining").toBool();
        waiting += card.value("waiting").toBool();
        stopping += card.value("stopping").toBool();
    }
    const auto clock = view.now.toString(QStringLiteral("HH:mm:ss"));
    const auto word = state.isEmpty() ? QString{} : on && stopping == on ? QStringLiteral("STOPPING") : on ? QStringLiteral("MINING") : waiting ? QStringLiteral("WAITING FOR WORK") : QStringLiteral("NOT MINING");
    const int end = sheet.width() - 2 - int(clock.size()) - 3 - int(word.size());
    sheet.put(x + 3, 1, about.join(QStringLiteral(" · ")), ink::Quiet, std::max(0, end - x - 5));
    sheet.put(end, 1, word, on && stopping != on ? ink::GoodTitle : ink::Warn);
    sheet.right(sheet.width() - 2, 1, clock);
}

inline void footer(Sheet& sheet, const QVector<Button>& buttons, const View& view)
{
    const int y = sheet.height() - 3;
    sheet.box(0, y, sheet.width(), 3, {}, ink::Edge);
    int x = 2;
    for (const auto& button : buttons) {
        const int width = int(button.label.size() + button.shortcut.size()) + 5;
        if (x + width > sheet.width() - 2) break;
        const Place place{x, y + 1, width, 1, button.key};
        const bool over = button.enabled && place.holds(view.mouseX, view.mouseY);
        const auto* text = !button.enabled ? ink::ButtonOff : over ? ink::ButtonOver : ink::Button;
        const int next = sheet.put(x, y + 1, ' ' + button.label + ' ', text);
        sheet.put(sheet.put(next, y + 1, '[' + button.shortcut + ']', !button.enabled ? ink::ButtonOff : over ? ink::KeyOver : ink::Key), y + 1, QStringLiteral(" "), text);
        if (button.enabled) sheet.press(place);
        x += width + 1;
    }
    if (!view.note.isEmpty() && x + 12 < sheet.width()) sheet.put(x + 1, y + 1, view.note, view.noteBad ? ink::Warn : ink::Good, sheet.width() - x - 3);
}

inline QString speed(double positions) { return positions > 0 ? number(positions / 1e9) + QStringLiteral(" Gpos/s") : QString(QChar(0x2014)); }
inline QString cardName(QString name) { return name.remove(QStringLiteral("NVIDIA ")).remove(QStringLiteral("GeForce ")).trimmed(); }

inline void metric(Sheet& sheet, int x, int y, int width, const QString& title, const QString& value, const QString& detail)
{
    sheet.box(x, y, width, 4, title, ink::Quiet, ink::Strong, true);
    sheet.middle(x + 1, y + 1, width - 2, value, ink::Accent);
    sheet.middle(x + 1, y + 2, width - 2, detail, ink::Quiet);
}

inline void bar(Sheet& sheet, int x, int y, int width, double part)
{
    const int done = int(std::clamp(part, 0., 1.) * width);
    sheet.put(sheet.put(x, y, QString(done, QChar(0x2501)), ink::Accent), y, QString(width - done, QChar(0x2501)), ink::Quiet);
}

inline int cardRows(const QJsonObject& card) { return card.contains("ticket") ? 2 : 1; }

inline void cards(Sheet& sheet, int y, int height, const QJsonObject& state, const View& view)
{
    const int width = sheet.width();
    sheet.box(0, y, width, height, QStringLiteral("CARDS"));
    auto all = state.value("cards").toArray();
    const int own = int(all.size());
    for (const auto& item : state.value("linked_computers").toArray()) all.append(item);
    if (all.isEmpty()) sheet.put(2, y + 1, QStringLiteral("No graphics card found on this computer."), ink::Quiet);
    qsizetype names = 0;
    for (const auto& item : std::as_const(all)) names = std::max(names, cardName(item.toObject().value("name").toString()).size());
    names = std::min<qsizetype>(names, 28);
    int row = y + 1;
    for (int i = 0; i < all.size() && row < y + height - 1; ++i) {
        const auto card = all.at(i).toObject();
        const bool on = card.value("mining").toBool(), chosen = i == view.card && i < own;
        sheet.put(2, row, chosen ? QString(QChar(0x203a)) : QStringLiteral(" "), ink::Accent);
        sheet.put(3, row, i < own ? QString::number(i + 1) : QStringLiteral("-"), ink::Accent);
        sheet.put(6, row, cardName(card.value("name").toString()), on || chosen ? ink::Strong : ink::Plain, int(names));
        int x = 8 + int(names);
        const auto word = card.value("stopping").toBool() ? QStringLiteral("Stops after its ticket") : on ? QStringLiteral("Mining")
            : card.value("waiting").toBool() ? QStringLiteral("On, waiting for work")
            : i >= own && !card.value("answers").toBool() ? QStringLiteral("No answer from its computer") : QStringLiteral("Off");
        QStringList measured;
        if (card.value("speed").toDouble() > 0) measured << speed(card.value("speed").toDouble());
        if (card.contains("watts")) measured << number(card.value("watts").toDouble()) + QStringLiteral(" W");
        if (card.contains("celsius")) measured << number(card.value("celsius").toDouble()) + QStringLiteral(" °C");
        const auto told = measured.join(QStringLiteral(" · "));
        x = sheet.put(x, row, word, card.value("stopping").toBool() ? ink::Warn : on ? ink::GoodTitle : ink::Quiet);
        if (card.contains("ticket"))
            sheet.put(x, row, QStringLiteral(" · Ticket %1 · %2").arg(card.value("ticket").toString(), card.value("stage").toString()), ink::Plain, std::max(0, width - x - int(told.size()) - 5));
        sheet.right(width - 2, row, told, ink::Plain);
        if (i < own) sheet.press({1, row, width - 2, cardRows(card), QStringLiteral("card:%1").arg(i)});
        if (cardRows(card) == 2 && row + 1 < y + height - 1) {
            // Without a measure of now, no share of the ticket is told.
            const bool known = card.contains("progress");
            const auto part = card.value("progress").toDouble();
            const auto end = (known ? QStringLiteral("%1 %").arg(number(part * 100, 1), 5) : QString(QChar(0x2014))) + (card.contains("seconds_left") ? QStringLiteral(" · %1 left").arg(duration(card.value("seconds_left").toInteger())) : QString{});
            bar(sheet, 6, row + 1, std::max(8, width - 10 - 18), part);
            sheet.right(width - 2, row + 1, end, ink::Strong);
        }
        row += cardRows(card);
    }
}

inline void gaps(Sheet& sheet, int x, int y, int width, int height, const QString& title, const QJsonArray& found, double target, const QJsonArray& best = {})
{
    sheet.box(x, y, width, height, title);
    const bool primes = width >= 44;
    sheet.right(x + 7, y + 1, QStringLiteral("GAP"), ink::Accent);
    sheet.right(x + 17, y + 1, QStringLiteral("MERIT"), ink::Accent);
    if (primes) sheet.put(x + 20, y + 1, QStringLiteral("LOWER PRIME"), ink::Accent);
    for (int i = 0; i < height - 3; ++i) {
        const auto row = found.at(i).toObject();
        const bool there = !row.isEmpty();
        const auto merit = row.value("merit").toVariant().toDouble();
        const auto lower = row.value("lower_prime").toString();
        const bool known = best.isEmpty() || merit >= target - 3 || std::any_of(best.begin(), best.end(), [&](const QJsonValue& one) { return one.toObject().value("lower_prime").toString() == lower; });
        const auto* style = !there ? ink::Quiet : known ? ink::merit(merit, target) : ink::Plain;
        const QString none(QChar(0x2014));
        sheet.right(x + 7, y + 2 + i, there ? number(row.value("gap").toDouble()) : none, style);
        sheet.right(x + 17, y + 2 + i, there ? number(merit, 4) : none, style);
        if (primes) sheet.put(x + 20, y + 2 + i, there ? lower : none, style, width - 22);
    }
}

inline void day(Sheet& sheet, int x, int y, int width, int height, const QJsonObject& state)
{
    sheet.box(x, y, width, height, QStringLiteral("LAST 24 HOURS"));
    const auto last = state.value("last_24_hours").toObject(), chain = state.value("best_gaps").toObject();
    const auto target = state.value("node").toObject().value("difficulty").toDouble();
    int row = y + 1;
    const auto line = [&](const QString& name, const QString& value, const char* style = ink::Accent) {
        if (row >= y + height - 1) return;
        sheet.put(x + 2, row, name);
        sheet.right(x + width - 2, row++, value, style);
    };
    const auto gap = [&](const char* key, const QString& name) {
        const auto one = chain.value(QLatin1String(key)).toObject();
        if (!one.isEmpty()) line(name, QStringLiteral("%1 · merit %2").arg(number(one.value("gap").toDouble()), number(one.value("merit").toDouble(), 2)), ink::merit(one.value("merit").toDouble(), target));
    };
    if (last.contains("earned")) line(QStringLiteral("Earned"), last.value("earned").toString() + ' ' + state.value("wallet").toObject().value("unit").toString());
    gap("mine", QStringLiteral("My best gap"));
    gap("day", QStringLiteral("Network best"));
    gap("record", QStringLiteral("Chain record"));
    const auto paid = state.value("payments").toArray();
    if (paid.isEmpty() || row + 1 >= y + height - 1) return;
    sheet.put(x + 2, ++row, QStringLiteral("LAST PAYMENTS"), ink::Accent);
    ++row;
    for (const auto& item : paid) {
        const auto one = item.toObject();
        const auto tier = one.value("for").toString(), sum = one.value("amount").toString();
        const auto when = QDateTime::fromSecsSinceEpoch(one.value("time").toInteger()).toString(QStringLiteral("HH:mm"));
        if (row >= y + height - 1) break;
        const int after = sheet.put(x + 2, row, when + QStringLiteral("  "), ink::Quiet);
        sheet.put(after, row, tier, tier == "Gold" ? ink::merit(target, target) : tier == "Silver" ? ink::merit(target - 1, target) : tier == "Bronze" ? ink::merit(target - 2, target) : ink::Plain);
        line(QString{}, sum.startsWith('-') ? sum : '+' + sum);
    }
}

inline Sheet board(const QJsonObject& state, const View& view, int width, int height)
{
    Sheet sheet(width, height);
    if (width < 72 || height < 22) {
        header(sheet, QStringLiteral("PGN"), state, view);
        sheet.put(2, 4, QStringLiteral("Make this window larger."), ink::Warn);
        sheet.put(2, 5, QStringLiteral("It needs 72 columns, 22 lines."), ink::Quiet);
        footer(sheet, {{QStringLiteral("Leave"), QStringLiteral("Q"), QStringLiteral("leave")}}, view);
        return sheet;
    }
    header(sheet, QStringLiteral("PRIME GAP NETWORK"), state, view);
    const auto node = state.value("node").toObject(), last = state.value("last_24_hours").toObject(), wallet = state.value("wallet").toObject();
    const auto own = state.value("cards").toArray(), others = state.value("linked_computers").toArray();
    double total = 0;
    int on = 0, rows = 0;
    for (const auto* list : {&own, &others})
        for (const auto& item : *list) {
            const auto card = item.toObject();
            total += card.value("speed").toDouble();
            on += card.value("mining").toBool();
            rows += cardRows(card);
        }
    const int each = (width - 3) / 4, rest = width - 3 - 3 * each;
    const QString none(QChar(0x2014));
    QStringList about;
    if (node.contains("block")) about << QStringLiteral("Block %1").arg(number(node.value("block").toDouble()));
    if (node.contains("peers")) about << (node.value("peers").toInteger() == 1 ? QStringLiteral("1 peer") : QStringLiteral("%1 peers").arg(node.value("peers").toInteger()));
    metric(sheet, 0, 3, each, QStringLiteral("Speed"), speed(total), QStringLiteral("%1 of %2 cards mining").arg(on).arg(own.size() + others.size()));
    metric(sheet, each + 1, 3, each, QStringLiteral("Golds · 24 h"), last.isEmpty() ? none : number(last.value("golds").toDouble()),
           last.isEmpty() ? QString{} : (each < 28 ? QStringLiteral("%1 / %2 tickets") : QStringLiteral("%1 of %2 tickets mine")).arg(number(last.value("my_tickets").toDouble()), number(last.value("tickets").toDouble())));
    metric(sheet, 2 * (each + 1), 3, each, QStringLiteral("Wallet"), wallet.isEmpty() ? none : wallet.value("balance").toString() + ' ' + wallet.value("unit").toString(),
           wallet.contains("maturing") ? wallet.value("maturing").toString() + QStringLiteral(" maturing") : QString{});
    metric(sheet, 3 * (each + 1), 3, rest, QStringLiteral("Difficulty"), node.contains("difficulty") ? number(node.value("difficulty").toDouble(), 2) : none, about.join(QStringLiteral(" · ")));

    const int bottom = height - 3, room = bottom - 7, listed = std::clamp(std::max(1, rows) + 2, 3, std::max(3, room - 6)), y = 7 + listed, left = bottom - y;
    cards(sheet, 7, listed, state, view);
    const auto card = own.at(std::clamp<int>(view.card, 0, std::max<int>(0, int(own.size()) - 1))).toObject();
    const auto found = card.value("ticket_gaps").toObject();
    const auto best = found.value("best").toArray();
    const auto target = node.value("difficulty").toDouble();
    const auto ticket = card.contains("ticket") ? QStringLiteral(" · ticket ") + card.value("ticket").toString() : QString{};
    const bool three = width >= 116;
    const int side = three ? 36 : 0, wide = (width - side - (three ? 2 : 1)) / 2;
    gaps(sheet, 0, y, wide, left, QStringLiteral("BEST") + ticket, best, target);
    gaps(sheet, wide + 1, y, width - side - (three ? 1 : 0) - wide - 1, left, QStringLiteral("RECENT") + ticket, found.value("recent").toArray(), target, best);
    if (three) day(sheet, width - side, y, side, left, state);

    const bool runs = card.value("mining").toBool() || card.value("waiting").toBool(), ends = card.value("stopping").toBool();
    footer(sheet, {{runs || ends ? QStringLiteral("Stop after this ticket") : QStringLiteral("Start mining"), QStringLiteral("S"), QStringLiteral("switch"), !card.isEmpty() && !ends},
                   {QStringLiteral("Menu"), QStringLiteral("M"), QStringLiteral("menu")}, {QStringLiteral("Events"), QStringLiteral("E"), QStringLiteral("events")},
                   {QStringLiteral("Leave"), QStringLiteral("Q"), QStringLiteral("leave")}}, view);
    return sheet;
}

struct Choice { QString key, label, hint; };
struct Line { QString text; const char* style{ink::Plain}; };

// `open`: the line that Enter opens, when the page shows it.
inline QVector<Button> listButtons(bool back, const QString& open = {})
{
    return {{QStringLiteral("Back"), QStringLiteral("Esc"), QStringLiteral("back"), back}, {QStringLiteral("Open"), QStringLiteral("Enter"), open, !open.isEmpty()},
            {QStringLiteral("Leave"), QStringLiteral("Q"), QStringLiteral("leave")}};
}

// A title, what is known, and the choices: the menu and its pages are all drawn here.
inline Sheet choices(const QJsonObject& state, const View& view, const QString& title, const QVector<Choice>& items, const QVector<Line>& told, int width, int height)
{
    Sheet sheet(width, height);
    header(sheet, title, state, view);
    const int bottom = height - 3;
    int y = 3;
    QString open;
    if (!told.isEmpty()) {
        const int size = items.isEmpty() ? bottom - y : std::clamp(int(told.size()) + 2, 3, std::max(3, bottom - y - 2 * int(items.size()) - 2));
        sheet.box(0, y, width, size);
        for (int i = 0; i < std::min<int>(size - 2, int(told.size())); ++i) sheet.put(2, y + 1 + i, told.at(i).text, told.at(i).style, width - 4);
        y += size;
    }
    const int room = bottom - y, step = room - 2 >= int(items.size()) * 3 - 1 ? 3 : 2;
    if (room >= 4 && !items.isEmpty()) {
        sheet.box(0, y, width, room, title, ink::Edge, ink::Accent);
        const int shown = std::max(1, (room - 1) / step), first = std::clamp(view.line - shown + 1, 0, std::max(0, int(items.size()) - shown));
        for (int i = first; i < std::min<int>(first + shown, int(items.size())); ++i) {
            const Place place{1, y + 1 + (i - first) * step, width - 2, 2, QStringLiteral("line:%1").arg(i)};
            const bool chosen = i == view.line || place.holds(view.mouseX, view.mouseY);
            if (chosen) for (int row = 0; row < 2; ++row) sheet.put(2, place.y + row, QString(width - 4, ' '), ink::Chosen);
            sheet.put(3, place.y, (i == view.line ? QString(QChar(0x203a)) : QStringLiteral(" ")) + QString::number(i + 1), chosen ? ink::ChosenKey : ink::Accent);
            sheet.put(7, place.y, items.at(i).label, chosen ? ink::Chosen : ink::Strong, width - 10);
            sheet.put(7, place.y + 1, items.at(i).hint, chosen ? ink::ChosenHint : ink::Quiet, width - 10);
            sheet.press(place);
            if (i == view.line) open = place.key;
        }
    }
    footer(sheet, listButtons(!state.isEmpty() || (view.page != "closed" && view.page != "opening"), open), view);
    return sheet;
}

// How many events fit, and the events themselves: the latest at the bottom, `view.first` lines above it.
inline int eventRows(int height) { return std::max(1, height - 8); }
inline Sheet events(const QJsonObject& state, const View& view, const QVector<Line>& all, int width, int height)
{
    Sheet sheet(width, height);
    header(sheet, QStringLiteral("Events"), state, view);
    const int rows = eventRows(height), last = std::max(0, int(all.size()) - view.first), from = std::max(0, last - rows);
    sheet.box(0, 3, width, height - 6, view.first > 0 ? QStringLiteral("%1 later events below").arg(view.first) : QStringLiteral("The latest is at the bottom"), ink::Edge, ink::Quiet);
    for (int i = from; i < last; ++i) {
        const auto& line = all.at(i);
        const int x = sheet.put(2, 4 + i - from, line.text.left(17), ink::Quiet);
        sheet.put(x, 4 + i - from, line.text.mid(17), line.style, width - x - 2);
    }
    footer(sheet, {{QStringLiteral("Back"), QStringLiteral("Esc"), QStringLiteral("back")}, {QStringLiteral("Earlier"), QStringLiteral("PgUp"), QStringLiteral("earlier"), from > 0},
                   {QStringLiteral("Later"), QStringLiteral("PgDn"), QStringLiteral("later"), view.first > 0}, {QStringLiteral("Leave"), QStringLiteral("Q"), QStringLiteral("leave")}}, view);
    return sheet;
}

}
