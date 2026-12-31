#pragma once
// The other computers of this person. The device service (remote_device_service.py) is the only one that speaks with them,
// through the Core of this computer; this file gives it what the person does and what the cards of this computer do, and
// gives the window, tab 01 and the chat profile what it answers. An order that arrives goes through the doors of tab 01.
#include "app/card_name.h"
#include "app/horizon_corpus.h"
#include "app/horizon_home.h"
#include "diagnostics/flight_recorder.h"
#include "engine/runtime_host/mining_card_identity.h"
#include "ui/computers_dialog.h"
#include "ui/date_text.h"
#include "ui/mining_canvas.h"
#include "ui/mining_results_view.h"
#include "ui/mining_ticket_progress.h"
#include "ui/public_profile_button.h"
#include "ui/render/remote_card.h"
#include "ui/render/remote_work.h"
#include "ui/screenless.h"
#include "ui/social_view.h"
#include "wallet/core_runtime.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#include <QUuid>

#include <utility>

namespace pgn::app {

class HorizonDevices final : public QObject {
public:
    HorizonDevices(QWidget* window, wallet::CoreRuntime* core, QWidget* canvas, ui::MiningTicketProgress* rail, QWidget* results, ui::SocialView* social, const QString& installation, QString genesis)
        : QObject(window), window_(window), core_(core), canvas_(canvas), rail_(rail), results_(results), social_(social), genesis_(std::move(genesis)),
          directory_(QDir(horizonStateRoot()).filePath("computers/" + genesis_.toLower())), worker_(this), clock_(this)
    {
        worker_.setObjectName("pgn-devices-worker");
        worker_.setProgram(corpusHost(installation));
        worker_.setStandardErrorFile(QProcess::nullDevice());
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] { listen(); });
        connect(&worker_, &QProcess::finished, this, [this](int code) { ended(code); });
        ui::bindRemoteMiningControls(canvas_, [this](const QString& computer, const QString& card, const QString& request, bool on) {
            asked_.insert(request, card);
            if (!say({{"op", "order"}, {"device", computer}, {"card", cardToken(card, computer)}, {"action", on ? "start" : "stop"}, {"id", request}}))
                answered(request, false, "The computers of this person are not connected right now. Nothing was asked.");
        });
        connect(&clock_, &QTimer::timeout, this, [this] { beat(); });
        clock_.start(1000);
    }
    ~HorizonDevices() override
    {
        worker_.disconnect(this);
        if (worker_.state() == QProcess::NotRunning) return;
        worker_.closeWriteChannel();  // the service ends with this pipe
        if (!worker_.waitForFinished(700)) worker_.kill();
    }

    std::function<bool()> shownElsewhere; // whether the card of the notification area shows them, the window being away
    std::function<void()> onCards;        // what is known of the cards of the other computers changed, or grew too old
    // The card tab 01 shows changes with what the other computers show here: said after each change.
    std::function<void()> onWork;
    QStringList workingCards() const
    {
        QStringList out;
        for (const auto& work : works_) if (rail_ && rail_->workSources().contains(work.card)) out << work.card;
        return out;
    }

    // Rebuild lists with a card of another computer: asked under the same permission as start.
    std::function<void(const QString& card, const QString& from, std::function<void(bool, const QString&)>)> onRecover;
    void recover(const QString& computer, const QString& card, std::function<void(bool, const QString&)> done)
    {
        const auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (say({{"op", "order"}, {"device", computer}, {"card", cardToken(card, computer)}, {"action", "recover"}, {"id", request}})) recovering_.insert(request, std::move(done));
        else done(false, "Your computers are not connected right now. Nothing was asked.");
    }

    void open()
    {
        if (!dialog_) {
            ui::ComputersActions act;
            act.add = [this] { say({{"op", "add"}}); };
            act.cancel = [this] { say({{"op", "cancel"}}); };
            act.finish = [this] { say({{"op", "finish"}}); };
            act.join = [this](const QString& code) { say({{"op", "join"}, {"code", code}}); };
            act.compared = [this](bool same) { say({{"op", "compared"}, {"same", same}}); };
            act.remove = [this](const QString& device) { say({{"op", "remove"}, {"device", device}}); };
            act.allow = [this](const QString& device, const QVector<ui::ComputerCard>& cards) {
                QJsonArray rows;
                for (const auto& card : cards) rows.append(QJsonObject{{"id", card.id}, {"see", card.see}, {"command", card.command}});
                say({{"op", "allow"}, {"device", device}, {"cards", rows}});
            };
            act.stopAll = [this] { access(false); };
            act.allowAgain = [this] { access(true); };
            dialog_ = new ui::ComputersDialog(std::move(act), window_);
        }
        show();
        dialog_->show();
        dialog_->raise();
        dialog_->activateWindow();
    }

#ifdef PGN_WITHOUT_WINDOW
    // The same list and the same steps for a command given on this computer (`pgn link`). What it knows is told back;
    // the identities of the chat are left out. With a window, rights are given there, by the person in front of it.
    QJsonObject steer(const QJsonObject& wish)
    {
        static const QStringList known{"add", "join", "compared", "allow", "cancel", "finish", "remove"};
        const auto op = wish.value("op").toString();
        if (op == "off" || op == "on") { // needs neither the node nor the network
            access(op == "on");
            return {{"done", problem_.isEmpty()}, {"reason", problem_}, {"off", refused()}};
        }
        const bool taken = op.isEmpty() || (known.contains(op) && say(wish));
        auto now = state_;
        if (state_.isEmpty() || !taken) return {{"done", false}, {"reason", problem_.isEmpty() ? QStringLiteral("Waiting for the node of this computer.") : problem_}};
        QJsonArray computers;
        for (const auto& value : state_.value("computers").toArray()) { auto one = value.toObject(); one.remove("subject"); computers.append(one); }
        now.insert("computers", computers);
        now.insert("off", refused() || state_.value("off").toBool());
        if (!problem_.isEmpty()) now.insert("problem", problem_);
        now.insert("done", problem_.isEmpty());
        if (!problem_.isEmpty()) now.insert("reason", problem_);
        return now;
    }
#endif

private:
    struct Work { QString computer, card, name; QJsonObject frame; qint64 ageMs{}; QElapsedTimer received; bool old{}; };
    static QString cardToken(QString identity, const QString& computer = {})
    {
        const auto suffix = QStringLiteral("@") + computer;
        if (!computer.isEmpty() && identity.endsWith(suffix)) identity.chop(suffix.size());
        return QString::fromStdString(miningCardToken(identity.toStdString()));
    }
    static QString cardIdentity(const QString& token)
    {
        return QString::fromStdString(miningCardIdentityFromToken(token.toStdString()));
    }
    QString offFile() const { return QDir(directory_).filePath("remote-access-off"); }
    bool refused() const { return forbidden_ || QFileInfo::exists(offFile()); }

    // Everything is refused as soon as this file exists: it needs neither the service nor the network.
    void access(bool allowed)
    {
        bool done = QDir().mkpath(directory_);
        if (allowed) done = QFile::remove(offFile()) || !QFileInfo::exists(offFile());
        else if (done && !QFileInfo::exists(offFile())) {
            QSaveFile file(offFile());
            done = file.open(QIODevice::WriteOnly) && file.commit();
        }
        if (!allowed || done) {
            forbidden_ = !allowed;
            say({{"op", "forbid"}, {"on", forbidden_}});
        }
        problem_ = done ? QString() : allowed ? QStringLiteral("Remote access stays off: its file could not be removed from this disk.")
                                              : QStringLiteral("The refusal could not be written on this disk. It holds until Horizon closes.");
        diagnostics::recordEvent(allowed ? "remote_access_allowed" : "remote_access_off", {{"written", done}});
        show();
    }

    bool say(const QJsonObject& line)
    {
        if (worker_.state() != QProcess::Running) return false;
        const auto bytes = QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
        return worker_.write(bytes) == bytes.size();
    }

    void beat()
    {
        const auto connection = core_ && !servicesHeld(window_) ? core_->localCorpusConnection() : QJsonObject{};
        if (connection.value("genesis").toString() != genesis_) {
            if (worker_.state() != QProcess::NotRunning) worker_.closeWriteChannel();
            return;
        }
        const QStringList arguments{"--remote-devices", "--directory", directory_, "--network", genesis_,
            "--core-port", QString::number(connection.value("rpc_port").toInt()), "--core-credential", connection.value("cookie_file").toString()};
        if (worker_.state() == QProcess::NotRunning) {
            if (QDateTime::currentMSecsSinceEpoch() < again_) return;
            again_ = QDateTime::currentMSecsSinceEpoch() + 5000;
            told_ = toldCorpus_ = {};
            watching_.reset();
            refusalSaid_ = false;
            heard_.clear();
            worker_.setArguments(arguments);
            worker_.start();
            return;
        }
        if (worker_.state() != QProcess::Running) return;
        if (arguments != worker_.arguments()) { worker_.closeWriteChannel(); return; }
        // Said before the cards, to each service that starts: the refusal holds even when its file could not be written.
        if (!refusalSaid_) refusalSaid_ = say({{"op", "forbid"}, {"on", forbidden_}});
        if (!refusalSaid_) return;
        const QJsonObject me{{"op", "me"}, {"name", QSysInfo::machineHostName()}, {"subject", social_ ? social_->ownSubject() : QString{}}};
        if (me != told_ && say(me)) told_ = me;
        const auto corpus = window_->property("pgn_extra_corpus_summary").toJsonObject();
        if (!corpus.isEmpty() && corpus != toldCorpus_ && say({{"op", "corpus"}, {"corpus", corpus}})) toldCorpus_ = corpus;
        QJsonArray cards;
        const auto scopes = results_ ? ui::miningScopesOfThisComputer(results_) : QJsonObject{};
        for (const auto& value : ui::miningCardsOfThisComputer(canvas_)) {
            auto card = value.toObject();
            const auto id = card.value("id").toString();
            if (rail_) {
                const bool attached = id.compare(canvas_->property("pgn_managed_source_device").toString(), Qt::CaseInsensitive) == 0;
                auto view = card.value("view").toObject();
                if (const auto work = ui::remoteWork(rail_->workFrame(attached ? "GPU" : id), scopes); !work.isEmpty()) view.insert("work", work);
                card.insert("view", view);
            }
            for (const auto* own : {"wanted", "recovery"}) card.remove(own); // for the command line of this computer only
            const auto token = cardToken(id);
            if (token.isEmpty()) continue;
            card.insert("id", token);
            card.insert("name", shortCardName(card.value("name").toString()));
            cards.append(card);
        }
        say({{"op", "cards"}, {"cards", cards}});
        age();
        // The PGN tab, tab 01 and Home show these cards: they are followed as long as the window is there, whatever its page.
        const bool watching = (window_->isVisible() && !window_->isMinimized()) || (shownElsewhere && shownElsewhere());
        if (watching != watching_ && say({{"op", "watch"}, {"on", watching}})) watching_ = watching;
    }

    void listen()
    {
        heard_ += worker_.readAllStandardOutput();
        for (qsizetype end; (end = heard_.indexOf('\n')) >= 0; heard_.remove(0, end + 1)) {
            const auto line = QJsonDocument::fromJson(heard_.left(end)).object();
            const auto event = line.value("event").toString();
            if (event == "state") {
                state_ = line;
                window_->setProperty("pgn_linked_corpora", line.value("computers").toArray());
                QStringList silent;
                for (const auto& each : line.value("computers").toArray())
                    if (!each.toObject().value("online").toBool()) silent << each.toObject().value("name").toString();
                if (canvas_ && canvas_->property("pgn_silent_computers").toStringList() != silent) {
                    canvas_->setProperty("pgn_silent_computers", silent);
                    if (rail_) rail_->update();
                }
                show();
                settle();
            } else if (event == "cards") present(line);
            else if (event == "order") obey(line);
            else if (event == "receipt") {
                const auto how = line.value("state").toString();
                const auto reason = line.value("reason").toString();
                answered(line.value("id").toString(), how == "done", reason.isEmpty() && how != "done" ? QStringLiteral("The other computer did not say what happened.") : reason);
            } else if (event == "linked" || event == "unlinked") {
                const auto device = line.value("device").toString(), subject = line.value("subject").toString();
                diagnostics::recordEvent(event == "linked" ? "computer_linked" : "computer_removed", {{"computer", device.left(16)}});
                if (event == "unlinked") {
                    shown_.remove(device);
                    ui::presentRemoteCards(canvas_, device, {}, 0, {});
                    if (onCards) onCards();
                    follow(device, {}, {}, 0);
                    leave(subject);
                }
            } else if (event == "problem") {
                diagnostics::recordEvent("remote_devices_problem", {{"reason", line.value("text")}});
            }
        }
        if (heard_.size() > 4 * 1024 * 1024) worker_.kill();  // no line of the service is that long
    }

    void present(const QJsonObject& line)
    {
        const auto device = line.value("device").toString();
        QJsonArray cards;
        QStringList ids;
        bool measured = true;
        for (const auto& value : line.value("cards").toArray()) {
            auto card = value.toObject();
            auto identity = cardIdentity(card.value("id").toString());
            if (identity.isEmpty()) continue;
            // A PCI address identifies a slot on one computer.
            if (identity.startsWith("OPENCL-PCI-")) identity += QStringLiteral("@") + device;
            card.insert("id", identity);
            measured = measured && card.value("view").isObject();
            ids << card.value("id").toString();
            cards.append(card);
        }
        // Asked while nobody looks at tab 01, the other computer sends no measure: what is drawn keeps its own age.
        if (!measured && ids == shown_.value(device)) return;
        shown_.insert(device, ids);
        ui::presentRemoteCards(canvas_, device, line.value("name").toString(), line.value("age_ms").toInteger(), cards);
        if (onCards) onCards();
        follow(device, line.value("name").toString(), cards, line.value("age_ms").toInteger());
    }

    // The ticket of each card of another computer, in the rail and the tables of tab 01 like those of this computer.
    void follow(const QString& computer, const QString& name, const QJsonArray& cards, qint64 ageMs)
    {
        if (!rail_) return;
        QSet<QString> here;
        for (const auto& value : cards) {
            const auto card = value.toObject();
            const auto id = card.value("id").toString();
            if (!ui::remoteMiningCard(canvas_, computer, id)) continue;  // a card of this computer, or one another computer shows
            here.insert(id.toLower());
            Work work{computer, id, name + QString::fromUtf8(" · ") + shortCardName(card.value("name").toString()), card.value("view").toObject().value("work").toObject(), ageMs, {}, false};
            if (work.frame.isEmpty()) continue;
            work.received.start();
            works_.insert(id.toLower(), work);
        }
        for (auto each = works_.begin(); each != works_.end();) {
            if (each->computer != computer || here.contains(each.key())) { ++each; continue; }
            const auto card = each->card;
            each = works_.erase(each);
            rail_->forgetWorkSource(card);
        }
        for (auto& work : works_) if (work.computer == computer) show(work);
        if (onWork) onWork();
    }
    void show(Work& work)
    {
        work.old = work.ageMs + work.received.elapsed() > ui::RemoteCard::FreshMs;
        if (const auto frame = ui::readRemoteWork(work.card, work.name, work.frame, !work.old); !frame.isEmpty()) rail_->present(frame);
    }
    void age()
    {
        bool lost = false;
        for (auto& work : works_)
            if (!work.old && work.ageMs + work.received.elapsed() > ui::RemoteCard::FreshMs) { show(work); lost = true; }
        if (lost && onCards) onCards();
    }

    void obey(const QJsonObject& line)
    {
        const auto id = line.value("id").toString(), card = cardIdentity(line.value("card").toString()), from = line.value("name").toString();
        const bool recover = line.value("action") == "recover", start = recover || line.value("action") == "start";
        const auto settled = [weak = QPointer<HorizonDevices>(this), id, card, from, what = line.value("action").toString()](bool done, const QString& reason) {
            diagnostics::recordEvent("remote_order", {{"device", card}, {"from", from}, {"action", what}, {"done", done}, {"reason", reason}});
            if (weak) weak->say({{"op", "order_result"}, {"id", id}, {"done", done}, {"reason", reason}});
        };
        // The click is as old as the time this order waited here: a card never starts long after it.
        const auto waited = QDateTime::currentMSecsSinceEpoch() - line.value("at_ms").toInteger();
        if (refused()) settled(false, "Remote access is off on that computer.");
        else if (start && (waited < -5000 || waited > 45000)) settled(false, "Horizon did not answer in time on that computer. Nothing was started.");
        else if (window_->property("pgn_closing").toBool() || window_->property("pgn_update_shutdown").toBool()) settled(false, "Horizon is closing there.");
        else if (!recover) ui::obeyMiningOrder(canvas_, card, start, from, settled);
        else if (onRecover) onRecover(card, from, settled);
        else settled(false, "Recovery is not available on that computer.");
    }

    void answered(const QString& request, bool done, const QString& reason)
    {
        if (const auto recovery = recovering_.take(request)) recovery(done, reason);
        const auto card = asked_.take(request);
        if (!card.isEmpty()) ui::resolveDeviceControl(canvas_, card, request, done, reason);
    }

    void ended(int code)
    {
        heard_.clear();
        if (code == 2) again_ = QDateTime::currentMSecsSinceEpoch() + 60000;  // the node of this computer has no such lane
        for (const auto& recovery : std::exchange(recovering_, {})) recovery(false, "No answer from the other computer.");
        const auto lost = std::exchange(asked_, {});
        for (auto it = lost.cbegin(); it != lost.cend(); ++it)
            ui::resolveDeviceControl(canvas_, it.value(), it.key(), false, "No answer from the other computer. Its card shows its real state when it is back.");
        state_ = {};
        show();
    }

    // The chat profiles of one person name each other, each signed by its own computer.
    void settle()
    {
        if (!social_ || state_.isEmpty()) return;
        QStringList linked;
        for (const auto& value : state_.value("computers").toArray()) {
            const auto row = value.toObject();
            if (!row.value("here").toBool() && !row.value("subject").toString().isEmpty()) linked << row.value("subject").toString();
        }
        QSettings settings(horizonSettingsFile(), QSettings::IniFormat);
        const auto before = settings.value(leftKey()).toStringList();
        auto left = before;
        for (const auto& subject : linked) left.removeAll(subject);
        if (left != before) settings.setValue(leftKey(), left);
        social_->setOwnComputers(linked, left);
    }
    void leave(const QString& subject)
    {
        if (subject.isEmpty()) return;
        QSettings settings(horizonSettingsFile(), QSettings::IniFormat);
        auto left = settings.value(leftKey()).toStringList();
        left.removeAll(subject);
        left.append(subject);
        settings.setValue(leftKey(), left.mid(std::max<qsizetype>(0, left.size() - 32)));
    }
    static QString leftKey() { return "computers/left"; }

    void show()
    {
        if (!dialog_) return;
        using Step = ui::ComputersState::Step;
        static const QHash<QString, Step> steps{{"list", Step::List}, {"code", Step::Code}, {"compare", Step::Compare}, {"allow", Step::Allow},
            {"waiting", Step::Waiting}, {"linked", Step::Linked}, {"failed", Step::Failed}};
        ui::ComputersState out;
        out.accessOff = refused() || state_.value("off").toBool();
        if (state_.isEmpty()) {
            out.computers = {{"here", QSysInfo::machineHostName(), {}, true, true, {}, {}, {}}};
            out.busy = true;
            out.problem = problem_.isEmpty() ? QStringLiteral("Waiting for the node of this computer.") : problem_;
            dialog_->present(out);
            return;
        }
        out.step = steps.value(state_.value("step").toString(), Step::List);
        out.busy = state_.value("busy").toBool();
        out.code = state_.value("code").toString();
        out.number = state_.value("number").toString();
        out.other = state_.value("other").toString();
        out.problem = problem_.isEmpty() ? state_.value("problem").toString() : problem_;
        const auto rights = [](const QJsonArray& rows) {
            QVector<ui::ComputerCard> cards;
            for (const auto& value : rows) {
                const auto row = value.toObject();
                cards.append({row.value("id").toString(), row.value("name").toString(), row.value("see").toBool(), row.value("command").toBool()});
            }
            return cards;
        };
        out.cards = rights(state_.value("cards").toArray());
        for (const auto& value : state_.value("computers").toArray()) {
            const auto row = value.toObject();
            ui::Computer one;
            one.id = row.value("id").toString();
            one.name = row.value("name").toString();
            QStringList names;
            for (const auto& name : row.value("cards").toArray()) names << shortCardName(name.toString());
            one.cards = names.join(QString::fromUtf8(" · "));
            one.here = row.value("here").toBool();
            one.online = row.value("online").toBool();
            if (const auto seen = row.value("seen").toInteger(); seen > 0) one.seen = ui::localDateText(seen);
            one.allowed = rights(row.value("allowed").toArray());
            if (const auto asked = row.value("asked").toObject(); !asked.isEmpty()) {
                QString card = "a card";
                for (const auto& each : one.allowed) if (each.id == asked.value("card").toString()) card = each.name;
                const auto how = asked.value("state").toString();
                one.asked = (asked.value("action") == "start" ? "start " : asked.value("action") == "recover" ? "rebuild lists on " : "stop ") + card + ", " + ui::localDateText(asked.value("at").toInteger())
                    + (how == "refused" ? QString::fromUtf8(" · refused") : how == "done" ? QString() : QString::fromUtf8(" · not confirmed"));
            }
            out.computers.append(one);
        }
        dialog_->present(out);
    }

    QWidget* window_;
    QPointer<wallet::CoreRuntime> core_;
    QPointer<QWidget> canvas_;
    QPointer<ui::MiningTicketProgress> rail_;
    QPointer<QWidget> results_;
    QHash<QString, Work> works_;          // card of another computer -> its ticket
    QPointer<ui::SocialView> social_;
    QString genesis_, directory_, problem_;
    QProcess worker_;
    QTimer clock_;
    QByteArray heard_;
    QJsonObject state_, told_, toldCorpus_;
    std::optional<bool> watching_;
    bool forbidden_{}, refusalSaid_{};
    QHash<QString, QString> asked_;       // request of tab 01 -> card of the other computer
    QHash<QString, std::function<void(bool, const QString&)>> recovering_; // request -> its answer
    QHash<QString, QStringList> shown_;   // computer -> its cards in tab 01
    qint64 again_{};
    QPointer<ui::ComputersDialog> dialog_;
};

} // namespace pgn::app
