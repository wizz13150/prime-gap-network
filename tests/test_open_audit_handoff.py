"""Plan 81, step 3, phase 7: the open audit dialogue in production, through the light miner.

1. The full node's challenger key comes from its own Core wallet under a fixed label: created at the first
   start, found again at every later start, never the Work identity, and it signs only as itself.
2. End to end over the real HTTP routes (loopback_http handler, LightWorkClient, CompactAuditHandoff):
   the miner's light miner opens its claimed Gold at the beacon (its acknowledgement and count opening, the
   node's pledge); a drawn auditor's light miner takes the job, computes it on its engine (a fake GPU giving
   native reports) and returns its signed answers; its node keeps and relays them. A request signed by
   another key, or for another identity, is refused.
3. A fork: an opening for another branch's claim (beacon unknown here, or off the best chain) is set aside
   without a strike; with its beacon on this node's best chain, or with a bad signature, it is a strike.
"""
from contextlib import ExitStack
from http.client import HTTPConnection
from pathlib import Path
from threading import Lock, Thread
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
TESTS = Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS))
import test_relay_open_audits as base  # noqa: E402  (its fakes: Core, signer, reports, fake GPU)
import compact_audit_worker  # noqa: E402
import gold_audit_proof  # noqa: E402
import light_work_client  # noqa: E402
import loopback_http  # noqa: E402
import open_gold_audits  # noqa: E402
import relay_open_audits  # noqa: E402
from compact_audit_worker import CompactAuditHandoff, OpenAuditJob  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402
from light_work_client import LightWorkClient  # noqa: E402
from report_commitment import canonical_bytes  # noqa: E402
from relay_open_audits import (CHALLENGER_LABEL, OpeningKind, OpenAuditService, ReceiptKind, WalletChallenger,  # noqa: E402
                               open_audit_route, production_open_audit_options)
from work_relay import STALE  # noqa: E402

CHAIN, OWNER, AUDITOR, CHALLENGER = base.CHAIN, base.OWNER, base.AUDITOR, base.CHALLENGER
PIN = "5e" * 32


class FakeWallet:
    """A Core wallet: getaddressesbylabel, getnewaddress, getaddressinfo, signmessage."""

    def __init__(self):
        self.labels, self.created = {}, 0

    def call(self, method, params=None, wallet=False):
        assert wallet is True
        if method == "getaddressesbylabel":
            found = {address: {"purpose": "receive"} for address, label in self.labels.items() if label == params[0]}
            if not found:
                raise CoreRpcError(-11, "No addresses with label " + params[0])
            return found
        if method == "getnewaddress":
            self.created += 1
            address = f"rb1qdefi{self.created}"
            self.labels[address] = params[0]
            return address
        if method == "getaddressinfo":
            return dict(ismine=params[0] in self.labels, scriptPubKey="0014" + "%040x" % len(params[0]))
        if method == "signmessage":
            return "sig:" + params[0] + ":" + params[1]
        raise AssertionError(method)


class HttpGateway:
    """The gateway methods the loopback handler calls, over one fake Core."""

    def __init__(self, core, service):
        self.genesis, self.rpc, self.open_audits = CHAIN, core, service

    def _ready_head(self, expected, operation):
        head = dict(genesis=CHAIN, head_hash=self.rpc.head, head_height=self.rpc.height, ready=True)
        if expected is not None and expected != head["head_hash"]:
            raise loopback_http.HeadChanged("Expected head is no longer current")
        return head

    def open_audit_work(self, payload):
        return open_audit_route(self, "work", payload)

    def open_audit_open(self, payload):
        return open_audit_route(self, "open", payload)

    def open_audit_answer(self, payload):
        return open_audit_route(self, "answer", payload)


class _PinnedSocket:
    """The TLS socket the client expects, over a plain loopback socket (the gateway TLS is not under test)."""

    def __init__(self, sock):
        self._sock = sock

    def getpeercert(self, binary_form=False):
        return b"certificate"

    def __getattr__(self, name):
        return getattr(self._sock, name)


class PlainConnection(HTTPConnection):
    def __init__(self, host, port, *, timeout=None, context=None):
        super().__init__(host, port, timeout=timeout)

    def connect(self):
        super().connect()
        self.sock = _PinnedSocket(self.sock)


class FakeCycle:
    def __init__(self, client, core, script, root):
        self.client, self.core, self.script = client, core, script
        self._report_state_lock = Lock()
        self.outbox = mock.Mock(root=Path(root))
        self.count_proof_helper = None
        self.computations = 0

    def sign(self, message):
        return base.sign(self.script, message)

    def _ready_head(self):
        return self.core.head

    def note_completed_computation(self):
        self.computations += 1

    def _retained_report(self, ticket, root=None):
        return None, {"computed": {"counts": [str(c) for c in base.COUNTS]}}


def serve(gateway):
    server = loopback_http.LoopbackHttpHarness(gateway)
    Thread(target=server.serve_forever, kwargs=dict(poll_interval=0.05), daemon=True).start()
    return server


class OpenAuditHandoffTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof, relay_open_audits, compact_audit_worker):
            stack.enter_context(mock.patch.object(module, "rules_for", base.self_rules))
        stack.enter_context(mock.patch.object(light_work_client, "HTTPSConnection", PlainConnection))
        stack.enter_context(mock.patch.object(light_work_client, "certificate_key_pin", lambda certificate: PIN))
        stack.enter_context(mock.patch.object(compact_audit_worker.EarlyGoldCountProof, "create",
                                              lambda helper, counts, retained=None: base.FakeCountProof()))
        self.folder = stack.enter_context(tempfile.TemporaryDirectory())
        self.core = base.FakeCore()
        self.stack = stack

    def node(self, identity, challenger=None):
        gateway = base.HeightGateway(self.core, identity)
        service = OpenAuditService(gateway, challenger=challenger, identity=identity, handoff=True)
        self.addCleanup(service.stop)
        http = HttpGateway(self.core, service)
        server = serve(http)
        self._ports = {**getattr(self, "_ports", {}), id(service): server.server_port}
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        client = LightWorkClient(f"https://127.0.0.1:{server.server_port}", CHAIN, PIN, owned_work=True)
        cycle = FakeCycle(client, self.core, identity, Path(self.folder) / identity[-6:])
        handoff = CompactAuditHandoff(cycle, base.run_jobs, base.verify, lambda text: None)
        return service, handoff, cycle

    def _port(self, service):
        return self._ports[id(service)]

    def test_challenger_key_needs_no_setting(self):
        wallet = FakeWallet()
        first = production_open_audit_options(wallet, AUDITOR)
        self.assertEqual(wallet.created, 1, "the first start creates the key")
        again = production_open_audit_options(wallet, AUDITOR)
        self.assertEqual(wallet.created, 1, "a later start finds the same key")
        self.assertEqual(first["challenger"].script, again["challenger"].script)
        self.assertEqual(list(wallet.labels.values()), [CHALLENGER_LABEL])
        self.assertEqual((first["identity"], first["handoff"]), (AUDITOR, True))
        key = first["challenger"]
        self.assertTrue(key.sign(key.script, "m").startswith("sig:"))
        with self.assertRaises(Exception):
            key.sign(AUDITOR, "m")
        with self.assertRaises(ValueError):
            OpenAuditService(base.FakeGateway(self.core, key.script), challenger=key, handoff=True)

    def test_light_miners_open_and_answer_over_http(self):
        miner_node, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        auditor_node, auditor, auditor_cycle = self.node(AUDITOR)
        report = base.report()
        state = dict(early_proof={"blind": "00" * 32, "count_root": report.count_root}, ticket="t", report_root="r")
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, report)])
        auditor._active = lambda: iter(())

        self.core.mine(beacon=False)
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(miner_node.openings, {}, "no beacon yet: nothing to open")
        self.core.mine(beacon=True)
        self.assertEqual(miner.open_audit_round(self.core.head), (), "the miner is never drawn for its own Gold")
        opening, data = miner_node.openings[base.REQUEST]
        self.assertEqual((opening.challenger, opening.report.owner, opening.beacon), (CHALLENGER, OWNER, base.BEACON))
        self.assertEqual(opening.sampled_counts(), tuple(base.COUNTS[i] for g in opening.partitions for i in g))
        self.assertEqual(miner.open_audit_round(self.core.head), (), "an opened Gold is not opened twice")
        self.assertEqual(miner_node.stats["opened"], 1)

        # The opening reaches the auditor's node by the relay.
        kind = OpeningKind(auditor_node)
        self.assertIs(kind.verify(data), True)
        kind.deliver(data)
        auditor_node.step()
        self.assertEqual(auditor_node.answers, {}, "handoff: the node itself computes nothing")
        jobs = auditor.open_audit_round(self.core.head)
        self.assertEqual(len(jobs), 1)
        self.assertIsInstance(jobs[0], OpenAuditJob)
        self.assertEqual(jobs[0].work["start"], str(base.START), "the work comes from the auditor's own Core")
        self.assertTrue(auditor.compute(jobs[0]))
        self.assertEqual(auditor_cycle.computations, 1)
        kept = auditor_node.answers[base.REQUEST][AUDITOR][0]
        self.assertEqual(tuple(c for a in kept for c in a["counts"]), opening.sampled_counts(),
                         "the light miner's engine recomputed the committed counts")
        self.assertEqual(auditor.open_audit_round(self.core.head), (), "an answered audit is not handed again")

    def test_an_opening_raced_by_a_reorganisation_waits_without_an_alert(self):
        miner_node, _, _ = self.node(OWNER, challenger=base.FakeChallenger())
        statuses = []
        cycle = FakeCycle(LightWorkClient(f"https://127.0.0.1:{self._port(miner_node)}", CHAIN, PIN, owned_work=True),
                          self.core, OWNER, Path(self.folder) / "raced")
        miner = CompactAuditHandoff(cycle, base.run_jobs, base.verify,
                                    lambda text: statuses.append(text) if "attention" in text else None)
        report = base.report()
        state = dict(early_proof={"blind": "00" * 32, "count_root": report.count_root}, ticket="t", report_root="r")
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, report)])
        other = "cd" * 32

        # 1. The draw moved between the miner's work and its opening.
        real_open = miner_node.miner_open

        def moved_before(actor, wire):
            self.core.mine(beacon=other)  # a new tip, on the other branch
            try:
                return real_open(actor, wire)
            finally:
                self.core.mine(beacon=True)
        miner_node.miner_open = moved_before
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(miner_node.openings, {})
        miner_node.miner_open = real_open

        # 2. The tip moved while Core checked the opening: Core refuses, the draw now has another beacon.
        real_call, raced = self.core.call, []

        def moving(method, params=None):
            if method == "pgnpreviewearlyaudit" and params and len(params) == 6 and not raced:
                raced.append(True)
                self.core.mine(beacon=other)
                raise CoreRpcError(-25, "The early audit anchor is not the beacon of this Gold claim")
            return real_call(method, params)
        self.core.call = moving
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(miner_node.openings, {})
        self.assertEqual(statuses, [], "a race with a reorganisation is never an alert")

        # 3. The next turn opens at the beacon of the branch that won.
        self.core.beacon = True
        self.core.mine()
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(miner_node.openings[base.REQUEST][0].beacon, base.BEACON)
        self.assertEqual(statuses, [])

        # 4. A refusal on an unmoved branch is still an alert.
        self.core.call = real_call
        miner_node.openings.clear()
        miner._open_asked.clear() if hasattr(miner, "_open_asked") else None
        self.core.opening_refusal = "Early audit count opening does not match its report root"
        self.core.mine()
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(statuses, ["Open Gold audit needs attention"])

    def test_routes_refuse_other_keys(self):
        service, _, _ = self.node(AUDITOR)
        gateway = HttpGateway(self.core, service)
        body = dict(actor=AUDITOR, reports=[])
        challenge = compact_audit_worker.dialogue_challenge(CHAIN, self.core.head, AUDITOR, "open-work", body)
        good = dict(body, head_hash=self.core.head, signature=base.sign(AUDITOR, challenge))
        self.assertEqual(open_audit_route(gateway, "work", good)["answer"], [])
        with self.assertRaises(relay_open_audits.InvalidScope):
            open_audit_route(gateway, "work", dict(good, signature=base.sign(base.OTHER, challenge)))
        other = dict(actor=base.OTHER, reports=[])
        challenge = compact_audit_worker.dialogue_challenge(CHAIN, self.core.head, base.OTHER, "open-work", other)
        with self.assertRaises(relay_open_audits.InvalidScope):
            open_audit_route(gateway, "work", dict(other, head_hash=self.core.head,
                                                   signature=base.sign(base.OTHER, challenge)))

    def test_last_of_32_reports_opens_in_first_round_after_beacon(self):
        service, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        # The first 31 reports are not the claims of their ranges. Only the last one is due.
        reports = [base.report("%064x" % k, k) for k in range(10, 41)] + [base.report()]
        self.core.ranges.update({r.range_number: base.REQUEST2 for r in reports[:-1]})
        state = dict(early_proof={"blind": "00" * 32, "count_root": base.FakeCountProof.count_root},
                     ticket="t", report_root="r")
        miner._active = mock.Mock(side_effect=lambda: iter(
            (Path(self.folder) / r.request, state, r) for r in reports))
        self.core.mine(beacon=True)
        with mock.patch.object(service, "miner_work", wraps=service.miner_work) as work:
            self.assertEqual(miner.open_audit_round(self.core.head), ())
        pages = [call.args[1] for call in work.call_args_list]
        self.assertIn(base.REQUEST, service.openings)
        self.assertEqual(service.stats["opened"], 1)
        self.assertEqual([len(page) for page in pages], [8, 8, 8, 8])
        self.assertEqual([row["request"] for page in pages for row in page], [r.request for r in reports])
        miner._active.assert_called_once_with()

    def test_later_work_page_does_not_clear_an_unopened_claim(self):
        service, _, _ = self.node(OWNER, challenger=base.FakeChallenger())
        self.core.mine(beacon=False)
        claim = relay_open_audits.report_wire(base.report())
        other = relay_open_audits.report_wire(base.report(base.REQUEST2, 7))
        self.assertEqual(service.miner_work(OWNER, [claim])["open"], [])
        self.assertEqual(service.own_openings_pending(), 1)
        service.miner_work(OWNER, [other])
        self.assertEqual(service.own_openings_pending(), 1)
        service.miner_work(OWNER, [claim])
        self.assertEqual(service.own_openings_pending(), 1)
        # Rotation can move that claim to a later page just when its beacon arrives.
        self.core.mine(beacon=True)
        service.miner_work(OWNER, [other])
        self.assertEqual(service.own_openings_pending(), 1)
        self.core.mine(audited=7)
        service.miner_work(OWNER, [claim])
        self.assertEqual(service.own_openings_pending(), 0)

    def test_other_pages_do_not_refresh_a_stale_pending_report(self):
        service, _, _ = self.node(OWNER, challenger=base.FakeChallenger())
        self.core.mine(beacon=False)
        with mock.patch.object(relay_open_audits, "time") as clock:
            clock.monotonic.return_value = 0
            service.miner_work(OWNER, [relay_open_audits.report_wire(base.report())])
            self.assertEqual(service.own_openings_pending(), 1)
            clock.monotonic.return_value = relay_open_audits.OWN_PENDING_FRESH + 1
            self.assertIsNone(service.own_openings_pending())
            service.miner_work(OWNER, [])
            self.assertEqual(service.own_openings_pending(), 0)

    def test_new_gold_never_crowded_out(self):
        _, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        state = dict(early_proof={"blind": "00" * 32, "count_root": base.FakeCountProof.count_root},
                     ticket="t", report_root="r")
        held = [base.report("%064x" % k, k) for k in range(1, 11)]
        miner._active = lambda: iter([(Path(self.folder) / r.request, state, r) for r in held])
        self.assertEqual(len(miner._open_audit_reports()), 8)
        for report in held[:3]:
            miner._mark_open(report.request, "settled")
        for report in held[3:8]:
            miner._mark_open(report.request, "opened")
        chosen = list(miner._open_audit_reports())
        self.assertEqual(chosen[:2], [held[8].request, held[9].request], "the Golds still to open come first")
        self.assertEqual(len(chosen), 7, "a settled Gold is never sent again")
        # The node says which retained reports are settled: the light miner stops sending them.
        miner._open_marks.clear()
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, base.report())])
        self.core.mine(audited=7)
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertIn(base.REQUEST, miner._open_audit_reports())
        for _ in range(relay_open_audits.SETTLE_DEPTH):
            self.core.mine()
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(miner._open_audit_reports(), {})


    def test_an_opened_gold_is_shown_again_until_settled(self):
        # Reviewer, 9 Dec 2026: with 8 reports still to open in front, an opened Gold was never shown again,
        # so its node never said it was settled and its record was never set aside.
        _, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        state = dict(early_proof={"blind": "00" * 32, "count_root": base.FakeCountProof.count_root},
                     ticket="t", report_root="r")
        held = [base.report("%064x" % k, k) for k in range(1, 21)]
        miner._active = lambda: iter([(Path(self.folder) / r.request, state, r) for r in held])
        miner._mark_open(held[0].request, "opened")
        chosen = list(miner._open_audit_reports())
        self.assertEqual(len(chosen), 8)
        self.assertIn(held[0].request, chosen, "one place stays for an opened Gold")
        self.assertEqual(chosen[-1], held[0].request, "the Golds still to open come first")

    def test_reports_without_a_gold_never_hold_the_queue(self):
        # WIZZ, 9 Dec 2026: most retained reports never became a Gold, so their node neither opens nor
        # settles them. Shown in a fixed order, the same 8 held every place and no Gold was ever opened.
        _, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        state = dict(early_proof={"blind": "00" * 32, "count_root": base.FakeCountProof.count_root},
                     ticket="t", report_root="r")
        held = [base.report("%064x" % k, k) for k in range(1, 21)]
        miner._active = lambda: iter([(Path(self.folder) / r.request, state, r) for r in held])
        shown = []
        def exchange(head, action, body):
            shown.append([report["request"] for report in body["reports"]])
            return dict(challenger=None, answer=[], open=[], settled=[])
        miner._open_audit_exchange = exchange
        for _ in range(3):
            self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(sorted(sum(shown, [])[:20]), sorted(r.request for r in held),
                         "every retained report is shown within three rounds")
        self.assertEqual(shown[2][:4], [held[16].request, held[17].request, held[18].request, held[19].request])

    def _two_records(self):
        _, miner, _ = self.node(OWNER, challenger=base.FakeChallenger())
        folder = Path(self.folder) / "records"
        folder.mkdir()
        state = dict(early_proof={"blind": "00" * 32, "count_root": base.FakeCountProof.count_root},
                     ticket="t", report_root="r")
        first, second = base.report("%064x" % 1, 1), base.report("%064x" % 2, 2)
        records = [(folder / "first.json", dict(state, ticket="again"), first), (folder / "second.json", state, second)]
        for path, saved, _ in records:
            path.write_bytes(canonical_bytes(saved) + b"\n")
        miner._active = lambda: iter([record for record in records if record[0].is_file()])
        notes = []
        miner.status = lambda text, **detail: notes.append(text)
        return miner, folder, state, first, second, notes

    def test_a_record_written_again_after_its_audit_never_stops_the_round(self):
        # Lab, 9 Dec 2026 (two miners, one stopped and started again): a Gold already set aside had a new active
        # record (a later publication of the same ticket wrote one). After the restart its node said "settled"
        # again, the name was held by a different file, and every open audit round of that miner stopped there:
        # it opened none of its Golds any more.
        miner, folder, state, first, second, notes = self._two_records()
        (folder / "first.json.settled").write_bytes(canonical_bytes(state) + b"\n")
        opened = []
        miner._open_own_gold = lambda head, state, report, beacon, challenger: opened.append(report.request)
        miner._open_audit_exchange = lambda head, action, body: dict(
            challenger=CHALLENGER, answer=[], open=[dict(request=second.request, beacon="b")], settled=[first.request])
        for _ in range(2):
            self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(opened, [second.request, second.request], "the other Gold is opened")
        self.assertNotIn("Open Gold audit needs attention", notes)
        self.assertFalse((folder / "first.json").exists(), "the record written again is set aside too")
        kept = sorted(folder.glob("first.json.settled*"))
        self.assertEqual(len(kept), 2, "nothing is deleted")
        self.assertEqual(compact_audit_worker.read_state(kept[0]), state)
        self.assertEqual(compact_audit_worker.read_state(kept[1]), dict(state, ticket="again"))
        self.assertEqual(list(miner._open_audit_reports()), [second.request])

    def test_one_gold_that_cannot_be_opened_never_stops_the_others(self):
        miner, folder, state, first, second, notes = self._two_records()
        opened = []
        def open_own(head, state, report, beacon, challenger):
            if report.request == first.request:
                raise ValueError("refused")
            opened.append(report.request)
        miner._open_own_gold = open_own
        miner._open_audit_exchange = lambda head, action, body: dict(
            challenger=CHALLENGER, answer=[], settled=[],
            open=[dict(request=first.request, beacon="b"), dict(request=second.request, beacon="b")])
        self.assertEqual(miner.open_audit_round(self.core.head), ())
        self.assertEqual(opened, [second.request])
        self.assertEqual(notes.count("Open Gold audit needs attention"), 1)
        self.assertEqual(miner._open_marks.get(first.request), None, "it is tried again at the next round")
        self.assertEqual(miner._open_marks.get(second.request), "opened")


class ForkTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof, relay_open_audits):
            stack.enter_context(mock.patch.object(module, "rules_for", base.self_rules))
        self.core = base.FakeCore()
        self.headers = {}
        call = self.core.call

        self.unclaimed = False

        def with_headers(method, params=None):
            if method == "getpgngoldauditdraw" and self.unclaimed:
                raise CoreRpcError(-25, "The range has no Gold claim on this branch")
            if method == "getblockheader":
                if params[0] not in self.headers:
                    raise CoreRpcError(-5, "Block not found")
                return dict(hash=params[0], confirmations=self.headers[params[0]])
            return call(method, params)

        self.core.call = with_headers
        service = OpenAuditService(base.HeightGateway(self.core, AUDITOR))
        self.addCleanup(service.stop)
        self.kind = OpeningKind(service)
        # Another branch claimed range 7 for another report: this node's draw names REQUEST2 there.
        self.core.ranges[7] = base.REQUEST2
        self.opening = base.open_audit(base.report(), base.BEACON, CHALLENGER, base.sign, base.FakeCountProof(),
                                       nonce="9a" * 32)
        self.data = OpeningKind.encode(CHAIN, self.opening)

    def test_other_branch_is_never_a_strike(self):
        # Another branch may become this node's branch: judged again later, never refused for good (essai-5).
        self.assertIsNone(self.kind.verify(self.data), "beacon unknown here: another branch, no strike")
        self.headers[base.BEACON] = -1
        self.assertIsNone(self.kind.verify(self.data), "beacon off the best chain: no strike")
        self.headers[base.BEACON] = 3
        self.assertIs(self.kind.verify(self.data), False,
                      "beacon on this best chain: no honest branch holds that opening")
        wire = self.opening.to_wire()
        forged = OpeningKind.encode(CHAIN, open_gold_audits.OpenGoldAuditOpening.from_wire({**wire, "nonce": "9b" * 32}))
        self.headers.clear()
        self.assertIs(self.kind.verify(forged), False, "a bad signature is a strike on any branch")

    def test_an_opening_from_a_partition_waits_for_the_reorganisation(self):
        """Essai-5, 10 Dec 2026: two Golds mined during a partition were never audited. At reconnection the
        neighbour's opening arrived while this node was still on its own branch, where the range had no claim:
        Core refused the draw, the relay took it for a bad piece (a strike) and never asked for it again. Whatever
        depends on this node's branch is judged again later, never refused for good."""
        self.core.ranges[7] = base.REQUEST
        self.unclaimed = True
        self.assertIsNone(self.kind.verify(self.data), "no claim on this branch yet: judged again later, no strike")
        self.unclaimed = False
        self.core.mine(audited=7)
        self.assertIsNone(self.kind.verify(self.data), "audited on this branch, which may still lose: judged later")
        self.core.audited.discard(7)
        self.core.mine()  # the reorganisation: a new head
        self.assertIs(self.kind.verify(self.data), True, "after the reorganisation the same piece is accepted")
        self.core.mine(audited=7)
        self.assertIsNone(self.kind.verify(self.data))
        for _ in range(relay_open_audits.SETTLE_DEPTH):
            self.core.mine()
        self.assertEqual(self.kind.verify(self.data), STALE, "audited for SETTLE_DEPTH blocks: refused once, as before")

    def test_each_new_head_announces_the_audit_pieces_again(self):
        service = self.kind.service
        calls = []
        service.on_new_head = lambda: calls.append(self.core.head)
        service.step()
        self.assertEqual(calls, [], "the first head seen is no change")
        service.step()
        self.assertEqual(calls, [], "same head: nothing")
        self.core.mine()
        service.step()
        self.assertEqual(calls, [self.core.head])

    def test_other_branch_receipt_is_never_a_strike(self):
        receipt = ReceiptKind(self.kind.service)
        data = ReceiptKind.encode(CHAIN, base.REQUEST, 7, "ab" * 300)
        self.assertIsNone(receipt.verify(data), "a receipt anchored on another branch: no strike, judged later")
        self.headers[base.BEACON] = 2
        self.assertIs(receipt.verify(data), False, "anchored on this best chain: a strike")
        self.headers.clear()
        self.core.opening_refusal = "Early audit answers are not from two drawn authors"
        self.assertIs(receipt.verify(data), False, "a receipt Core refuses is a strike on any branch")


if __name__ == "__main__":
    unittest.main()
