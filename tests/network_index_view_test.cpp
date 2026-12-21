// The network index beside the mode switch, and its four cards (Beta 136). The indexes drawn here are the ones the full
// node computes: tests/fixtures/network_index_cases.json is written and checked by tests/test_network_index.py from
// src/engine/gold/network_index.py, so both sides say the same word for the same numbers.
// Usage: pgn-network-index-view-test <cases.json> [captures folder]
#include "ui/horizon_role_selector.h"
#include "ui/network_index_view.h"
#include "ui/render/horizon_primary_navigation.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QProgressBar>
#include <iostream>

static int failures = 0;
static void check(bool okay, const QString& label) {
    if (okay) return;
    ++failures;
    std::cerr << "FAIL " << label.toStdString() << '\n';
}

using namespace pgn::ui;

static void words(const QJsonObject& cases) {
    const QMap<QString, QString> expected{{"fluid", "Network · Fluid"}, {"busy", "Network · Busy"},
                                          {"saturated", "Network · Saturated"}, {"unknown", "Network · Unknown"}};
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        const auto index = cases.value(it.key()).toObject();
        check(index.value("state") == it.key(), "the shared case is " + it.key());
        const auto word = networkIndexWord(index);
        check(word.label == it.value(), "the word for " + it.key());
        check(word.color == networkIndexColor(it.key()), "the colour for " + it.key());
        const auto cards = networkIndexCards(index);
        check(cards.size() == 4, "four cards for " + it.key());
        check(cards.at(2).value == networkIndexStateName(it.key()), "the congestion card says the word for " + it.key());
        for (const auto& card : cards) check(!card.accessibleName().isEmpty(), "every card is named for " + it.key());
    }
    const auto fluid = networkIndexCards(cases.value("fluid").toObject());
    check(fluid.at(0).value == "3 full nodes", "only the 3 proven nodes are counted");
    check(fluid.at(0).lines.join(' ').contains("+ 1 declared only, not counted"), "the unproven node is shown apart");
    check(fluid.at(1).value == "28 %", "the load is the fuller kind of places (Light Miner places 10 / 36)");
    check(fluid.at(2).lines.join(' ').contains("temporary refusals: 6 (not congestion)"), "temporary refusals are not congestion");
    auto onePlace = cases.value("fluid").toObject();
    auto capacity = onePlace.value("capacity").toObject();
    capacity.insert("light_used", 1);
    capacity.insert("light_miners_estimate", 1);
    onePlace.insert("capacity", capacity);
    const auto one = networkIndexCards(onePlace);
    check(one.at(1).lines.last().contains("spare unknown"), "one place cannot prove a second connection");
    check(!fluid.at(1).lines.last().contains("each keeps"), "two places per miner are only an estimate");
    const auto saturated = networkIndexCards(cases.value("saturated").toObject());
    check(saturated.at(2).lines.first() == "2 nodes refusing for lack of room", "the refusing nodes are counted");
    check(networkIndexWord({}).label == "Network · Unknown", "nothing read yet is unknown");
    check(networkIndexWord(QJsonObject{{"unsupported", true}}).tooltip.contains("older version"), "an older full node is named");
    const auto stale = networkIndexShown(cases.value("fluid").toObject(), 5 * 60 * 1000 + 1);
    check(stale.value("state") == "unknown" && stale.value("reason") == "stale", "an index older than 5 minutes is unknown");
    check(networkIndexShown(cases.value("fluid").toObject(), 4 * 60 * 1000).value("state") == "fluid", "a recent index is shown");
}

static void measurements(const QJsonObject& cases, const QString& captures) {
    const auto fluid = cases.value("fluid").toObject();
    auto held = cases.value("saturated").toObject();
    held.insert("state", "fluid");
    check(networkIndexWord(held).label == "Network · Fluid" && networkIndexSentence(held).contains("Saturated")
              && !networkIndexSentence(held).contains("without waiting"), "distinguish the held word from the current measurement");
    check(!networkIndexSentence(fluid).contains("without waiting"), "a network reading cannot promise admission");
    check(networkIndexShown(fluid, 300000).value("state") == "fluid", "a reading exactly five minutes old is still usable");

    auto missing = fluid;
    missing.remove("capacity");
    missing.remove("congestion");
    missing.remove("availability");
    const auto partial = networkIndexCards(missing);
    check(!partial.at(1).accessibleName().contains("0 / 0") && !partial.at(1).accessibleName().contains("≈ 0"),
          "missing places do not become zero miners");
    check(!partial.at(2).accessibleName().contains("no node refusing") && partial.at(3).value == "—",
          "missing availability and refusal counters are unmeasured");
    auto degraded = cases.value("unknown").toObject();
    degraded.insert("proof_source", "unavailable");
    check(!networkIndexCards(degraded).at(0).accessibleName().contains("proven in the chain"),
          "the reporting node can count itself without chain proof");
    const auto degradedTip = networkIndexWord(degraded).tooltip;
    check(!degradedTip.contains("proven") && degradedTip.contains("1 full node counted"),
          "the tooltip also distinguishes a counted node from a proven one");

    NetworkIndexDialog dialog(nullptr);
    dialog.present(fluid, 0);
    dialog.show();
    QApplication::processEvents();
    auto* light = dialog.findChild<QProgressBar*>("pgn-network-index-light");
    auto* work = dialog.findChild<QProgressBar*>("pgn-network-index-work");
    check(light && light->isVisible() && light->maximum() == 1000 && light->value() == 278
              && light->accessibleName().contains("10 / 36"), "Light places are shown as occupancy, with an explicit scale");
    check(work && work->isVisible() && work->maximum() == 1000 && work->value() == 264
              && work->accessibleName().contains("19 / 72") && work->accessibleName().contains("Light included"),
          "Work occupancy includes Light and has its own scale");
    check(dialog.width() <= 800, "the four cards fit a compact window");
    auto present = [&](const QJsonObject& index, qint64 age, const QString& name) {
        dialog.present(index, age);
        QApplication::processEvents();
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("cartes-" + name + ".png"));
    };
    present(fluid, 300001, "stale");
    check(light && work && !light->isVisible() && !work->isVisible(), "old occupancy never looks live");
    present(degraded, 0, "degraded");
    present(missing, 0, "incomplete");
    check(light && work && !light->isVisible() && !work->isVisible(), "ratios without place counts do not draw gauges");
    auto noPlaces = fluid;
    noPlaces.insert("state", "unknown");
    noPlaces.insert("reason", "no_places_announced");
    noPlaces.insert("measured_state", "unknown");
    noPlaces.insert("capacity", QJsonObject{{"light_places", 0}, {"light_used", 0}, {"light_miners_estimate", 0},
                                            {"work_places", 0}, {"work_used", 0}});
    noPlaces.insert("load", QJsonObject{});
    present(noPlaces, 0, "no-places");
    check(light && work && !light->isVisible() && !work->isVisible() && !networkIndexCards(noPlaces).at(1).accessibleName().contains("≈ 0"),
          "zero capacity is not measured occupancy");
    noPlaces.insert("coverage", QJsonObject{{"proven", 0}, {"known", 0}, {"declared", 0}});
    for (auto reason : {"starting", "stale"}) {
        noPlaces.insert("reason", reason);
        const auto cards = networkIndexCards(noPlaces);
        check(cards.at(0).value == "—" && cards.at(3).value == "—" && !networkIndexWord(noPlaces).tooltip.contains("From 0"),
              QStringLiteral("the node's placeholder is not a measurement: ") + reason);
    }
    present({}, -1, "empty");
    present({{"unsupported", true}}, 0, "unsupported");
    present(held, 0, "held");
    check(light && work && light->isVisible() && work->isVisible() && light->value() == 972, "a new measurement restores the gauges");
}

static QWidget* topBar(HorizonRoleSelector*& selector) {
    auto* top = new QFrame;
    top->setObjectName("horizonCoinNavigation");
    top->setStyleSheet(HorizonPrimaryNavigationStyle());
    auto* box = new QHBoxLayout(top);
    box->setContentsMargins(14, 5, 14, 5);
    box->addStretch(1);
    auto* notice = new QLabel(top);
    notice->hide();
    selector = new HorizonRoleSelector({pgn::app::HorizonRole::LightMiner, {}}, [](pgn::app::HorizonRole) { return true; },
                                       notice, top);
    box->addWidget(selector);
    top->setFixedSize(560, 43);
    return top;
}

// The word comes with the status Horizon reads every 20 s; the cards keep the last full index until they ask again.
static void summaryFromStatus(const QJsonObject& cases) {
    HorizonRoleSelector* selector = nullptr;
    QWidget host;
    auto* top = topBar(selector);
    top->setParent(&host);
    int asked = 0;
    selector->refreshNetworkIndex = [&asked] { ++asked; };
    auto* label = selector->findChild<QLabel*>("pgn-startup-gateway-exchanges");
    const auto busy = cases.value("busy").toObject();
    selector->setNetworkSummary({{"state", "busy"}, {"reason", "places_at_70"}, {"coverage", busy.value("coverage")}});
    check(label->text() == "Network · Busy", "the status carries the word");
    check(label->toolTip().contains("From 3 proven full nodes of 3 known."), "with its coverage");
    check(asked == 0, "no read of the whole index while the cards are closed");
    check(selector->networkSummaryFresh(), "the status brings the word: the minute read of the index is spared");
    selector->setNetworkSummary({});
    check(label->text() == "Network · Busy", "a status without the word (older full node) keeps the last one");
}

static void labelAndCards(const QJsonObject& cases, const QString& captures) {
    HorizonRoleSelector* selector = nullptr;
    QWidget host;
    auto* top = topBar(selector);
    top->setParent(&host);
    host.resize(top->size());
    host.show();
    auto* label = selector->findChild<QLabel*>("pgn-startup-gateway-exchanges");
    check(label && label->text() == "Network · Unknown", "the label starts unknown");
    int asked = 0;
    selector->refreshNetworkIndex = [&asked] { ++asked; };
    check(selector->networkLightPlaces().contains("unavailable"), "an unread index never implies zero Light places");
    check(selector->networkLightPlaces().contains("unavailable") && asked == 1, "peer refreshes share one index read");
    selector->setNetworkIndex({});
    selector->refreshNetworkWord();
    check(asked == 1, "startup and peers share the retry limit even when the first reply is empty");
    asked = 0;
    selector->recordGatewayExchange({"home.example", 0.12, false});
    check(label->text() == "Network · Unknown", "the waits measured here no longer replace the word");
    check(label->toolTip().contains("This computer: Full node · answers in 0.1 s"), "the waits stay in the tooltip");
    selector->setNetworkIndex({});
    check(label->text() == "Network · Unknown", "an unusable read changes nothing");
    check(!selector->networkSummaryFresh(), "a status without the word (Beta 136 engine): the index is read each minute");
    QApplication::processEvents();
    check(label->contentsRect().width() >= label->fontMetrics().horizontalAdvance(label->text()), "the word is never cut");
    check(label->height() >= 26 && label->height() <= top->contentsRect().height(), "network control has a full-height target");
    const int width = label->width();
    if (!captures.isEmpty()) top->grab().save(QDir(captures).filePath("libelle-inconnu.png"));
    for (const auto* state : {"fluid", "busy", "saturated", "unknown"}) {
        const QString name = QString::fromLatin1(state);
        selector->setNetworkIndex(cases.value(name).toObject());
        if (name == "fluid") check(selector->networkLightPlaces().contains("10 / 36"), "network occupancy alongside the local peers");
        check(label->text() == "Network · " + networkIndexStateName(name), "the label shows " + name);
        check(label->accessibleName() == label->text(), "the label is named for " + name);
        QApplication::processEvents();
        check(label->contentsRect().width() >= label->fontMetrics().horizontalAdvance(label->text()),
              "the word is never cut for " + name);
        check(label->width() == width, "the control stays put for " + name);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(4, 4), label->mapToGlobal(QPointF(4, 4)), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(label, &release);
        QApplication::processEvents();
        auto* dialog = host.window()->findChild<QDialog*>("pgn-network-index-details");
        check(dialog && dialog->isVisible(), "a click opens the cards for " + name);
        if (!dialog) continue;
        auto* congestion = dialog->findChild<QLabel*>("pgn-network-index-value-2");
        check(congestion && congestion->text() == networkIndexStateName(name), "the cards follow the index for " + name);
        if (!captures.isEmpty()) {
            top->grab().save(QDir(captures).filePath(QStringLiteral("libelle-%1.png").arg(name)));
            dialog->grab().save(QDir(captures).filePath(QStringLiteral("cartes-%1.png").arg(name)));
        }
        dialog->close();
        QApplication::processEvents();
    }
    check(asked == 4, "every opening asks for a fresh index");
    auto isolated = cases.value("fluid").toObject();
    isolated.insert("proof_source", "unavailable");
    selector->setNetworkIndex(isolated);
    check(selector->networkLightPlaces().contains("unavailable"), "a local count cannot stand in for the reporting network");
    isolated.remove("proof_source");
    isolated.insert("coverage", QJsonObject{{"proven", 1}});
    selector->setNetworkIndex(isolated);
    check(selector->networkLightPlaces().contains("unavailable"), "one reporting node cannot stand in for the network");
    for (auto key : {Qt::Key_Return, Qt::Key_Space}) {
        label->setFocus();
        QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
        QApplication::sendEvent(label, &press);
        QApplication::processEvents();
        auto* dialog = host.findChild<QDialog*>("pgn-network-index-details");
        check(dialog && dialog->isVisible(), "keyboard opens the network index");
        if (dialog) dialog->close();
        QApplication::processEvents();
    }
    check(asked == 6, "keyboard activation asks once per opening");
    selector->setNetworkIndex(QJsonObject{{"unsupported", true}});
    check(label->text() == "Network · Unknown", "an older full node gives unknown, never an error");
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    if (argc < 2) {
        std::cerr << "usage: pgn-network-index-view-test <cases.json> [captures]\n";
        return 2;
    }
    QFile file(QString::fromLocal8Bit(argv[1]));
    if (!file.open(QIODevice::ReadOnly)) {
        std::cerr << "cannot read " << argv[1] << '\n';
        return 2;
    }
    const auto cases = QJsonDocument::fromJson(file.readAll()).object();
    const auto captures = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString{};
    if (!captures.isEmpty()) QDir().mkpath(captures);
    words(cases);
    measurements(cases, captures);
    labelAndCards(cases, captures);
    summaryFromStatus(cases);
    std::cout << (failures ? "FAILED " : "PASS ") << failures << '\n';
    return failures != 0;
}
