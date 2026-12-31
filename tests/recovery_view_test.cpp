#include "ui/recovery_view.h"
#include "app/horizon_recovery_state.h"
#include "app/recovery_loan.h"

#include "ui/explorer_widgets.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QFrame>
#include <QPushButton>
#include <QSlider>
#include <QTextStream>

#include <array>
#include <cstdlib>
#include <limits>

namespace {

using namespace pgn::ui;
using namespace std::chrono;
using namespace std::chrono_literals;

const QString dash = QStringLiteral("—");
const std::string chainHash = "a41f9c023d05ff7146e872e3a9d67a149f06dec1cef78d19ad04487516c31a84";
const std::string otherHash = "a41f77be3d05ff7146e872e3a9d67a149f06dec192e78d19ad04ab109fbc77be";
const sys_days epoch = year{2026}/12/1;
const std::array<RecoveryTicketId, 29> gaps{98, 251, 343, 489, 550, 744, 892, 983, 1070, 1218, 1319, 1460,
    1674, 1795, 1940, 2095, 2201, 2374, 2462, 2556, 2719, 2991, 3071, 3259, 3403, 3558, 3694, 3881, 4029};

void check(bool passed, const char* message)
{
    if (passed) return;
    QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    std::exit(1);
}

template <typename Widget>
Widget* control(RecoveryView& view, const char* key)
{
    // The test drives the normal widgets and the same callbacks as the host.
    auto* widget = view.findChild<QWidget*>(QString::fromLatin1(key));
    auto* wanted = dynamic_cast<Widget*>(widget);
    check(wanted != nullptr, key);
    return wanted;
}

RecoveryState audited()
{
    RecoveryState state;
    state.phase = RecoveryPhase::Idle;
    state.tickets.emplace();
    for (RecoveryTicketId id = 1; id <= 4131; ++id) state.tickets->push_back({id, true, {}, {}});
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        auto& ticket = (*state.tickets)[gaps[i] - 1];
        ticket.local = false;
        if (i % 3 == 0) {
            ticket.source = RecoverySource::Available;
            ticket.sourceName = "Robert’s node";
        } else if (i % 3 == 1) {
            ticket.source = RecoverySource::NoKnownSource;
        } else {
            ticket.source = RecoverySource::Available;
            ticket.sourceName = "Dejan · miner";
        }
    }
    state.peers = std::vector<RecoveryPeer>{{"robert", "Robert’s node", 4117, {}},
        {"mart", "Mart’s node", 3902, {}}, {"dejan", "Dejan · miner", 40, {}}};
    state.measuredHundredthTime = 2500ms;
    state.devices = {{"GPU-1f2e3d4c", "NVIDIA GeForce RTX 3090", true, 2500ms}, {"GPU-5a6b7c8d", "NVIDIA GeForce RTX 3060", true, 6100ms}};
    state.deviceAdmissionKnown = true;
    state.activeDevice = "GPU-1f2e3d4c";
    state.freeBytes = 84200000000;
    return state;
}

RecoveryPlan preview(const RecoveryState& state, const RecoverySelection& selection)
{
    if (!state.tickets) return {};
    RecoveryPlan plan;
    plan.tickets.emplace();
    std::uint64_t total = 0;
    auto budget = std::numeric_limits<std::uint64_t>::max();
    if (selection.scope == RecoveryScope::Duration) {
        if (!state.measuredHundredthTime) return {};
        budget = duration_cast<milliseconds>(*selection.duration).count() / state.measuredHundredthTime->count();
    }
    for (const auto& ticket : *state.tickets) {
        if (ticket.local != false || ticket.source != RecoverySource::NoKnownSource) continue;
        if (selection.scope == RecoveryScope::Zone && (ticket.id.number < *selection.firstTicket || ticket.id.number > *selection.lastTicket)) continue;
        if (selection.scope == RecoveryScope::Dates) {
            const auto date = epoch + days{std::int64_t(ticket.id.number / 150)};
            if (date < *selection.firstDate || date > *selection.lastDate) continue;
        }
        if (selection.scope == RecoveryScope::Count && plan.tickets->size() == *selection.count) break;
        if (total == budget) break;
        const auto saved = state.work && state.work->ticket == ticket.id ? state.work->saved.value_or(0) : 0;
        plan.tickets->push_back(ticket.id);
        total += std::min<std::uint64_t>(100 - saved, budget - total);
    }
    plan.hundredths = total;
    if (state.measuredHundredthTime) plan.bytes = plan.tickets->size() * 12000;
    return plan;
}

class Proof {
public:
    Proof(RecoveryView& view, QDir directory) : view_(view), directory_(std::move(directory)) {}

    QImage png(const QString& name)
    {
        QCoreApplication::processEvents();
        const auto image = view_.grab().toImage();
        check(!image.isNull() && image.size() == view_.size(), "full-size capture");
        check(image.save(directory_.filePath(name + QStringLiteral(".png"))), "write PNG");
        ++count_;
        return image;
    }

    void frames(const QString& name, bool scope = false)
    {
        check(scope ? view_.selectionAnimating() : view_.dashboardAnimating(), "expected event motion");
        const auto times = scope ? std::array{35, 115, 215, 335, 475} : std::array{40, 180, 350, 555, 770};
        QImage previous;
        int changes = 0;
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (scope) view_.holdSelection(times[i]); else view_.holdDashboard(times[i]);
            auto image = png(QStringLiteral("%1-%2").arg(name).arg(i + 1));
            if (i && previous != image) ++changes;
            previous = std::move(image);
        }
        check(changes >= 2, "five samples reveal a visible progression");
        settle();
    }

    void settle()
    {
        view_.holdDashboard(10000);
        view_.holdSelection(10000);
        QCoreApplication::processEvents();
        check(!view_.dashboardAnimating() && !view_.selectionAnimating(), "both motions end");
    }

    int count() const { return count_; }
private:
    RecoveryView& view_;
    QDir directory_;
    int count_{};
};

} // namespace

void checkRuntimeProjection()
{
    using namespace pgn::app;
    const auto row = [](const char* number, const char* report, const QJsonArray& verified) {
        return QJsonObject{{"number", number}, {"report", QJsonArray{"request", "owner", report}},
                           {"local", false}, {"verified", verified}, {"auditDate", "2026-12-25"}};
    };
    const auto first = row("4103", "aaaaaaaaa", {1, 4, 98});
    const auto second = row("4103", "bbbbbbbbb", {2});
    const auto third = row("4131", "ccccccccc", {});
    const auto shared = readRecoveryState(QJsonObject{
        {"tickets", QJsonArray{first}},
        {"peers", QJsonArray{QJsonObject{{"id", "7"}, {"name", "192.0.2.7"}, {"lists", 41}, {"incoming", QJsonObject{{"lists", 2}, {"bytes", QJsonValue()}}}},
                             QJsonObject{{"id", "9"}, {"name", ""}, {"lists", QJsonValue()}, {"incoming", QJsonValue()}}}},
        {"transfers", QJsonArray{QJsonObject{{"serial", 1798262270123.0}, {"peer", "7"}, {"ticket", 4103}, {"report", first.value("report")}, {"outgoing", true}}}}});
    check(shared.peers && *shared.peers == std::vector<RecoveryPeer>{{"7", "192.0.2.7", 41, RecoveryIncoming{2, {}}}, {"9", "", {}, {}}},
          "JSON names the other nodes, their lists and what they send");
    check(shared.transfers.size() == 1 && shared.transfers[0] == RecoveryTransfer{1798262270123ULL, "7", (*shared.tickets)[0].id, true},
          "JSON ties a transfer to its report");
    const auto payload = QJsonObject{
        {"tickets", QJsonArray{first, second, third}}, {"status", "Scan incomplete"}, {"phase", "idle"},
        {"devices", QJsonArray{QJsonObject{{"id", "GPU-a"}, {"idle", true}}, QJsonObject{{"id", "GPU-b"}, {"idle", true}}}},
        {"measuredHundredthTimeByDevice", QJsonObject{{"gpu-a", 250}, {"gpu-b", 1000}}},
        {"work", QJsonObject{{"number", "4103"}, {"report", second.value("report")}, {"current", 3}, {"step", "check"}}}};
    auto state = readRecoveryState(payload);
    check(state.tickets && state.tickets->size() == 3 && (*state.tickets)[0].id != (*state.tickets)[1].id,
          "JSON identifies two independent reports numbered 4103");
    const auto& verified = (*state.tickets)[0].verified;
    check(verified && verified->count() == 3 && verified->test(0) && verified->test(3) && verified->test(97),
          "JSON keeps noncontiguous hundredths");
    check(state.work && state.work->ticket == (*state.tickets)[1].id && state.work->saved == 1,
          "work is bound to the exact report");
    check(!state.canStart && state.status == "Scan incomplete", "stale inventory stays readable and cannot start");
    RecoverySelection choice;
    choice.scope = RecoveryScope::Duration;
    choice.duration = 1s;
    choice.device = "GPU-a";
    check(previewRecovery(state, choice).hundredths == 4, "preview uses the chosen fast card");
    choice.device = "GPU-b";
    check(previewRecovery(state, choice).hundredths == 1, "preview uses the chosen slow card");
    choice.device.clear();
    check(previewRecovery(state, choice).startWithoutEstimate, "duration may start before a rate is measured");
    std::string startedDevice;
    int resumed = 0;
    RecoveryView screen({[](const auto& now, const auto& chosen) { return previewRecovery(now, chosen); }, [&](const auto& selection) { startedDevice = selection.device; },
                         {}, {}, [&] { ++resumed; }});
    screen.present(state);
    const auto* holes = dynamic_cast<ExplorerTable*>(screen.findChild<QWidget*>("recoveryHoles"));
    check(holes && holes->rowCount() == 3, "all report rows remain visible");
    const auto firstLabel = holes->item(0, 0)->text();
    const auto secondLabel = holes->item(1, 0)->text();
    const auto thirdLabel = holes->item(2, 0)->text();
    check(firstLabel.startsWith("Ticket 4103") && thirdLabel.startsWith("Ticket 4131")
          && firstLabel != secondLabel, "a ticket number stays whole and duplicates have distinct captions");
    check(holes->item(0, 1)->toolTip().contains(QStringLiteral("2–3")), "sparse holes remain inspectable");

    state.status.clear();
    state.canStart = true;
    state.phase = RecoveryPhase::Stopped;
    state.activeDevice = "GPU-missing";
    screen.present(state);
    auto* picker = screen.findChild<QComboBox*>("recoveryDevice");
    auto* pause = screen.findChild<QPushButton*>("recoveryStart");
    auto* start = screen.findChild<QPushButton*>("recoveryNewStart");
    check(picker && pause && start && !pause->isEnabled() && !start->isHidden() && start->isEnabled(),
          "a missing paused card only blocks resuming its saved plan");
    picker->setCurrentIndex(picker->findData(QStringLiteral("GPU-b")));
    start->click();
    check(startedDevice == "GPU-b" && resumed == 0, "Start uses the new GPU independently of Resume");
}

// Robert and Alex, 31 Dec 2026: "no graphics card" stayed on the screen of computers that have one.
void checkCards()
{
    int starts = 0, stops = 0;
    RecoveryView view({preview, [&](const auto&) { ++starts; }, [&] { ++stops; }, {}, {}, {}});
    view.show();
    auto* start = control<QPushButton>(view, "recoveryStart");
    auto* stop = control<QPushButton>(view, "recoveryStop");
    const auto says = [&](const char* words) {
        return std::ranges::any_of(view.findChildren<QLabel*>(), [&](auto* each) { return each->text().contains(QString::fromUtf8(words)); });
    };
    auto state = audited();
    state.canStart = true;
    state.deviceAdmissionKnown = true;
    state.devices.clear();
    state.devicesRead = false;
    view.present(state);
    check(says("Looking for your graphics cards") && !says("No supported") && !start->isEnabled(), "no verdict before the cards were read");
    state.devices = {{"GPU-a", "NVIDIA GeForce RTX 5070 Ti", false, {}}};
    view.present(state);
    check(says("Your card is mining") && !says("Looking for") && start->isEnabled(), "a card found later replaces the first message, and Start works while it mines");
    start->click();
    check(starts == 1, "Start on a card that mines");
    state.stoppingCard = "RTX 5070 Ti";
    view.present(state);
    check(says("stops mining and rebuilds") && start->isHidden() && !stop->isHidden() && stop->isEnabled() && stop->text() == "Cancel", "the card changes hands");
    stop->click();
    check(stops == 1, "Cancel");
    state.stoppingCard.clear();
    state.devices[0].idle = true;
    view.present(state);
    check(says("Nothing starts before") && start->isEnabled(), "a free card");
    state.devices.clear();
    state.devicesRead = true;
    view.present(state);
    check(says("No supported graphics card") && !start->isEnabled(), "no card at all");
    state.devices = {{"GPU-w", "RTX 3090 · Wizz", false, {}, true}};
    view.present(state);
    check(says("RTX 3090 · Wizz rebuilds the lists") && !says("No supported") && start->isEnabled()
          && !control<QPushButton>(view, "recoveryZone")->isEnabled(), "the card of a linked computer, for everything it lacks");
    start->click();
    check(starts == 2, "Start on the card of a linked computer");
}

// A card that mines is taken at once and always given back.
void checkLoan()
{
    using pgn::app::RecoveryLoan;
    RecoveryState state;
    state.phase = RecoveryPhase::Idle;
    state.devices = {{"GPU-a", "RTX 3090", false, {}}, {"GPU-b", "RTX 3060", true, {}}};
    check(pgn::app::recoveryCard(state, "")->id == "GPU-b" && pgn::app::recoveryCard(state, "GPU-a")->id == "GPU-a"
          && !pgn::app::recoveryCard(state, "GPU-c"), "any card: a free one first");
    state.devices.push_back({"GPU-w", "RTX 3090 · Wizz", true, {}, true});
    state.devices[1].idle = false;
    check(pgn::app::recoveryCard(state, "")->id != "GPU-w" && pgn::app::recoveryCard(state, "gpu-w")->elsewhere, "any card: this computer before a linked one");
    state.devices.pop_back();
    state.devices.pop_back();
    check(pgn::app::recoveryCard(state, "")->id == "GPU-a", "any card: else one that mines");
    QStringList orders;
    RecoveryLoan::Answer last;
    RecoveryLoan loan;
    loan.mine = [&](const QString& card, bool on, RecoveryLoan::Answer answer) { orders << card + (on ? " on" : " off"); last = std::move(answer); };
    int launched = 0;
    check(loan.ask("GPU-a", true, [&] { ++launched; }) && orders == QStringList{"GPU-a off"} && loan.stopping(), "mining stops at once");
    check(!loan.ask("GPU-a", true, [&] { ++launched; }), "asked once");
    last(true, "Mining is stopped");
    loan.look(state);
    check(!launched, "not before the card is free");
    state.devices[0].idle = true;
    loan.look(state);
    loan.look(state);
    check(launched == 1 && !loan.stopping() && loan.holds(), "Recovery starts once");
    state.phase = RecoveryPhase::Running;
    loan.look(state);
    check(orders.size() == 1, "mining waits for the end of Recovery");
    state.phase = RecoveryPhase::Complete;
    loan.look(state);
    check(orders.last() == "GPU-a on", "the card mines again by itself");
    last(false, "This card is changing. Try again in a moment.");
    loan.look(state);
    check(orders.size() == 3 && loan.holds(), "asked again until it mines");
    last(true, "on");
    check(!loan.holds(), "given back");
    loan.look(state);
    check(orders.size() == 3, "nothing more is asked");

    // The service refuses the start: the card mines again at once, and an older refusal decides nothing.
    state.refusedCommand = "old";
    loan.ask("GPU-a", true, [&] { ++launched; });
    loan.look(state);
    loan.look(state);
    check(launched == 2 && orders.size() == 4 && loan.holds(), "an older refusal is not this one's");
    state.refusedCommand = "new";
    loan.look(state);
    check(orders.size() == 5 && orders.last() == "GPU-a on", "a refused start gives the card back at once");
    last(true, "on");
    state.refusedCommand.clear();

    // The engine ends between two readings: Running is never seen, and the card does not wait two minutes for it.
    state.startedCommand = "earlier";
    loan.ask("GPU-a", true, [&] { ++launched; });
    loan.look(state);
    loan.look(state);
    check(loan.holds() && orders.last() == "GPU-a off", "an earlier start is not this one's");
    state.phase = RecoveryPhase::Stopped;
    state.startedCommand = "this one";
    loan.look(state);
    check(orders.last() == "GPU-a on", "an engine that ends at once gives the card back at once");
    last(true, "on");
    state.phase = RecoveryPhase::Complete;
    launched = 1;

    state.devices[0].idle = false;
    loan.ask("GPU-a", true, [&] { ++launched; });
    last(false, "Horizon does not command this card there.");
    check(!loan.holds() && !loan.reason().isEmpty() && launched == 1, "a refusal is said, and nothing starts");
    loan.ask("GPU-a", true, [&] { ++launched; });
    check(loan.reason().isEmpty(), "a new request forgets the old refusal");
    loan.cancel();
    loan.look(state);
    check(orders.last() == "GPU-a on" && launched == 1, "Cancel gives the card back to mining");
    last(true, "on");

    // The person's own ON or OFF wins over Recovery, and a card already off stays off.
    QStringList held;
    loan.held = [&](const QString& card) { held << card; };
    state.devices[0].idle = true;
    loan.ask("GPU-a", true, [&] { ++launched; });
    last(true, "off");
    loan.look(state);
    state.phase = RecoveryPhase::Running;
    loan.look(state);
    const auto before = orders.size();
    loan.forget();
    state.phase = RecoveryPhase::Stopped;
    for (int i = 0; i < 5; ++i) loan.look(state);
    check(orders.size() == before && !loan.holds() && held == QStringList({"GPU-a", ""}), "a card switched off during Recovery is never started again");
    state.devices[0].idle = false;
    loan.ask("GPU-a", false, [&] { ++launched; });
    check(orders.size() == before && loan.stopping(), "a card just switched off is only waited for");
    state.devices[0].idle = true;
    loan.look(state);
    state.phase = RecoveryPhase::Running;
    loan.look(state);
    state.phase = RecoveryPhase::Complete;
    loan.look(state);
    check(orders.size() == before && !loan.holds() && launched == 3, "and it stays off afterwards");

    // Switched off while it was starting again after Recovery: the late answer changes nothing.
    loan.ask("GPU-a", true, [&] { ++launched; });
    last(true, "off");
    loan.look(state);
    loan.cancel();
    loan.look(state);
    check(orders.last() == "GPU-a on", "given back");
    const auto late = last;
    loan.forget();
    late(false, "Somebody uses this card on that computer.");
    const auto after = orders.size();
    loan.look(state);
    check(orders.size() == after, "OFF is not undone");

    // ON while its miner is still ending: it mines again, even when it was off before Recovery.
    for (const bool mined : {true, false}) {
        state.devices[0].idle = false;
        loan.ask("GPU-a", mined, [&] { ++launched; });
        const auto count = launched;
        loan.forget(true);
        loan.look(state);
        check(orders.last() == "GPU-a on" && held.last() == "GPU-a" && launched == count, "ON is not lost while Recovery takes the card");
        for (int i = 0; i < 300; ++i) loan.look(state);
        check(loan.holds() && loan.reason().isEmpty(), "an accepted ON may wait for its first ticket");
        last(true, "on");
        check(!loan.holds() && held.last().isEmpty(), "and then the loan is over");
    }

    // A lasting refusal ends, and says so.
    loan.ask("GPU-a", true, [&] { ++launched; });
    last(true, "off");
    loan.cancel();
    for (int i = 0; i < 400 && loan.holds(); ++i) {
        loan.look(state);
        last(false, "no");
    }
    check(!loan.holds() && loan.reason().contains("Press Start"), "no endless retry");
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setStyle("Fusion");
    app.setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());  // as the window dresses it
    checkRuntimeProjection();
    checkCards();
    checkLoan();
    check(app.arguments().size() == 2, "usage: pgn-recovery-view-test <image-directory>");
    const QDir output(app.arguments().at(1));
    check(QDir().mkpath(output.absolutePath()), "create output directory");

    int starts = 0, stops = 0, refreshes = 0, resumes = 0;
    RecoverySelection requested;
    RecoveryView view({preview, [&](const auto& selection) { ++starts; requested = selection; },
        [&] { ++stops; }, [&] { ++refreshes; }, [&] { ++resumes; }, [] {}});
    view.resize(1160, 730);
    view.show();
    QCoreApplication::processEvents();
    Proof proof(view, output);

    const auto push = [&](const char* name) { return control<QPushButton>(view, name); };
    const auto edit = [&](const char* name) { return control<QLineEdit>(view, name); };
    const auto stat = [&](const char* name) { return control<QLabel>(view, name)->text(); };
    const auto estimate = [&] { return control<QWidget>(view, "recoveryEstimate")->accessibleName(); };
    const auto* table = control<ExplorerTable>(view, "recoveryHoles");

    view.present({});
    check(!view.dashboardAnimating() && !view.selectionAnimating(), "first reading is still");
    check(stat("recoveryCoverage") == dash && stat("recoveryMissing") == dash
          && stat("recoverySpeed") == dash && stat("recoveryFreeSpace") == dash, "unknown readings are dashes");
    check(estimate().contains(QStringLiteral("Lists: —")) && !push("recoveryStart")->isEnabled(), "unknown plan");
    proof.png(QStringLiteral("01-empty"));

    auto state = audited();
    view.present(state);
    proof.frames(QStringLiteral("49a-01-detection"));
    check(table->rowCount() == int(gaps.size()) && stat("recoveryMissing") == "29", "observed holes");
    check(estimate().contains(QStringLiteral("Lists: 10.")), "only remaining rebuild candidates in preview");
    proof.png(QStringLiteral("02-holes"));
    view.present(state);
    check(!view.dashboardAnimating(), "same snapshot is still");

    (*state.peers)[0].incoming = RecoveryIncoming{10, 120000};
    (*state.peers)[2].incoming = RecoveryIncoming{9, {}};
    (*state.tickets)[gaps[0] - 1].source = RecoverySource::Receiving;
    (*state.tickets)[gaps[3] - 1].source = RecoverySource::Requested;
    state.transfers = {{1, "robert", gaps[0], false}, {2, "dejan", gaps[2], false},
        {3, "robert", gaps[9], false}};
    view.present(state);
    check(table->rowCount() == 29, "incoming list keeps its hole");
    check(table->item(0, 1)->text() == "Arriving" && table->item(3, 1)->text() == "Requested",
          "a request and an observed transfer have distinct states");
    proof.frames(QStringLiteral("49a-02-incoming"));
    proof.png(QStringLiteral("03-receiving"));

    (*state.tickets)[gaps[0] - 1].local = true;
    ++*(*state.peers)[0].lists;
    (*state.peers)[0].incoming = RecoveryIncoming{9, 108000};
    view.present(state);
    check(table->rowCount() == 28, "verified local list closes its hole");
    proof.frames(QStringLiteral("49a-03-verified-list"));

    state.ownLists = 2609;
    state.tickets->at(3).source = RecoverySource::Available;
    state.tickets->at(3).sourceName = "Your miner";
    view.present(state);
    proof.png(QStringLiteral("20-own-lists"));
    state.ownLists = 0;
    view.present(state);

    push("recoveryStart")->click();
    check(starts == 1 && requested.scope == RecoveryScope::All && stops == 0, "Start requests only the all plan");
    state.phase = RecoveryPhase::Running;
    state.work = RecoveryWork{gaps[1], 36, 37, RecoveryStep::Check, chainHash, {}};
    view.present(state);
    proof.settle();
    state.work->saved = 37;
    state.work->current = 38;
    const auto held = state.work;
    state.work.reset();
    view.present(state);
    check(stat("recoveryStatus").startsWith(QStringLiteral("Receiving the lists other computers have.")),
          "a card that waits for the lists of others does not say it rebuilds");
    state.work = held;
    state.work->step = RecoveryStep::Compute;
    view.present(state);
    check(stat("recoveryStatus").startsWith(QStringLiteral("Rebuilding on this")), "a card at work says so");
    check(stat("recoverySaved") == "37 of 100" && table->rowCount() == 28, "a saved hundredth keeps the ticket hole");
    proof.frames(QStringLiteral("49a-04-saved-hundredth"));
    proof.png(QStringLiteral("04-running"));
    view.resize(950, 730);
    check(view.width() == 950, "dashboard fits its minimum width");
    proof.png(QStringLiteral("15-narrow"));
    view.resize(1890, 960);
    proof.png(QStringLiteral("16-wide"));
    view.resize(1160, 730);

    push("recoveryStop")->click();
    check(stops == 1 && starts == 1, "Stop delegates");
    check(push("recoveryStop")->isEnabled(), "the caller confirms the stop");
    state.phase = RecoveryPhase::Stopped;
    state.work->current.reset();
    state.work->step.reset();
    view.present(state);
    proof.frames(QStringLiteral("49a-05-stop"));
    proof.png(QStringLiteral("05-stopped"));
    check(push("recoveryStart")->text() == "Resume" && stat("recoverySaved") == "37 of 100", "stop preserves saved work");

    push("recoveryZone")->click();
    check(push("recoveryStart")->isEnabled() && estimate().contains(QStringLiteral("Lists: —")),
          "an unfinished draft does not block the saved job");
    push("recoveryStart")->click();
    check(resumes == 1 && starts == 1, "resume delegates to the saved job");
    push("recoveryAll")->click();
    proof.settle();
    state.phase = RecoveryPhase::Resumed;
    state.work->current = 38;
    state.work->step = RecoveryStep::Compute;
    view.present(state);
    check(stat("recoveryWorkNote").contains(QStringLiteral("continues at 38")), "recovery resumes at the caller's hundredth");
    proof.frames(QStringLiteral("49a-06-resume"));
    proof.png(QStringLiteral("06-resumed"));

    state.phase = RecoveryPhase::Running;
    state.work->step = RecoveryStep::Check;
    state.work->calculated = otherHash;
    view.present(state);
    check(stat("recoveryStatus").startsWith(QStringLiteral("Fingerprint differs")), "explicit mismatch");
    check(table->rowCount() == 28 && stat("recoverySaved") == "37 of 100", "mismatch does not erase durable work or close a hole");
    check(control<QLabel>(view, "recoveryExpected")->accessibleDescription() == QString::fromStdString(chainHash)
        && control<QLabel>(view, "recoveryCalculated")->accessibleDescription() == QString::fromStdString(otherHash), "complete fingerprints");
    proof.frames(QStringLiteral("49a-07-fingerprint-differs"));
    proof.png(QStringLiteral("07-fingerprint-differs"));

    auto shared = state;
    shared.work.reset();
    (*shared.tickets)[gaps[1] - 1].local = true;
    shared.transfers = {{4, "mart", gaps[1], true}, {5, "robert", gaps[1], true}};
    view.present(shared);
    proof.frames(QStringLiteral("49a-08-sharing"));

    shared.phase = RecoveryPhase::Complete;
    view.present(shared);
    check(stat("recoveryStatus") == "Selected work complete." && table->rowCount() == 27,
          "a completed selection does not imply full coverage");

    for (auto& ticket : *state.tickets) ticket.local = true;
    for (auto& peer : *state.peers) peer.incoming.reset();
    (*state.peers)[0].lists = state.tickets->size();
    (*state.peers)[1].lists = state.tickets->size();
    state.phase = RecoveryPhase::Complete;
    state.work.reset();
    state.transfers.clear();
    view.present(state);
    check(stat("recoveryMissing") == "0" && table->rowCount() == 0
        && stat("recoveryStatus") == "Every list is here.", "known full coverage");
    proof.frames(QStringLiteral("49a-09-complete"));
    proof.png(QStringLiteral("08-complete"));

    state = audited();
    view.hide();
    view.present(state);
    view.show();
    QCoreApplication::processEvents();
    check(!view.dashboardAnimating(), "hidden changes do not start motion");
    proof.png(QStringLiteral("09-plan-all"));
    edit("recoveryFirstTicket")->setText(QStringLiteral("1700"));
    edit("recoveryLastTicket")->setText(QStringLiteral("3000"));
    push("recoveryZone")->click();
    check(estimate().contains(QStringLiteral("Lists: 3.")), "zone projection");
    proof.frames(QStringLiteral("50a-01-zone"), true);
    proof.png(QStringLiteral("10-plan-zone"));

    edit("recoveryDurationValue")->setText(QStringLiteral("20"));
    push("recoveryDuration")->click();
    check(estimate().contains(QStringLiteral("Lists: 5.")) && estimate().contains(QStringLiteral("20 min")), "time budget includes a partial list");
    check(control<QSlider>(view, "recoveryDurationSlider")->isEnabled(), "duration slider follows measured work");
    proof.frames(QStringLiteral("50a-02-duration"), true);
    proof.png(QStringLiteral("11-plan-duration"));
    check(starts == 1 && resumes == 1 && stops == 1, "changing plans launches no work");
    push("recoveryStart")->click();
    check(starts == 2 && requested.duration == 1200s, "duration is passed in wall-clock time");
    check(!push("recoveryStart")->isEnabled(), "a request waits for its answer");
    push("recoveryStart")->click();
    check(starts == 2, "two clicks are one request");
    view.present(state);

    edit("recoveryFirstDate")->setText(QStringLiteral("2026-12-10"));
    edit("recoveryLastDate")->setText(QStringLiteral("2026-12-19"));
    push("recoveryDates")->click();
    proof.frames(QStringLiteral("50a-03-dates"), true);
    proof.png(QStringLiteral("12-plan-dates"));
    push("recoveryStart")->click();
    check(starts == 3 && requested.firstDate == sys_days{year{2026}/12/10}
          && requested.lastDate == sys_days{year{2026}/12/19}, "date range delegated");
    view.present(state);
    edit("recoveryLastDate")->setText(QStringLiteral("2026-02-30"));
    check(!push("recoveryStart")->isEnabled() && estimate().contains(QStringLiteral("Lists: —")), "invalid dates cannot start");

    edit("recoveryCountValue")->setText(QStringLiteral("2"));
    push("recoveryCount")->click();
    proof.frames(QStringLiteral("50a-04-count"), true);
    proof.png(QStringLiteral("13-plan-count"));
    push("recoveryStart")->click();
    check(starts == 4 && requested.count == 2 && stops == 1, "count delegated");
    view.present(state);
    state.measuredHundredthTime.reset();
    state.freeBytes.reset();
    view.present(state);
    check(estimate().contains(QStringLiteral("Lists: 2. Time on this card: —. Space for the lists: —."))
        && stat("recoveryFreeSpace") == dash, "missing measurements do not invent an estimate");
    push("recoveryAll")->click();
    proof.frames(QStringLiteral("50a-05-back-to-all"), true);
    check(starts == 4 && resumes == 1 && stops == 1, "selector transitions never launch work");
    view.present(state);

    RecoveryState large;
    large.tickets.emplace();
    large.tickets->reserve(20000);
    for (RecoveryTicketId id = 1; id <= 20000; ++id) large.tickets->push_back({id, false, RecoverySource::NoKnownSource, {}});
    large.phase = RecoveryPhase::Running;
    large.work = RecoveryWork{1, 0, 1, RecoveryStep::Compute, {}, {}};
    view.hide();
    QElapsedTimer clock;
    clock.start();
    view.present(large);
    const auto mount = clock.nsecsElapsed();
    view.show();
    QCoreApplication::processEvents();
    check(table->rowCount() == 20000, "all 20,000 holes are represented in the native table");
    proof.png(QStringLiteral("14-twenty-thousand"));

    qint64 worst = 0, total = 0, submit = 0;
    for (unsigned i = 1; i <= 30; ++i) {
        large.work->saved = i;
        large.work->current = i + 1;
        clock.restart();
        view.present(large);
        submit += clock.nsecsElapsed();
        view.holdDashboard(300);
        const auto rendered = view.grab();
        check(!rendered.isNull(), "render live update for 20,000 tickets");
        const auto elapsed = clock.nsecsElapsed();
        worst = std::max(worst, elapsed);
        total += elapsed;
    }
    proof.settle();

    push("recoveryRefresh")->click();
    large.refreshStep = "Comparing the chain with your lists";
    view.present(large);
    check(refreshes == 1 && starts == 4 && resumes == 1 && stops == 1, "Refresh delegates only");
    check(push("recoveryRefresh")->property("pgn_loading_step") == QStringLiteral("Comparing the chain with your lists"), "outline follows the real refresh step");
    QTextStream(stdout) << QStringLiteral("%1 PNGs | 20,000 tickets: mount %2 ms, live mean %3 ms, worst %4 ms (30 updates, snapshot mean %5 ms)")
        .arg(proof.count()).arg(mount / 1e6, 0, 'f', 2).arg(total / 30e6, 0, 'f', 2)
        .arg(worst / 1e6, 0, 'f', 2).arg(submit / 30e6, 0, 'f', 2) << Qt::endl;
    check(mount < 2'000'000'000 && total / 30 < 33'000'000, "20,000 tickets retain an interactive update budget");

    int chosen = 0, turnedOn = 0;
    RecoverySetupView setup([&] { ++chosen; }, [&] { ++turnedOn; });
    const auto shot = [&](const QString& name, int width, int height) {
        setup.resize(width, height);
        setup.show();
        QCoreApplication::processEvents();
        check(setup.grab().save(output.filePath(name)), "write PNG");
    };
    setup.present(QStringLiteral("C:\\Users\\you\\AppData\\Local\\PGN\\extra-corpus"), 212'000'000'000, {});
    shot(QStringLiteral("17-turn-on.png"), 1376, 730);
    shot(QStringLiteral("18-turn-on-small.png"), 1000, 560);
    const std::vector<pgn::ui::LinkedCorpus> others{{"WIZZ", true, "On", 4102, 4131}, {"OFFICE", true, "Starting", {}, {}}, {"ATTIC", true, {}, {}, {}}};
    setup.presentLinked(others);
    shot(QStringLiteral("21-kept-elsewhere.png"), 1376, 730);
    shot(QStringLiteral("22-kept-elsewhere-small.png"), 1000, 560);
    check(setup.findChildren<QFrame*>("recoveryLinked").size() == 2, "only the computers that keep the extra corpus are shown");
    setup.presentLinked({{"WIZZ", false, "On", 4102, 4131}});
    shot(QStringLiteral("23-kept-elsewhere-away.png"), 1376, 730);
    setup.presentLinked({});
    check(setup.findChildren<QFrame*>("recoveryLinked").isEmpty(), "a computer removed from the links leaves the page");
    setup.findChild<QPushButton*>("recoveryChooseFolder")->click();
    setup.findChild<QPushButton*>("recoveryTurnOn")->click();
    check(chosen == 1 && turnedOn == 1, "the extra corpus is turned on by its button");
    setup.present(QStringLiteral("C:\\"), {}, QStringLiteral("Choose a dedicated folder for the extra corpus, not a whole disk or your user folder."));
    shot(QStringLiteral("19-turn-on-refused.png"), 1376, 730);
    check(!setup.findChild<QPushButton*>("recoveryTurnOn")->isEnabled(), "a folder that cannot be used keeps it off");
    QTextStream(stdout) << "PASS recovery-view" << Qt::endl;
    return 0;
}
