#include "cli/keys.h"
#include "cli/screen.h"

#include <iostream>
#include <stdexcept>

using namespace pgn::cli;

static void require(bool condition, const char* what) { if (!condition) throw std::runtime_error(what); }
static QString plain(const screen::Sheet& sheet)
{
    QString out;
    for (const auto& line : sheet.lines()) {
        qsizetype letters = 0;
        for (const auto& part : line.split(QChar(0x1b), Qt::SkipEmptyParts)) { const auto text = part.mid(part.indexOf('m') + 1); out += text; letters += text.size(); }
        require(letters == sheet.width(), "every line fills the screen exactly");
        out += '\n';
    }
    return out;
}
static QJsonObject example(int cards)
{
    QJsonArray own, best;
    for (int i = 0; i < 15; ++i) best.append(QJsonObject{{"gap", 1226 - 10 * i}, {"merit", 28.2 - i * .5}, {"lower_prime", QStringLiteral("1487401943463905070%1").arg(10 + i)}});
    for (int i = 0; i < cards; ++i)
        own.append(QJsonObject{{"number", i + 1}, {"id", QString::number(i)}, {"name", "NVIDIA GeForce RTX 3090"}, {"mining", i == 0}, {"ticket", "2981"}, {"stage", "Searching"},
            {"progress", .68}, {"seconds_left", 96}, {"speed", 838e9}, {"watts", 214.}, {"celsius", 71.}, {"ticket_gaps", QJsonObject{{"best", best}, {"recent", best}}}});
    return {{"version", "Beta 153"}, {"network", "Gold testnet"}, {"node", QJsonObject{{"mode", "Full Node"}, {"block", 1474}, {"peers", 8}, {"difficulty", 28.09}}}, {"cards", own},
        {"last_24_hours", QJsonObject{{"golds", 138}, {"tickets", 742}, {"my_tickets", 291}, {"earned", "5406.00"}}},
        {"wallet", QJsonObject{{"balance", "11482.60"}, {"unit", "tPGN"}, {"maturing", "702.00"}}},
        {"payments", QJsonArray{QJsonObject{{"for", "Gold"}, {"time", 1798409000}, {"amount", "39.00"}}, QJsonObject{{"for", "Sent"}, {"time", 1798409000}, {"amount", "-5.00"}}}}};
}

static void keys()
{
    KeyReader reader;
    auto one = reader.feed("\x1b[A" "q\r\x03");
    require(one.size() == 4 && one[0].key == "UP" && one[1].key == "Q" && one[2].key == "ENTER" && one[3].key == "LEAVE", "keys are named");
    require(reader.feed("\x1b[<0;1").isEmpty() && reader.holdsEscape(), "a click cut in two waits for its end");
    one = reader.feed("2;8M\x1b[<0;12;8m");
    require(one.size() == 1 && one[0].kind == Event::Press && one[0].x == 11 && one[0].y == 7, "a click is told once, from the top left");
    one = reader.feed("\x1b[<35;3;4M\x1b[<64;3;4M\x1b[<65;3;4M\x1b[<2;3;4M");
    require(one.size() == 3 && one[0].kind == Event::Move && one[1].turn == -1 && one[2].turn == 1, "moves and the wheel, never the right button");
    require(reader.feed("\x1b").isEmpty(), "Esc may begin a sequence");
    one = reader.settle();
    require(one.size() == 1 && one[0].key == "ESC" && !reader.holdsEscape(), "alone, it is Esc");
    require(reader.feed("\x1b[<9;9").isEmpty() && reader.settle().isEmpty(), "a sequence never finished is no key");
    require(reader.feed("\x1b[5~")[0].key == "PGUP" && reader.feed("\xc3\xa9")[0].key == QString(QChar(0xc9)), "pages and letters with accents");
    require(reader.feed(QByteArray("\x1b[") + QByteArray(200, '1')).isEmpty() && !reader.holdsEscape(), "an endless sequence is dropped");
}

static void sheets()
{
    // Open does what Enter does: the line chosen, or nothing where no line is drawn.
    const QVector<screen::Choice> lines{{"a", "First", ""}, {"b", "Second", ""}};
    const auto opens = [&](int width, int height, const QVector<screen::Choice>& items) {
        screen::View view;
        view.page = "menu", view.line = 1;
        const auto sheet = screen::choices(example(1), view, "Menu", items, {}, width, height);
        for (const auto& place : sheet.places())
            if (place.y == height - 2 && place.key.startsWith("line:")) return place.key;
        return QString{};
    };
    require(opens(120, 40, lines) == "line:1" && opens(120, 40, {}).isEmpty(), "Open is the line chosen");

    // A ticket whose measures stopped shows no share done, never 0 %.
    auto silent = example(1);
    auto rows = silent["cards"].toArray();
    auto held = rows[0].toObject();
    held.remove("progress"), held.remove("seconds_left");
    rows[0] = held, silent["cards"] = rows;
    require(plain(screen::board(example(1), {}, 120, 40)).contains("68.0 %") && !plain(screen::board(silent, {}, 120, 40)).contains(" %"), "an unknown share is not 0 %");

    // Every size draws within its edges, and what can be pressed is inside the screen and never on top of something else.
    for (const int cards : {0, 1, 2, 4})
        for (int width = 40; width <= 200; width += 7)
            for (int height = 10; height <= 60; height += 5) {
                const auto state = example(cards);
                screen::View view;
                QVector<screen::Choice> items;
                for (int i = 0; i < 8; ++i) items.append({QString::number(i), QStringLiteral("Choice"), QStringLiteral("What it does")});
                for (const auto& sheet : {screen::board(state, view, width, height), screen::choices(state, view, QStringLiteral("Menu"), items, {{QStringLiteral("Told")}}, width, height),
                                          screen::events({}, view, {{QStringLiteral("27 Dec 10:00:00  Mining")}}, width, height)}) {
                    plain(sheet);
                    for (qsizetype i = 0; i < sheet.places().size(); ++i) {
                        const auto& a = sheet.places().at(i);
                        require(a.x >= 0 && a.y >= 0 && a.x + a.width <= width && a.y + a.height <= height, "a button is on the screen");
                        for (qsizetype j = 0; j < i; ++j) {
                            const auto& b = sheet.places().at(j);
                            require(a.x >= b.x + b.width || b.x >= a.x + a.width || a.y >= b.y + b.height || b.y >= a.y + a.height, "two buttons never share a place");
                        }
                    }
                }
            }
    screen::View view;
    const auto wide = plain(screen::board(example(2), view, 130, 36));
    for (const auto* text : {"838 Gpos/s", "Ticket 2981", "28.2000", "148740194346390507010", "+39.00", "-5.00", "Stop after this ticket [S]", "291 of 742 tickets mine", "MINING"})
        require(wide.contains(QString::fromUtf8(text)), text);
    require(!plain(screen::board({}, view, 130, 36)).contains("MINING"), "nothing is said of a Horizon that is not there");
    auto letter = example(1);
    letter["version"] = QStringLiteral("Beta\x1b[2J");
    require(!screen::board(letter, view, 130, 36).lines().join("").contains("\x1b[2J"), "no text of the network commands the terminal");
}

int main()
{
    try {
        keys();
        sheets();
        std::cout << "cli screen: ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
