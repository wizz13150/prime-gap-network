#pragma once

#include "cli/command_name.h"
#include "cli/console.h"
#include "cli/link.h"
#include "cli/screen.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <functional>

namespace pgn::cli {

// The live screen of `pgn`. Everything it reads and every order it gives goes through the commands of this same program,
// each in its own process: a slow answer never stops the screen, and a click does exactly what the command does.
class Dashboard final : public QObject {
public:
    // `talk` runs, in the terminal given back for a moment, a command that asks questions or prints something to copy.
    explicit Dashboard(std::function<int(const QStringList&)> talk) : talk_(std::move(talk))
    {
        console_.heard = [this](const Event& event) { hear(event); };
        paint_.setSingleShot(true);
        paint_.callOnTimeout(this, [this] { draw(); });
        clock_.setInterval(250);
        clock_.callOnTimeout(this, [this] { tick(); });
    }
    ~Dashboard() override
    {
        for (auto* process : findChildren<QProcess*>()) {
            process->disconnect();
            if (process == order_) { process->setParent(nullptr); continue; } // an order already given is left to end
            process->kill();
            process->waitForFinished(1000);
        }
    }
    bool open()
    {
        if (!console_.open()) return false;
        clock_.start();
        watch();
        draw();
        return true;
    }
    void close() { console_.close(); }
    bool running() const { return !state_.isEmpty(); }

private:
    using Done = std::function<void(int code, const QByteArray& out, const QString& error)>;
    static QString program()
    {
        // After an update the folder this one came from may be gone: the command itself leads to the new one.
        const auto here = QCoreApplication::applicationFilePath();
        return QFileInfo::exists(here) ? here : QStringLiteral("pgn");
    }
    QProcess* run(const QStringList& words, Done done, std::function<void(const QString&)> line = {})
    {
        auto* process = new QProcess(this);
        process->setStandardInputFile(QProcess::nullDevice());
        const auto rest = std::make_shared<QByteArray>();
        if (line) connect(process, &QProcess::readyReadStandardOutput, this, [process, line, rest] {
            *rest += process->readAllStandardOutput();
            for (qsizetype end; (end = rest->indexOf('\n')) >= 0; rest->remove(0, end + 1)) line(QString::fromUtf8(rest->left(end)).trimmed());
        });
        const auto finish = [process, done](int code) {
            process->disconnect();
            process->deleteLater();
            done(code, process->readAllStandardOutput(), QString::fromUtf8(process->readAllStandardError()).trimmed());
        };
        connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit ? code : 1); });
        connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) { if (error == QProcess::FailedToStart) finish(1); });
        process->start(program(), words);
        return process;
    }

    // One process says every two seconds how Horizon stands, and ends when Horizon is not there.
    void watch()
    {
        run({QStringLiteral("status"), QStringLiteral("--watch"), QStringLiteral("--json")}, [this](int code, const QByteArray&, const QString& error) {
            lost(code != 3, error);
            QTimer::singleShot(2000, this, [this] { watch(); });
        }, [this](const QString& line) {
            const auto told = QJsonDocument::fromJson(line.toUtf8()).object();
            if (told.contains("reason")) return lost(told.value("running").toBool(), told.value("reason").toString());
            const bool back = state_.isEmpty();
            const auto chosen = cards().at(view_.card).toObject().value("id").toString();
            state_ = told;
            missing_ = false;
            view_.card = std::max(0, place(chosen)); // the same card, wherever it is in the list now
            if (back && (view_.page == "closed" || view_.page == "opening")) go(QStringLiteral("board"));
            refresh();
        });
    }
    void lost(bool running, const QString& reason)
    {
        state_ = {};
        why_ = reason;
        missing_ = !running;
        // While an order is at work, an update for instance, its own page tells the rest.
        const auto page = missing_ ? QStringLiteral("closed") : QStringLiteral("opening");
        if (view_.page != page && view_.page != "events" && view_.page != "startup" && !order_) go(page);
        refresh();
    }
    QJsonArray cards() const { return state_.value("cards").toArray(); }
    int place(const QString& id) const
    {
        const auto all = cards();
        for (int i = 0; i < all.size(); ++i) if (all.at(i).toObject().value("id").toString() == id) return i;
        return -1;
    }
    // The order names the card and says what is shown now: a list that changes meanwhile turns it to no other card.
    static QString orderFor(const QJsonObject& card)
    {
        const bool runs = card.value("mining").toBool() || card.value("waiting").toBool();
        return QStringLiteral("card-%1:%2").arg(runs ? QStringLiteral("stop") : QStringLiteral("start"), card.value("id").toString());
    }

    void tick()
    {
        const auto size = console_.size();
        const auto second = QDateTime::currentSecsSinceEpoch();
        if (size == size_ && second == second_) return;
        size_ = size;
        second_ = second;
        if (!view_.note.isEmpty() && second > noteUntil_) view_.note.clear();
        if (view_.page == "events" && view_.first == 0 && second % 5 == 0) readEvents();
        refresh();
    }
    void refresh() { if (!paint_.isActive()) paint_.start(0); }
    void note(const QString& text, bool bad = false)
    {
        view_.note = text;
        view_.noteBad = bad;
        noteUntil_ = QDateTime::currentSecsSinceEpoch() + 12;
        refresh();
    }

    void go(const QString& page)
    {
        if (page == "menu" && view_.page != "menu") view_.line = menuLine_;
        else view_.line = 0;
        view_.page = page;
        view_.first = 0;
        view_.note.clear();
        answer_.clear();
        places_.clear(); // a key or a click orders what this page has drawn, nothing of the one before
        read();
        refresh();
    }
    // What the page shows beyond the state that is always followed.
    void read()
    {
        const auto keep = [this](QJsonObject& where, const QStringList& words) {
            where = {};
            run(words, [this, &where](int code, const QByteArray& out, const QString& error) {
                where = QJsonDocument::fromJson(out).object();
                if (code || where.isEmpty()) where.insert("problem", error.isEmpty() ? where.value("text") : QJsonValue(error));
                refresh();
            });
        };
        if (view_.page == "computers") keep(links_, {QStringLiteral("link"), QStringLiteral("list"), QStringLiteral("--json")});
        else if (view_.page == "corpus") keep(corpus_, {QStringLiteral("corpus"), QStringLiteral("--json")});
        else if (view_.page == "updates") keep(update_, {QStringLiteral("update"), QStringLiteral("--json")});
        else if (view_.page == "events") readEvents();
    }
    void readEvents()
    {
        if (readingEvents_) return;
        readingEvents_ = true;
        run({QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("500"), QStringLiteral("--json")}, [this](int code, const QByteArray& out, const QString& error) {
            readingEvents_ = false;
            events_.clear();
            for (const auto& row : out.split('\n')) {
                const auto one = QJsonDocument::fromJson(row).object();
                if (one.isEmpty()) continue;
                const auto when = QDateTime::fromString(one.value("time").toString(), Qt::ISODateWithMs).toLocalTime().toString(QStringLiteral("d MMM HH:mm:ss"));
                events_.append({when.leftJustified(17) + one.value("text").toString(), one.value("ok").toBool() ? screen::ink::Plain : screen::ink::Warn});
            }
            if (code && !error.isEmpty()) events_.append({QString(17, ' ') + error, screen::ink::Warn});
            refresh();
        });
    }

    // One order at a time. What it says stays on its page; on the board it passes in the bar at the bottom.
    void order(const QStringList& words, const QString& meanwhile)
    {
        const auto say = [this, page = view_.page](const QStringList& lines, const char* style) {
            if (view_.page != page || lines.isEmpty()) return;
            if (page == "board") return note(app::shortCardName(lines.last()), style == screen::ink::Warn);
            answer_.clear();
            for (const auto& line : lines) answer_.append({line, style});
            refresh();
        };
        if (order_) return say({QStringLiteral("The order before this one is still at work.")}, screen::ink::Warn);
        say({meanwhile}, screen::ink::Quiet);
        const auto told = std::make_shared<QStringList>();
        order_ = run(words, [this, told, say, shown = words.value(0) == "corpus" || words.value(0) == "link"](int code, const QByteArray& out, const QString& error) {
            order_ = nullptr;
            const auto lines = *told + QString::fromUtf8(out).split('\n', Qt::SkipEmptyParts) + error.split('\n', Qt::SkipEmptyParts);
            if (state_.isEmpty()) lost(!missing_, why_);
            else read();
            if (shown && !code) answer_.clear(); // the page itself says how things stand now
            else say(lines.isEmpty() ? QStringList{code ? QStringLiteral("It did not answer.") : QStringLiteral("Done.")} : lines, code ? screen::ink::Warn : screen::ink::Good);
            refresh();
        }, [told, say](const QString& line) {
            if (line.isEmpty()) return;
            *told << line;
            say({line}, screen::ink::Plain);
        });
    }
    void talk(const QStringList& words)
    {
        console_.close();
        talk_(words);
        if (!console_.open()) return QCoreApplication::exit(1);
        read();
        draw();
    }

    struct Page { QString title; QVector<screen::Line> told; QVector<screen::Choice> items; };
    Page page() const
    {
        using screen::Line;
        namespace ink = screen::ink;
        Page out;
        const auto text = [&out](const QString& all, const char* style = ink::Plain) { for (const auto& line : all.split('\n', Qt::SkipEmptyParts)) out.told.append(Line{line, style}); };
        const auto item = [&out](const QString& key, const QString& label, const QString& hint) { out.items.append({key, label, hint}); };
        const auto known = [&](const QJsonObject& from, const QString& waiting) {
            if (from.isEmpty()) text(waiting, ink::Quiet);
            else if (from.contains("problem")) text(from.value("problem").toString(), ink::Warn);
            else return true;
            return false;
        };
        const auto& name = view_.page;
        if (name == "menu") {
            out.title = QStringLiteral("Menu");
            item(QStringLiteral("page:cards"), QStringLiteral("Graphics cards"), QStringLiteral("Start or stop each card. A card always finishes its ticket."));
            item(QStringLiteral("page:wallet"), QStringLiteral("Wallet"), QStringLiteral("Balance, the public address that mining pays to, a checked copy of the wallet."));
            item(QStringLiteral("page:computers"), QStringLiteral("My computers"), QStringLiteral("Link this computer with another of yours, and choose which may give orders."));
            item(QStringLiteral("page:corpus"), QStringLiteral("Extra corpus"), QStringLiteral("Keep every large gap of every audited ticket, for research."));
            item(QStringLiteral("page:updates"), QStringLiteral("Updates"), QStringLiteral("Look for a new version and install it."));
            item(QStringLiteral("page:events"), QStringLiteral("Events"), QStringLiteral("What happened lately: tickets, audits, Golds, warnings."));
            item(QStringLiteral("page:startup"), QStringLiteral("Start with the computer"), QStringLiteral("Open Horizon by itself, without a window, when you sign in."));
            item(QStringLiteral("page:close"), QStringLiteral("Close Horizon"), QStringLiteral("Mining and the node stop properly. Leaving this screen does not stop them."));
        } else if (name == "cards") {
            out.title = QStringLiteral("Graphics cards");
            int on = 0;
            for (const auto& each : cards()) {
                const auto card = each.toObject();
                const bool runs = card.value("mining").toBool() || card.value("waiting").toBool();
                on += runs;
                const auto now = work(card);
                item(orderFor(card), app::shortCardName(card.value("name").toString()),
                     card.value("stopping").toBool() ? QStringLiteral("Stops after its ticket.")
                     : runs ? (now.isEmpty() ? QStringLiteral("On, waiting for work.") : now + '.') + QStringLiteral(" Open: stop it after this ticket.")
                            : QStringLiteral("Off. Open: start mining with it."));
            }
            if (cards().isEmpty()) text(QStringLiteral("No graphics card found on this computer."), ink::Quiet);
            if (cards().size() > 1 && on < cards().size()) item(QStringLiteral("start"), QStringLiteral("Start all"), QStringLiteral("Every card of this computer mines."));
            if (cards().size() > 1 && on > 0) item(QStringLiteral("stop"), QStringLiteral("Stop all"), QStringLiteral("Each card finishes its ticket first: nothing is lost."));
        } else if (name == "wallet") {
            out.title = QStringLiteral("Wallet");
            const auto wallet = state_.value("wallet").toObject();
            const auto unit = ' ' + wallet.value("unit").toString();
            if (wallet.isEmpty()) text(QStringLiteral("The balance is not known yet, or the amounts are hidden in Horizon."), ink::Quiet);
            else text(QStringLiteral("Balance      ") + wallet.value("balance").toString() + unit + (wallet.contains("maturing") ? QStringLiteral("\nMaturing     ") + wallet.value("maturing").toString() + unit : QString{}));
            const auto address = state_.value("mining_address").toString();
            text(QStringLiteral("Mining pays  ") + (address.isEmpty() ? QStringLiteral("The address is made when this computer mines for the first time.") : address));
            item(QStringLiteral("backup"), QStringLiteral("Save a copy of the wallet"), QStringLiteral("A checked file in %1. For another folder: " PGN_COMMAND " backup FOLDER").arg(QDir::toNativeSeparators(QDir::homePath())));
            if (!address.isEmpty()) item(QStringLiteral("address"), QStringLiteral("Show the address to copy it"), QStringLiteral("Alone in the terminal, so that the mouse can select it."));
        } else if (name == "computers") {
            out.title = QStringLiteral("My computers");
            if (known(links_, QStringLiteral("Reading..."))) {
                text(computersText(links_));
                if (links_.value("window").toBool()) text(QStringLiteral("Horizon has a window here: link computers there, under PROFILE, Your computers."), ink::Quiet);
                else if (!links_.value("off").toBool()) item(QStringLiteral("link"), QStringLiteral("Link another computer"), QStringLiteral("A code, the same number read on both, then what the other one may do here."));
                for (const auto& each : links_.value("computers").toArray()) {
                    const auto one = each.toObject();
                    const auto called = one.value("name").toString();
                    if (one.value("here").toBool()) continue;
                    if (!links_.value("window").toBool()) item(QStringLiteral("allow:") + called, QStringLiteral("What %1 may do here").arg(called), QStringLiteral("See each card, or also start it and stop it after its ticket."));
                    item(QStringLiteral("remove:") + called, QStringLiteral("Unlink %1").arg(called), QStringLiteral("Both computers forget each other. Asked once more before it is done."));
                }
                if (links_.value("off").toBool()) { if (!links_.value("window").toBool()) item(QStringLiteral("access:on"), QStringLiteral("Allow remote access again"), QStringLiteral("With the rights given before.")); }
                else item(QStringLiteral("access:off"), QStringLiteral("Stop all remote access"), QStringLiteral("At once: no other computer sees or commands a card here."));
            }
        } else if (name == "corpus") {
            out.title = QStringLiteral("Extra corpus");
            if (known(corpus_, QStringLiteral("Reading..."))) {
                text(corpusText(corpus_, Style{}));
                if (corpus_.value("state") == "off") item(QStringLiteral("corpus:on"), QStringLiteral("Turn it on"), QStringLiteral("In the folder above. For another folder: " PGN_COMMAND " corpus on FOLDER"));
                else item(QStringLiteral("corpus:off"), QStringLiteral("Turn it off"), QStringLiteral("The lists already saved stay where they are."));
            }
        } else if (name == "updates") {
            out.title = QStringLiteral("Updates");
            if (known(update_, QStringLiteral("Looking for a new version..."))) text(update_.value("text").toString());
            if (update_.value("state") == "update") item(QStringLiteral("install"), QStringLiteral("Install it"), QStringLiteral("Mining pauses while Horizon restarts."));
            if (!update_.isEmpty() && !order_) item(QStringLiteral("page:updates"), QStringLiteral("Look again"), QStringLiteral("Asks the PGN repository."));
        } else if (name == "startup") {
            out.title = QStringLiteral("Start with the computer");
            item(QStringLiteral("service:install"), QStringLiteral("Open Horizon at sign-in"), QStringLiteral("Without a window. Mining goes on as it was when Horizon closed."));
            item(QStringLiteral("service:remove"), QStringLiteral("No longer open it at sign-in"), QStringLiteral("A Horizon that runs goes on."));
        } else if (name == "close") {
            out.title = QStringLiteral("Close Horizon");
            text(QStringLiteral("The cards finish what they must, then the node closes. Mining stops until Horizon is opened again."));
            item(QStringLiteral("back"), QStringLiteral("Keep it open"), QStringLiteral("Nothing changes."));
            item(QStringLiteral("quit"), QStringLiteral("Close Horizon"), QStringLiteral("Mining stops on this computer."));
        } else if (name == "closed") {
            out.title = QStringLiteral("Horizon is closed");
            text(QStringLiteral("Nothing is mined on this computer until it is open again."), ink::Quiet);
            item(QStringLiteral("open:hidden"), QStringLiteral("Open without a window"), QStringLiteral("The node and mining, followed from this screen."));
            if (desktop()) item(QStringLiteral("open"), QStringLiteral("Open with its window"), QStringLiteral("On the desktop of this computer."));
            item(QStringLiteral("setup"), QStringLiteral("First questions"), QStringLiteral("Full Node or Light Miner, your public name, mining."));
            item(QStringLiteral("page:startup"), QStringLiteral("Start with the computer"), QStringLiteral("Open Horizon by itself, without a window, when you sign in."));
            item(QStringLiteral("page:events"), QStringLiteral("Events"), QStringLiteral("What happened before it closed."));
        } else {
            out.title = QStringLiteral("Horizon");
            text(why_.isEmpty() ? QStringLiteral("Reading Horizon...") : why_, ink::Quiet);
        }
        if (!answer_.isEmpty()) {
            if (!out.told.isEmpty()) out.told.append(Line{});
            out.told += answer_;
        }
        return out;
    }
    static bool desktop()
    {
#ifdef Q_OS_WIN
        return true;
#else
        return !qEnvironmentVariableIsEmpty("DISPLAY") || !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
#endif
    }

    void draw()
    {
        const auto size = console_.size();
        const int width = std::max(40, size.width()), height = std::max(10, size.height());
        view_.now = QDateTime::currentDateTime();
        const auto sheet = view_.page == "board" ? screen::board(state_, view_, width, height)
            : view_.page == "events" ? screen::events(state_, view_, events_, width, height)
            : [&] { const auto one = page(); view_.line = std::clamp<int>(view_.line, 0, std::max<int>(0, int(one.items.size()) - 1));
                    items_ = one.items;
                    return screen::choices(state_, view_, one.title, one.items, one.told, width, height); }();
        switch_ = orderFor(cards().at(view_.card).toObject());
        places_ = sheet.places();
        drawn_ = size;
        console_.paint(sheet.lines());
    }

    void hear(const Event& event)
    {
        if (console_.size() != drawn_) places_.clear(); // the page is drawn again at the new size first
        const auto at = [this](int x, int y) { for (const auto& place : places_) if (place.holds(x, y)) return place.key; return QString{}; };
        if (event.kind == Event::Move) {
            const bool changed = at(view_.mouseX, view_.mouseY) != at(event.x, event.y);
            view_.mouseX = event.x;
            view_.mouseY = event.y;
            if (changed) refresh();
            return;
        }
        if (event.kind == Event::Press) {
            view_.mouseX = event.x;
            view_.mouseY = event.y;
            return act(at(event.x, event.y));
        }
        if (event.kind == Event::Wheel) return move(event.turn, view_.page == "events" ? 3 : 1);
        const auto& key = event.key;
        if (key == "LEAVE" || key == "Q") return act(QStringLiteral("leave"));
        if (key == "ESC" || key == "LEFT") return act(QStringLiteral("back"));
        if (key == "UP" || key == "DOWN") return move(key == "UP" ? -1 : 1, 1);
        if (key == "PGUP" || key == "PGDN") return move(key == "PGUP" ? -1 : 1, view_.page == "events" ? screen::eventRows(console_.size().height()) - 1 : 5);
        if (key == "HOME" || key == "END") return move(key == "HOME" ? -1 : 1, 100000);
        if (key == "M") return state_.isEmpty() ? void() : go(QStringLiteral("menu"));
        if (key == "E") return go(QStringLiteral("events"));
        if (view_.page == "board") {
            if (key == "S" || key == "P") return press(QStringLiteral("switch"));
            if (const int number = key.toInt(); number > 0) return press(QStringLiteral("card:%1").arg(number - 1));
            if (key == "ENTER") return go(QStringLiteral("menu"));
        } else if (key == "ENTER" || key == "RIGHT") press(QStringLiteral("line:%1").arg(view_.line));
        else if (const int number = key.toInt(); number > 0) press(QStringLiteral("line:%1").arg(number - 1));
    }
    // A key does what the screen shows now, as a click does.
    void press(const QString& key)
    {
        if (std::any_of(places_.cbegin(), places_.cend(), [&](const auto& place) { return place.key == key; })) act(key);
    }
    void move(int way, int steps)
    {
        if (view_.page == "events") view_.first = std::clamp(view_.first - way * steps, 0, std::max(0, int(events_.size()) - screen::eventRows(console_.size().height())));
        else if (view_.page == "board") view_.card = std::clamp<int>(view_.card + way, 0, std::max<int>(0, int(cards().size()) - 1));
        else view_.line = std::clamp<int>(view_.line + way * steps, 0, std::max<int>(0, int(page().items.size()) - 1));
        refresh();
    }
    void act(const QString& key)
    {
        const auto word = key.section(':', 0, 0), rest = key.section(':', 1);
        if (key.isEmpty()) return;
        if (key == "leave") return QCoreApplication::quit();
        if (key == "back") {
            if (view_.page == "board" || view_.page == "closed" || view_.page == "opening") return;
            if (view_.page == "menu") menuLine_ = view_.line;
            return go(state_.isEmpty() ? missing_ ? QStringLiteral("closed") : QStringLiteral("opening") : view_.page == "menu" ? QStringLiteral("board") : QStringLiteral("menu"));
        }
        if (key == "menu" || key == "events") return go(key);
        if (key == "earlier" || key == "later") return move(key == "earlier" ? -1 : 1, screen::eventRows(console_.size().height()) - 1);
        if (word == "card") { view_.card = rest.toInt(); return refresh(); }
        if (word == "line") {
            const int at = rest.toInt();
            if (at < 0 || at >= items_.size()) return;
            view_.line = at;
            if (view_.page == "menu") menuLine_ = at;
            return choose(QString(items_.at(at).key)); // as drawn; a copy, the page may change under it
        }
        if (key == "switch") return choose(QString(switch_));
    }
    void choose(const QString& key)
    {
        const auto word = key.section(':', 0, 0), rest = key.section(':', 1);
        if (word == "page") return go(rest);
        if (key == "back") return act(key);
        if (word == "card-stop" || word == "card-start") {
            if (rest.isEmpty()) return;
            const auto card = cards().at(place(rest)).toObject();
            if (card.isEmpty()) return note(QStringLiteral("This card is no longer there."), true);
            if (card.value("stopping").toBool()) return;
            const bool runs = word == "card-stop";
            return order({runs ? QStringLiteral("stop") : QStringLiteral("start"), rest}, runs ? QStringLiteral("Asking it to stop after its ticket...") : QStringLiteral("Starting..."));
        }
        if (key == "start" || key == "stop") return order({key}, key == "start" ? QStringLiteral("Starting every card...") : QStringLiteral("Asking every card to stop after its ticket..."));
        if (key == "backup") return order({key}, QStringLiteral("Saving and checking the copy..."));
        if (word == "corpus") return order({word, rest}, rest == "on" ? QStringLiteral("Turning it on...") : QStringLiteral("Turning it off..."));
        if (word == "access") return order({QStringLiteral("link"), rest}, QStringLiteral("One moment..."));
        if (word == "service") return order({word, rest}, QStringLiteral("One moment..."));
        if (key == "install") return order({QStringLiteral("update"), key}, QStringLiteral("Preparing the update..."));
        if (key == "quit") return order({key}, QStringLiteral("Closing..."));
        if (word == "open") return order(rest.isEmpty() ? QStringList{word} : QStringList{word, QStringLiteral("--no-window")}, QStringLiteral("Horizon is opening..."));
        if (key == "address" || key == "setup" || key == "link") return talk({key});
        if (word == "allow" || word == "remove") return talk({QStringLiteral("link"), word, rest});
    }

    std::function<int(const QStringList&)> talk_;
    Console console_;
    QTimer paint_, clock_;
    screen::View view_{QStringLiteral("opening")};
    QVector<screen::Place> places_;
    QSize drawn_;
    QVector<screen::Choice> items_; // of the page drawn last
    QString switch_;                // the order of the card chosen on the board, as drawn last
    QJsonObject state_, links_, corpus_, update_;
    QVector<screen::Line> events_, answer_;
    QPointer<QProcess> order_;
    QString why_;
    QSize size_;
    qint64 second_{}, noteUntil_{};
    int menuLine_{};
    bool missing_{}, readingEvents_{};
};

}
