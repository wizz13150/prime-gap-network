"""D13/D16. Shared miner clock and native work page probe."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

from incident_ranges import exp
import light_ticket_cycle as cycle

E = exp.ISSUE + 3600


class ClockCase(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(TemporaryDirectory()))

    def stream(self, genesis, offer, wall, mono, folder, *, interrupt=False):
        folder.mkdir(exist_ok=True)
        client = Mock(genesis=genesis)
        client.observe_planned_work.return_value = (exp.PARENT, dict(offer))
        miner = cycle.LightTicketCycle(client, actor="miner", actor_script=exp.ALICE, sign=None, state=folder)
        accepted = []

        class InterruptedSearch(Exception):
            pass

        def compute(assignment, *_):
            accepted.append(assignment.get(cycle.TICKET_HOUR_ENDS))
            if interrupt:
                raise InterruptedSearch
            return assignment, offer["ticket"]

        miner.compute_planned = compute
        with patch.object(cycle, "time", return_value=wall), patch.object(cycle, "monotonic", return_value=mono):
            try:
                miner.stream_planned(exp.ANCHOR, 0, None, lambda: False, follow_gold_plan=True,
                                     round_limit=1, publish_report=lambda *a, **k: None)
            except InterruptedSearch:
                self.assertTrue(interrupt)
        self.assertEqual(len(accepted), 1)
        return miner, accepted[0]


NATIVE_DURATION_PROBE = r"""
// D16. The real Gold rule table and getpgnstate duration fields, with a stub RPC sink.
#include <wallet/public_work_snapshot.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

struct uint256 {
    std::string_view text;
    static uint256 FromHex(std::string_view value) { return {value}; }
    std::string GetHex() const { return std::string{text}; }
    bool operator==(const uint256&) const = default;
};
#include "d16_rules.inc"
#include "d16_lease.inc"
using namespace pgn::core;

static int64_t GetTime() { return 1700000000; } // before the two hours

struct Manager {
    uint256 hashGenesisBlock;
    const Manager& GetConsensus() const { return *this; }
};
struct Budget { struct { struct { struct { bool allow_time_leases; } request; } scan; } schedule; };
struct Page {
    QJsonObject fields;
    void pushKV(const char* key, uint64_t value) {
        fields.insert(QString::fromLatin1(key), qint64(value));
        std::cout << key << ' ' << value << '\n';
    }
};

int main(int argc, char** argv)
{
    if (argc != 3) return 1;
    const Manager manager{{argv[1]}};
    Budget budget{};
    budget.schedule.scan.request.allow_time_leases = std::string_view{argv[2]} == "yes";
    Page result;
    #include "d16_state.inc"

    // Existing Qt readers must accept both versions and continue to reject a broken head.
    const QString genesis = QString::fromLatin1(argv[1]);
    for (bool legacy : {true, false}) {
        auto state = result.fields;
        if (legacy) state.remove("self_reservation_seconds");
        state.insert("genesis", genesis);
        state.insert("bestblockhash", QString(64, 'a'));
        state.insert("height", 25);
        QJsonArray leases;
        for (int n = 1; n <= 100; ++n)
            leases.append(QJsonObject{{"request", QString::number(n, 16).rightJustified(64, '0')}});
        state.insert("leases", leases);
        const auto valid = [&](const QJsonObject& page) {
            return pgn::wallet::validatePublicWorkSnapshot(page, genesis, "tickets", 0, 100).isEmpty();
        };
        QJsonObject page{{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", 0}, {"limit", 100},
                         {"state", state}, {"reports", QJsonArray{}}, {"audits", QJsonArray{}}};
        if (!valid(page)) return 2;
        page.insert("padding", QString(524288, 'x'));
        if (valid(page)) return 3;
        page.remove("padding");
        state.insert("bestblockhash", QString(64, '0'));
        page.insert("state", state);
        if (valid(page)) return 4;
    }
}
"""
