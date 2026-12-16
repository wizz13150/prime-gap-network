"""PP. Qualification must reconcile the full registry even without a single alert line."""
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import unittest

from pillar_registry_probe import UnknownSample, check_sample, reconcile


def digest(number):
    return f"{number:064x}"


def audited(n, h, owner, subject=None):
    value = dict(request_id=digest(subject or n), certified_owner=owner,
                 certified_report=digest(n+int(owner,16)*100), audited=True,
                 settlement_block=digest(h),
                 jobs=[dict(slot=k, state="passed", passed_height=h) for k in (0, 1)])
    if subject:
        value.update(report_kind="ticket", ticket_request=digest(n))
    return value


def fixture():
    # Seven blocks, with two successive Golds from one report. Blocks 3 to 7 observed.
    sample = dict(genesis=digest(100), head_before=digest(7), head_after=digest(7),
                  blocs=[], rapports=[], inclus=[], gagnants_registre=[])
    for h in range(1,8):
        sample["blocs"].append(dict(h=h, hash=digest(h), parent=digest(100 if h == 1 else h-1), t=h))
        if h < 3:
            continue
        row = audited(100+h if h != 4 else 103, 5 if h == 3 else h, "aa")
        if h != 4:
            sample["rapports"].append(row)
        sample["gagnants_registre"].append(dict(height=h,block=digest(h),request=row["request_id"],
                                               report_root=row["certified_report"],owner="aa"))
    return sample


class RegistryWindow(unittest.TestCase):
    def setUp(self):
        self.data = fixture()

    def check(self):
        return check_sample(self.data, 3)

    def test_two_golds_from_one_ticket_are_not_two_settlements(self):
        result = self.check()
        self.assertEqual((result["plages_doublees"], result["gold_sans_rapport"]), (0, 0))

    def test_ordinary_audit_of_identical_report_does_not_cover_the_gold(self):
        row = self.data['rapports'][0]
        request = row['request_id']
        row.update(ticket_request=request,request_id=digest(999),report_kind='ticket')
        self.assertEqual(self.check()['orphelins'],[request])

    def test_1087_two_owners_single_request_window_starts_after_first(self):
        rows = [audited(1087,312,"0b0c6d34",2001), audited(1087,368,"7c9af504",2002)]
        heights = {digest(k):k for k in (312,368)}
        for stream in (rows,rows[::-1]):
            actual = reconcile(stream, heights, range(362,453))
            self.assertEqual(actual["repeated"],{digest(1087): [(312,digest(2001)),(368,digest(2002))]})
            self.assertFalse(reconcile(stream,heights,range(369,453))["repeated"])

    def test_136_window_and_two_later_incidents_from_h503(self):
        source = Path(__file__).with_name("pillar_pairs_h503.json")
        self.assertLess(source.stat().st_size, 8192)
        raw = source.read_bytes().replace(b"\r\n", b"\n")
        self.assertEqual(sha256(raw).hexdigest(),
                         "127d41eab273db3d58e5a3915557386a21874904482c1959a83fa461a1897e76")
        pairs = json.loads(raw)["tickets"]
        rows, heights, labels = [], {}, {}
        for ticket, (a, b) in pairs.items():
            self.assertEqual((a["start"],a["end"],a["ticket_request"]),
                             (b["start"],b["end"],b["ticket_request"]))
            self.assertNotEqual(a["miner_script"],b["miner_script"])
            self.assertNotEqual(a["request_id"],b["request_id"])
            labels[a["ticket_request"]] = int(ticket)
            for entry in (a, b):
                heights[entry["block"]] = entry["height"]
                rows.append(dict(request_id=entry["request_id"], report_kind="ticket",
                                 ticket_request=entry["ticket_request"], audited=True,
                                 certified_owner=entry["miner_script"], certified_report=entry["report_root"],
                                 settlement_block=entry["block"],
                                 jobs=[dict(slot=k, state="passed", passed_height=h) for k,h in entry["slots"]]))
        def doubles(period):
            repeated = reconcile(rows, heights, period)["repeated"]
            return {labels[q]:[h for h,_ in entries] for q,entries in repeated.items()}
        self.assertEqual(doubles(range(362,453)), {1087:[312,368]})
        self.assertEqual(doubles(range(453,504)), {1420:[439,494],1450:[440,503]})

    def test_shared_settlement_block_does_not_hide_rivals(self):
        self.data["rapports"] += [audited(1450,6,"ee",2001),audited(1450,6,"bb",2002)]
        self.assertEqual(self.check()["plages_doublees"],1)

    def test_incomplete_report_is_not_green_even_without_a_receipt(self):
        self.data["rapports"].append(dict(request_id=digest(1209),audited=False))
        self.assertEqual(self.check()["rapports_non_audites"],1)
        self.data["rapports"][-1]["audited"]=True
        self.assertEqual(self.check()["recus_manquants"],1)

    def test_wrong_owner_or_root_cannot_cover_an_included_report(self):
        other = audited(1450,6,"bb",201)
        self.data["rapports"].append(other)
        for owner,root in (("aa",other['certified_report']),("bb",digest(99))):
            self.data["inclus"] = [f"{digest(1450)} {owner} 3 {root}"]
            self.assertEqual(self.check()["gold_sans_rapport"],1)
        self.data["inclus"] = [f"{digest(1450)} bb 3 {other['certified_report']}"]
        self.assertEqual(self.check()["gold_sans_rapport"],0)

    def test_two_distinct_slots_have_to_pass_at_that_height(self):
        for slot in (dict(slot=0),dict(state="assigned"),dict(passed_height=4)):
            self.data=fixture()
            self.data["rapports"][0]["jobs"][1].update(slot)
            self.assertEqual(self.check()["rapports_non_audites"],1)

    def test_missing_winner_not_hidden_by_other_member(self):
        self.data["rapports"].pop(0)
        self.data["rapports"].append(audited(103,6,"bb",7000))
        result = self.check()
        self.assertEqual(result["orphelins"],[digest(103)])
        self.assertEqual(result["en_attente_registre"],[])

    def test_newest_gold_tracked_before_due(self):
        self.data["rapports"].pop()
        self.assertEqual(self.check()["en_attente_registre"],[digest(107)])

    def test_incomplete_pages_and_changed_branch_are_not_green(self):
        for change in (lambda d:d.update(head_after=digest(8)),
                       lambda d:d["blocs"].pop(2), lambda d:d["gagnants_registre"].pop(),
                       lambda d:d["rapports"].append(deepcopy(d["rapports"][1])),
                       lambda d:d["blocs"][2].update(parent=digest(1)),
                       lambda d:d["rapports"][0].update(settlement_block=digest(91)),
                       lambda d:d["inclus"].append("no evidence")):
            data = fixture()
            change(data)
            with self.assertRaises(UnknownSample):
                check_sample(data,3)
