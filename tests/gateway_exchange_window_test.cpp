// The full node's answers as this Horizon measured them: a 10-minute window
// and the words shown next to the mode switch. Every node is counted the same way.
#include "ui/gateway_exchange_window.h"
#include <QJsonObject>
#include <iostream>

static int failures = 0;
static void check(bool okay, const char* label) {
    if (okay) return;
    ++failures;
    std::cerr << "FAIL " << label << '\n';
}

using pgn::ui::GatewayExchange;
using pgn::ui::GatewayExchangeWindow;
using pgn::ui::gatewayExchangeText;

static constexpr qint64 Minute = 60 * 1000;

static QString label(const GatewayExchangeWindow& window, qint64 now) {
    return gatewayExchangeText(window.nodes(now), window.measured()).label;
}

static void empty() {
    GatewayExchangeWindow window;
    check(window.nodes(0).isEmpty() && !window.measured(), "nothing is known before the first exchange");
    check(label(window, 0) == "Full node · Not measured yet", "no number before the first exchange");
    check(!window.record({"node.example", -1, false}, 0), "a negative wait is refused");
    check(!window.record({"", 0.2, false}, 0), "an exchange needs its node");
    check(!window.measured(), "a refused sample measures nothing");
}

static void answers() {
    GatewayExchangeWindow window;
    window.record({"node.example", 0.5, false}, 0);
    window.record({"node.example", 0.2, false}, 1000);
    window.record({"node.example", 0.3, false}, 2000);
    window.record({"node.example", 2.0, true}, 3000);
    const auto nodes = window.nodes(4000);
    check(nodes.size() == 1, "one node");
    if (nodes.isEmpty()) return;
    check(nodes.first().answered == 3 && nodes.first().refused == 1, "answers and refusals are counted apart");
    check(qFuzzyCompare(nodes.first().typicalSeconds, 0.3), "the typical wait is the median answer");
    check(qFuzzyCompare(nodes.first().slowestSeconds, 0.5), "the slowest wait is an answer, not a refusal");
    const auto text = gatewayExchangeText(nodes, true);
    check(text.label == "Full node · answers in 0.3 s · 1 refused in 10 min", "the label in plain words");
    check(text.refusals, "a refusal is marked");
    check(text.tooltip.contains("node.example · 3 answers, typical 0.3 s, slowest 0.5 s · 1 refused"),
          "the tooltip names the node it measured");
    check(!text.label.contains('%') && !text.tooltip.contains('%'), "never a percentage");

    window.record({"node.example", 0.4, false}, 5000);
    check(qFuzzyCompare(window.nodes(6000).first().typicalSeconds, 0.35), "an even count takes the middle of two");
}

static void tenMinutes() {
    GatewayExchangeWindow window;
    window.record({"node.example", 0.2, true}, 0);
    window.record({"node.example", 0.6, false}, 5 * Minute);
    check(label(window, 10 * Minute) == "Full node · answers in 0.6 s · 0 refused in 10 min",
          "an exchange of exactly 10 minutes ago has left");
    check(label(window, 10 * Minute - 1) == "Full node · answers in 0.6 s · 1 refused in 10 min",
          "an exchange of under 10 minutes ago still counts");
    check(label(window, 15 * Minute) == "Full node · no exchange in 10 min", "the window empties");
    check(window.measured(), "having measured is remembered");
    window.record({"node.example", 0.1, false}, 30 * Minute);
    check(window.nodes(30 * Minute).first().answered == 1, "old exchanges never come back");

    GatewayExchangeWindow crowded;
    for (int index = 0; index < 5000; ++index) crowded.record({"node.example", 0.1, false}, index);
    check(crowded.nodes(5000).first().answered == GatewayExchangeWindow::MaxExchanges, "the window keeps a bounded memory");
}

static void everyNode() {
    GatewayExchangeWindow window;
    window.record({"first.example", 0.2, false}, 0);
    window.record({"second.example", 1.0, true}, 1000);
    window.record({"second.example", 1.0, true}, 2000);
    const auto nodes = window.nodes(3000);
    check(nodes.size() == 2 && nodes.first().host == "second.example", "the node used most comes first, whatever its name");
    const auto text = gatewayExchangeText(nodes, true);
    check(text.label == "Full node · no answer · 2 refused in 10 min", "a node that never answered says so");
    check(text.tooltip.contains("first.example · 1 answer, typical 0.2 s, slowest 0.2 s · 0 refused") &&
              text.tooltip.contains("second.example · 0 answers · 2 refused"),
          "every node is listed the same way");

    GatewayExchangeWindow tie;
    tie.record({"b.example", 0.2, false}, 0);
    tie.record({"a.example", 0.2, false}, 1000);
    check(tie.nodes(2000).first().host == "a.example", "between equals, the most recent comes first");
}

static void seconds() {
    using pgn::ui::gatewayExchangeSeconds;
    check(gatewayExchangeSeconds(0.004) == "under 0.1 s", "a local node is not shown as zero");
    check(gatewayExchangeSeconds(0.25) == "0.2 s" || gatewayExchangeSeconds(0.25) == "0.3 s", "tenths");
    check(gatewayExchangeSeconds(1.26) == "1.3 s", "seconds with a tenth");
    check(gatewayExchangeSeconds(12.4) == "12 s", "long waits in whole seconds");
}

static void packets() {
    using pgn::ui::gatewayExchangeFrom;
    const auto good = gatewayExchangeFrom(QJsonObject{{"host", "node.example"}, {"port", 8443}, {"seconds", 0.312}, {"refused", false}});
    check(good && good->host == "node.example" && qFuzzyCompare(good->seconds, 0.312) && !good->refused, "a miner packet is read");
    check(gatewayExchangeFrom(QJsonObject{{"host", "127.0.0.1"}, {"seconds", 0}, {"refused", true}}).has_value(), "a local node is read");
    check(!gatewayExchangeFrom(QJsonObject{{"host", "bad host"}, {"seconds", 0.1}, {"refused", false}}), "a host must be a name");
    check(!gatewayExchangeFrom(QJsonObject{{"host", "node.example"}, {"seconds", "0.1"}, {"refused", false}}), "a wait must be a number");
    check(!gatewayExchangeFrom(QJsonObject{{"host", "node.example"}, {"seconds", -0.1}, {"refused", false}}), "a wait is never negative");
    check(!gatewayExchangeFrom(QJsonObject{{"host", "node.example"}, {"seconds", 0.1}}), "refused must be said");
}

int main() {
    empty();
    answers();
    tenMinutes();
    everyNode();
    seconds();
    packets();
    std::cout << (failures ? "FAILED " : "PASS ") << failures << '\n';
    return failures != 0;
}
