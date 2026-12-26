// The network index beside the mode switch, and the window it opens (Beta 136, redrawn 23 Dec 2026). The indexes drawn here are the ones the full
// node computes: tests/fixtures/network_index_cases.json is written and checked by tests/test_network_index.py from
// src/engine/gold/network_index.py, so both sides say the same word for the same numbers.
// Usage: pgn-network-index-view-test <cases.json> [captures folder]
#include "ui/horizon_role_selector.h"
#include "ui/network_index_view.h"
#include "ui/render/horizon_primary_navigation.h"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <iostream>
#include "paints_at_rest.h"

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
        const auto picture = networkIndexPicture(index);
        check(picture.word == networkIndexStateName(it.key()), "the window says the word for " + it.key());
        check(picture.health.size() == 3 && !picture.spoken().isEmpty(), "three lamps and a spoken summary for " + it.key());
    }
    const auto fluid = networkIndexPicture(cases.value("fluid").toObject());
    check(fluid.counted == 3 && fluid.known == 4 && fluid.nodes.size() == 4, "the 3 proven nodes are counted, all 4 are drawn");
    check(fluid.nodes.first().own && !fluid.nodes.last().counted, "the reader's own node comes first, the unproven one is marked");
    check(fluid.used == 19 && fluid.places == 72 && fluid.room() == "74 %" && fluid.roomDetail() == "53 of 72 are free, all nodes together",
          "room left counts every connection once: Light Miners are part of them");
    check(fluid.nodes.first().used == 6 && fluid.nodes.first().light == 3, "a node's ring shows its Light Miners inside its connections");
    check(fluid.miners() == "≈ 5" && fluid.minersDetail() == "10 connections, 2 each · 26 open", "Light Miners are an estimate, and the line says why it is half of the rings");
    check(fluid.health.at(0).level == 0 && fluid.health.at(0).title == "Nobody is turned away", "temporary refusals are not congestion");
    check(fluid.health.at(2).title == "3 of 4 nodes are counted", "the unproven node is not counted");
    const auto saturated = networkIndexPicture(cases.value("saturated").toObject());
    check(saturated.health.at(0).level == 1 && saturated.health.at(0).title == "2 nodes are full", "the full nodes are named");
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
    const auto partial = networkIndexPicture(missing);
    check(partial.used < 0 && partial.miners() == "—" && partial.room() == "—", "missing places do not become zero miners");
    check(partial.health.at(0).level == 2 && partial.health.at(2).level == 2, "missing availability and refusal counters are unmeasured");
    auto degraded = cases.value("unknown").toObject();
    degraded.insert("proof_source", "unavailable");
    const auto degradedTip = networkIndexWord(degraded).tooltip;
    check(!degradedTip.contains("proven") && degradedTip.contains("1 full node counted"),
          "the tooltip also distinguishes a counted node from a proven one");

    NetworkIndexDialog dialog(nullptr);
    dialog.present(fluid, 0);
    dialog.show();
    QApplication::processEvents();
    auto* view = dynamic_cast<NetworkIndexView*>(dialog.findChild<QWidget*>("pgn-network-index-picture"));
    check(view && view->picture().live && !view->moving(), "the first reading is simply there");
    if (view) {
        dialog.present(fluid, 15000);
        check(!view->moving(), "the same reading shown again, older, moves nothing");
        dialog.present(fluid, 0);
        check(!view->changeMotion().moving(), "the same figures again move no bar");
        // The links live while the window is open (Alex, 25 Dec 2026): each node at the pace it announced.
        auto& flow = view->flow();
        check(flow.running(), "an open window shows the requests");
        qint64 asked = 0;
        for (const auto& node : view->picture().nodes) asked += node.requests;
        check(asked > 0, "the case announces requests");
        const auto crossed = [&](int seconds) { flow.reset(); dialog.present(fluid, 0); std::size_t most = 0; for (int ms = 0; ms < seconds * 1000; ms += 40) { flow.step(40); most = std::max(most, flow.dots()); } return most; };
        check(crossed(20) > 0, "the announced requests keep crossing");
        // This computer's Core: the first reading compares with nothing, then each exchange is a dot, out or in.
        const auto peers = [](qint64 out, qint64 in) { return QJsonArray{QJsonObject{{"id", 3}, {"bytessent", out}, {"bytesrecv", in}}, QJsonObject{{"id", 4}, {"bytessent", 50}, {"bytesrecv", 70}}}; };
        const auto own = [&] { int out = 0, in = 0; flow.each([&](const LiveFlow::Dot& dot, double) { if (view->picture().nodes.at(dot.link).own && !dot.news) ++(dot.back ? in : out); }); return std::pair{out, in}; };
        view->exchanged(peers(1000, 1000));
        flow.reset();
        dialog.present(fluid, 0);
        flow.step(200);
        flow.step(200);
        check(view->hearsItsCore() && own() == std::pair{0, 0}, "a first reading of Core is no exchange");
        view->exchanged(peers(2900, 1000));
        flow.step(200);
        check(own() == std::pair{1, 0}, "bytes sent to one neighbour are one dot that leaves");
        view->exchanged(peers(2900, 4000));
        flow.step(200);
        check(own() == std::pair{1, 1}, "bytes received come in");
        view->exchanged(peers(2900, 4000));
        flow.step(200);
        check(own() == std::pair{1, 1}, "nothing exchanged, nothing shown");
        // A node that announced itself again since the last reading: its news cross once.
        auto older = fluid;
        auto aged = older.value("nodes").toArray();
        for (qsizetype n = 0; n < aged.size(); ++n) { auto node = aged.at(n).toObject(); node.insert("age_seconds", 50); aged.replace(n, node); }
        older.insert("nodes", aged);
        dialog.present(older, 0);
        flow.reset();
        dialog.present(fluid, 0);
        int news = 0;
        flow.step(250); flow.step(250);
        flow.each([&](const LiveFlow::Dot& dot, double) { news += dot.news; });
        check(news > 0, "a new announcement is seen");
        // The choice below and the picture say the same number.
        view->setOwnLimit(6);
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("direct-limite-6.png"));
        view->setOwnLimit(-1);
        auto fuller = fluid;
        auto capacity = fuller.value("capacity").toObject();
        capacity.insert("work_used", 40);
        fuller.insert("capacity", capacity);
        auto more = fuller.value("nodes").toArray();
        auto first = more.at(0).toObject(), places = first.value("places").toObject();
        places.insert("work", QJsonArray{places.value("work").toArray().at(1).toInt() / 2, places.value("work").toArray().at(1)});
        first.insert("places", places);
        more.replace(0, first);
        auto other = first;
        other.insert("owner", "0c857e60");
        other.insert("own", false);
        more.append(other);
        fuller.insert("nodes", more);
        fuller.insert("state", "busy");
        dialog.present(fuller, 0);
        check(view->changeMotion().moving(), "new figures move");
        view->changeMotion().hold(230);
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("mouvement-dialogue.png"));
        const auto cost = [&](const char* what) {
            QImage image(view->size(), QImage::Format_ARGB32_Premultiplied);
            QElapsedTimer spent;
            spent.start();
            for (int i = 0; i < 100; ++i) view->render(&image, {}, what[0] == 'm' ? QRegion(20, 92, 600, 400) : QRegion(view->rect()));
            std::cout << "network window, " << what << ": " << spent.nsecsElapsed() / 100 / 1000 << " us each" << std::endl;
        };
        cost("everything changes");
        view->changeMotion().finish();
        for (int i = 0; i < 300 && flow.flowing() < 3; ++i) flow.step(200);
        check(flow.dots() > 0, "dots cross while the cost is measured");
        cost("map while requests cross");
        {
            QImage image(view->size(), QImage::Format_ARGB32_Premultiplied);
            QElapsedTimer spent;
            spent.start();
            for (int i = 0; i < 100; ++i) { const auto dots = view->flowRegion(); view->render(&image, {}, dots); }
            std::cout << "network window, one live frame: " << spent.nsecsElapsed() / 100 / 1000 << " us" << std::endl;
        }
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("mouvement-requetes.png"));
        // Without its dots the picture is the one of a first reading, and a hidden window stops them.
        const auto quiet = [](QJsonObject index) { auto nodes = index.value("nodes").toArray(); for (qsizetype n = 0; n < nodes.size(); ++n) { auto node = nodes.at(n).toObject(); node.insert("served_last_minute", 0); nodes.replace(n, node); } index.insert("nodes", nodes); return index; };
        fuller = quiet(fuller);
        dialog.present(fuller, 0);
        view->changeMotion().finish();
        flow.reset();
        const auto rest = dialog.grab().toImage();
        check(!flow.running() && PaintsAtRest::during(view, 1000) == 0, "without any request the network window is painted at rest");
        NetworkIndexDialog fresh(nullptr);
        fresh.resize(dialog.size());
        fresh.present(fuller, 0);
        fresh.show();
        QApplication::processEvents();
        view->exchanged(peers(2900, 4000));
        dynamic_cast<NetworkIndexView*>(fresh.findChild<QWidget*>("pgn-network-index-picture"))->exchanged(peers(2900, 4000));
        check(!view->moving() && fresh.grab().toImage() == rest, "at rest the picture is the one of a first reading");
        dialog.present(fluid, 0);
        view->changeMotion().hold(150);
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("mouvement-dialogue-2.png"));
        view->changeMotion().finish();
        dialog.hide();
        check(!flow.running() && !flow.dots(), "a hidden window sends nothing");
        dialog.show();
        QApplication::processEvents();
    }
    check(dialog.accessibleDescription().contains("53 of 72 are free, all nodes together"), "the picture is also said in words");
    if (!view) return;
    // A full node's owner chooses how many Light Miners it accepts; the engine reads the same file (light_frames.py).
    check(!dialog.findChild<QWidget*>("pgn-light-miner-limit"), "a Light Miner has no such choice");
    QTemporaryDir node;
    dialog.setLightMinerLimit(node.path());
    auto* choice = dialog.findChild<QComboBox*>("pgn-light-miner-limit-choice");
    check(choice && choice->currentText() == "Automatic, up to 64", "without a choice the node measures its own places");
    if (!choice) return;
    const auto choose = [&](int most) {
        choice->setCurrentIndex(choice->findData(most));
        emit choice->activated(choice->currentIndex());
        return readLightMinerLimit(node.path());
    };
    check(choose(24) == 24 && choose(0) == 0, "the choice is kept for the engine");
    choose(6);
    if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("choix-6.png"));
    check(!choose(-1) && !QFile::exists(lightMinerLimitPath(node.path())), "automatic leaves no file");
    choose(12);
    NetworkIndexDialog again(nullptr);
    again.setLightMinerLimit(node.path());
    check(again.findChild<QComboBox*>("pgn-light-miner-limit-choice")->currentData().toInt() == 12, "the choice comes back");
    dialog.setNodeName([](const QString& end) { return end == "abababab" ? QStringLiteral("Rob44444uk") : QString{}; });
    auto present = [&](const QJsonObject& index, qint64 age, const QString& name) {
        dialog.present(index, age);
        QApplication::processEvents();
        if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("cartes-" + name + ".png"));
    };
    present(fluid, 300001, "stale");
    check(!view->moving() && view->picture().room() == "—" && view->picture().requests < 0, "old occupancy never looks live");
    present(degraded, 0, "degraded");
    present(missing, 0, "incomplete");
    check(view->picture().used < 0, "ratios without place counts do not draw gauges");
    auto noPlaces = fluid;
    noPlaces.insert("state", "unknown");
    noPlaces.insert("reason", "no_places_announced");
    noPlaces.insert("measured_state", "unknown");
    noPlaces.insert("capacity", QJsonObject{{"light_places", 0}, {"light_used", 0}, {"light_miners_estimate", 0},
                                            {"work_places", 0}, {"work_used", 0}});
    noPlaces.insert("load", QJsonObject{});
    present(noPlaces, 0, "no-places");
    check(view->picture().used < 0 && view->picture().miners() == "—", "zero capacity is not measured occupancy");
    noPlaces.insert("coverage", QJsonObject{{"proven", 0}, {"known", 0}, {"declared", 0}});
    for (auto reason : {"starting", "stale"}) {
        noPlaces.insert("reason", reason);
        const auto empty = networkIndexPicture(noPlaces);
        check(!empty.live && empty.counted < 0 && empty.room() == "—" && !networkIndexWord(noPlaces).tooltip.contains("From 0"),
              QStringLiteral("the node's placeholder is not a measurement: ") + reason);
    }
    present({}, -1, "empty");
    present({{"unsupported", true}}, 0, "unsupported");
    present(held, 0, "held");
    check(view->picture().live && view->picture().used >= 0, "a new measurement restores the gauges");
    // The network as it was on 23 Dec 2026: four nodes, seven connections, and a crowded one.
    auto four = fluid;
    QJsonArray nodes;
    const int used[] = {2, 3, 1, 1}, asked[] = {143, 61, 48, 35};
    const char* owners[] = {"abababab", "29a7198f", "abababab", "0c857e60"};
    for (int n = 0; n < 4; ++n)
        nodes.append(QJsonObject{{"age_seconds", 15}, {"node", "0"}, {"own", n == 0}, {"owner", owners[n]}, {"proven", true}, {"saturated", false},
            {"places", QJsonObject{{"light", QJsonArray{0, 12}}, {"work", QJsonArray{used[n], 24}}}}, {"served_last_minute", asked[n]}});
    four.insert("nodes", nodes);
    four.insert("coverage", QJsonObject{{"proven", 4}, {"known", 4}, {"declared", 0}});
    four.insert("capacity", QJsonObject{{"light_places", 48}, {"light_used", 0}, {"light_miners_estimate", 0}, {"work_places", 96}, {"work_used", 7},
                                        {"served_last_minute", 287}, {"served_per_minute_last_hour", 552}, {"peak_minute_24h", 3577}});
    present(four, 5000, "quatre");
    view->changeMotion().finish();
    // Two codes of one person, and two nodes under one code: each person's nodes stand side by side, and this
    // computer's owner reads which node is their other computer.
    check(view->picture().nodes.at(0).owner == view->picture().nodes.at(1).owner && view->picture().nodes.at(1).used == 1, "two nodes of one owner stand side by side");
    dialog.setPersons([](const QString& end) { return end == "29a7198f" || end == "abababab" ? QStringLiteral("wizz") : QString{}; }, [] { return QStringLiteral("wizz"); });
    present(four, 5000, "personne");
    view->changeMotion().finish();
    if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("personne-finie.png"));
    check(view->picture().nodes.at(0).own && view->picture().nodes.at(1).owner == "29a7198f" && view->picture().nodes.at(2).owner == "abababab" && view->picture().nodes.at(3).owner == "0c857e60",
          "the nodes of one person under two codes stand side by side, the others keep their order");
    dialog.setPersons([](const QString& end) { return end; }, [] { return QString{}; });
    // His network of 25 Dec 2026, 96 connections a node, and the picture some seconds later.
    auto real = four;
    auto places96 = real.value("nodes").toArray();
    for (qsizetype n = 0; n < places96.size(); ++n) { auto node = places96.at(n).toObject(); auto held = node.value("places").toObject(); held.insert("work", QJsonArray{held.value("work").toArray().at(0), 96}); held.insert("light", QJsonArray{n == 0 ? 1 : 0, 64}); node.insert("places", held); node.insert("served_last_minute", asked[n] * 3 / 2); places96.replace(n, node); }
    real.insert("nodes", places96);
    // One connection held on this node: the figure on the right may not say that nobody is there.
    auto held96 = real.value("capacity").toObject(); held96.insert("light_places", 256); held96.insert("light_used", 1); held96.insert("light_miners_estimate", 1); held96.insert("work_places", 384); real.insert("capacity", held96);
    check(networkIndexPicture(real).miners() != "0" && networkIndexPicture(real).minersDetail() == "1 connection, 2 each · 255 open", "a Light Miner drawn on a ring is counted on the right");
    dialog.present(real, 5000);
    view->changeMotion().finish();
    for (int i = 0; i < 25; ++i) view->flow().step(100);
    if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("reel-limite-12.png"));
    choose(6);
    if (!captures.isEmpty()) dialog.grab().save(QDir(captures).filePath("reel-limite-6.png"));
    choose(12);
    dialog.present(four, 5000);
    view->changeMotion().finish();
    check(view->picture().room() == "93 %" && view->picture().roomDetail() == "89 of 96 are free, all nodes together", "four nodes and seven connections");
    auto crowd = four;
    for (int n = 4; n < 15; ++n) { auto o = nodes.at(n % 4).toObject(); o.insert("own", false); o.insert("saturated", n == 6);
        o.insert("places", QJsonObject{{"light", QJsonArray{n % 12, 12}}, {"work", QJsonArray{n == 6 ? 24 : n + 6, 24}}}); nodes.append(o); }
    crowd.insert("nodes", nodes);
    present(crowd, 5000, "quinze");
    dialog.resize(820, 540);
    present(four, 5000, "petite");
    dialog.hide();
    check(!view->moving(), "a hidden window costs nothing");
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
    auto* word = static_cast<HorizonGatewayLabel*>(label);
    for (const auto* state : {"fluid", "busy", "saturated", "unknown"}) {
        const QString name = QString::fromLatin1(state);
        selector->setNetworkIndex(cases.value(name).toObject());
        // Model 11A: the first level is simply there, the next ones move, and the same one again does not.
        check(word->motion().moving() == (name != "fluid"), "the level moves only when a reading changes it: " + name);
        for (const int ms : {120, 260}) if (word->motion().moving()) {
            word->motion().hold(ms);
            if (!captures.isEmpty()) top->grab().save(QDir(captures).filePath(QStringLiteral("niveau-%1-%2.png").arg(name).arg(ms)));
        }
        word->motion().finish();
        selector->setNetworkIndex(cases.value(name).toObject());
        check(!word->motion().moving(), "the same level again moves nothing: " + name);
        if (name == "busy") check(PaintsAtRest::during(label, 1000) == 0, "the level is painted at rest");
        if (name == "fluid") check(selector->networkLightPlaces().contains("10 / 36"), "network occupancy alongside the local peers");
        check(label->text() == "Network · " + networkIndexStateName(name), "the label shows " + name);
        check(label->accessibleName() == label->text(), "the label is named for " + name);
        QApplication::processEvents();
        check(label->contentsRect().width() >= label->fontMetrics().horizontalAdvance(label->text()),
              "the word is never cut for " + name);
        check(label->width() == width, "the control stays put for " + name);
        const auto drawn = label->grab().toImage().convertToFormat(QImage::Format_RGB32);
        const double scale = drawn.devicePixelRatio();
        const auto empty = [&](int x) { for (int y = 6; y < label->height() - 6; ++y) if (drawn.pixel(int(x * scale), int(y * scale)) != drawn.pixel(int(x * scale), int(6 * scale))) return false; return true; };
        int air = 0;
        while (air < 20 && empty(20 + air)) ++air;
        check(air >= 6 && !empty(18), "six pixels between the bars and the word for " + name);
        int right = 0;
        while (right < 40 && empty(label->width() - 4 - right)) ++right;
        check(right >= 3, "the word keeps clear of the border for " + name);
        if (!captures.isEmpty()) label->grab().save(QDir(captures).filePath("barres-" + name + ".png"));
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(4, 4), label->mapToGlobal(QPointF(4, 4)), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(label, &release);
        QApplication::processEvents();
        auto* dialog = host.window()->findChild<QDialog*>("pgn-network-index-details");
        check(dialog && dialog->isVisible(), "a click opens the cards for " + name);
        if (!dialog) continue;
        check(dialog->accessibleName() == "Network, " + networkIndexStateName(name), "the window follows the index for " + name);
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
    // The Refresh button of the window (Alex, 25 Dec 2026): it asks at once, says so, and tells a silence.
    {
        label->setFocus();
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(label, &press);
        selector->setNetworkIndex(cases.value("fluid").toObject());
        auto* dialog = host.findChild<QDialog*>("pgn-network-index-details");
        auto* refresh = dialog ? dialog->findChild<QPushButton*>("pgn-network-index-refresh") : nullptr;
        check(refresh && refresh->isVisible(), "the window has its Refresh button");
        if (refresh) {
            const int before = asked;
            const auto calm = dialog->grab().toImage();
            refresh->click();
            QElapsedTimer seen;
            seen.start();
            while (seen.elapsed() < 300) QApplication::processEvents(QEventLoop::AllEvents, 20);
            check(asked == before + 1, "Refresh asks the nodes at once");
            check(refresh->text().startsWith("Asking the nodes") || refresh->findChild<QWidget*>("pgn-loading-outline")->isVisible(), "the button shows the reading");
            if (!captures.isEmpty()) dialog->grab().save(QDir(captures).filePath("refresh-lecture.png"));
            selector->setNetworkIndex({});
            while (seen.elapsed() < 1000) QApplication::processEvents(QEventLoop::AllEvents, 20);
            check(!refresh->findChild<QWidget*>("pgn-loading-outline")->isVisible(), "the reading ends");
            const auto silent = dialog->grab().toImage();
            check(silent != calm, "a silence is told");
            if (!captures.isEmpty()) silent.save(QDir(captures).filePath("refresh-sans-reponse.png"));
            selector->setNetworkIndex(cases.value("fluid").toObject());
            if (!captures.isEmpty()) dialog->grab().save(QDir(captures).filePath("refresh-repos.png"));
        }
        if (dialog) dialog->close();
        QApplication::processEvents();
    }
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
