"""Number Lens: no view may disappear (Alex, 9 Dec 2026: enrich, never simplify).

Runs the page's own routing script (assets/number-lens.html, up to the route table) in Node with a minimal
document, then checks that:
- every view listed in tests/data/number-lens-views.txt is a route, and no route is missing from that list
  (a new view is added to the list in the same commit, so the list only grows);
- every route leads to its own native pane "native-<id>" in the page: no view is a frozen document in a frame, and
  nothing of an earlier chain or of a made-up example stays in the page (Alex, 17 Dec 2026: real data only).
"""
import html
import json
import re
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "assets" / "number-lens.html"
VIEWS = ROOT / "tests" / "data" / "number-lens-views.txt"
NODE = shutil.which("node") or (r"C:\Program Files\nodejs\node.exe" if Path(r"C:\Program Files\nodejs\node.exe").is_file() else None)

# Views of the published Beta 130 (6741a5da) that carry another title today. Alex validates each line.
# A view may be renamed only here; it may never disappear.
RENAMED = {
    # Range: the numbers and their search. Ticket: the range, its number, its lease and its audits (23 Dec 2026).
    "extremes-live": (["Extremes per ticket"], "Extremes per range"),
    "merit-series": (["Merit over your tickets"], "Merit over your ranges"),
    "ticket-microscope": (["Ticket microscope"], "Range microscope"),
    "disclosure-span-v2": (["Disclosure span · Volume II"], "Disclosure over time"),
    "gap-section": (["Anatomy of a gap"], "Exact proof of a gap"),
    "exact-records-live": (["Records on the current chain"], "Best gap of each range"),
    "gap-scale": (["Gap sizes by prime scale", "Gap sizes to 10³⁰"], "Gap sizes to 1e30"),
    "spot-real": (["Can you find the real primes?"], "Spot the real data"),
    "surprise-board": (["Which surprises survive all the looks?"], "Surprise board"),
    "findings-notebook": (["Your findings, ready to check"], "Findings notebook"),
    "ticket-map": (["Do some tickets look alike?", "Map of tickets (UMAP)"], "Map of ranges (UMAP)"),
    "persistence-diagram": (["Do the ticket profiles hide groups or loops?"], "Persistence diagram (TDA)"),
    "two-orders-v2": (["Numerical and chain order · Volume II"], "Order scatter"),
    "cap-v2": (["Retained-list ceiling · Volume II", "Gaps per ticket"], "Gaps per range"),
    "delays-v2": (["Disclosure delays · Volume II"], "Audit timeline"),
    "residue-ring": (["Residue ring"], "Residue wheel"),
    "field-test": (["Test Volume I on PGN"], "Tests on this chain"),
    "source-export": (["Provenance and local exports"], "Source + Export"),
    "production": (["PGN evidence layers"], "Evidence layers"),
    "provenance": (["Volume II methodology"], "Block ledger"),
    "folded-territory": (["Recurrence fingerprint"], "Folded ticket map"),
    "fixture-records": (["Volume I fixture records"], "Record history"),
    "fold": (["Fold at a proposed lag"], "Fold at a lag"),
    "gap-heatmap": (["Distribution matrix"], "Gap distribution matrix"),
    "data-access": (["Extended-data flow"], "Extended data"),
    "method": (["Volume I controls"], "Exact checks"),
}

RELEASE = ROOT / "tests" / "data" / "number-lens-release-views.json"

HARNESS = r"""
const fs = require("fs");
const lines = fs.readFileSync(process.argv[process.argv.length - 1], "utf8").split("\n");
const payloadLine = lines.findIndex(line => line.startsWith('{"groups":'));
const start = lines.findIndex(line => line.includes('<script>if (typeof window.chrome'));
const end = lines.findIndex(line => line.startsWith("const routes = new Map("));
if (payloadLine < 0 || start < 0 || end < 0) throw new Error("page layout changed: payload, script or route table not found");
const payloadText = lines[payloadLine];
const document = {
  body: {classList: {add() {}}},
  getElementById: id => id === "lens-data" ? {textContent: payloadText} : null,
  addEventListener() {},
};
const window = {};
const script = lines.slice(start, end + 1).join("\n").replace(/^.*?<script>/, "");
const run = new Function("document", "window", "history", "location",
  script + "\nreturn {routes: [...routes].map(([key, route]) => [key, route.group, route.view]), " +
  "catalogue: typeof catalogue === 'undefined' ? null : catalogue};");
process.stdout.write(JSON.stringify(run(document, window, {}, {hash: ""})));
"""


@unittest.skipIf(NODE is None, "Node.js is needed to run the page's routing script")
class NumberLensViews(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = subprocess.run([NODE, "-e", HARNESS, str(PAGE)], capture_output=True, text=True, encoding="utf-8",
                             timeout=120, check=True).stdout
        result = json.loads(out)
        cls.routes = {key: (group, view) for key, group, view in result["routes"]}
        cls.catalogue = result["catalogue"]
        text = PAGE.read_text(encoding="utf-8")
        lines = text.split("\n")
        payload = json.loads(next(line for line in lines if line.startswith('{"groups":')))
        cls.payload = payload
        cls.markup = text

    def test_live_views_refresh_errors_and_recovery(self):
        subprocess.run([NODE, str(ROOT / "tests/number_lens_live_test.cjs"), str(PAGE)],
                       check=True, timeout=30)

    def test_every_listed_view_is_still_a_route(self):
        listed = [line.strip() for line in VIEWS.read_text(encoding="utf-8").splitlines()
                  if line.strip() and not line.startswith("#")]
        self.assertEqual(len(listed), len(set(listed)), "a view is listed twice")
        missing = [key for key in listed if key not in self.routes]
        self.assertEqual(missing, [], "these Number Lens views disappeared")
        unlisted = sorted(set(self.routes) - set(listed))
        self.assertEqual(unlisted, [], "a new view must be added to tests/data/number-lens-views.txt")

    def test_every_route_leads_somewhere(self):
        for key, (group, view) in self.routes.items():
            with self.subTest(view=key):
                self.assertEqual(len(view), 4, "a view is never the section of a frozen volume")
                self.assertEqual(self.markup.count(f'id="native-{key}"'), 1, "no native pane for this view")

    def test_no_view_and_no_title_of_the_release_is_lost(self):
        # Alex, 17 Dec 2026: every view of the mock-up becomes a real view; none is removed or replaced.
        release = json.loads(RELEASE.read_text(encoding="utf-8"))
        self.assertGreater(len(release), 50)
        headings = {key: html.unescape(re.sub("<[^>]+>", "", text)) for key, text in
                    re.findall(r'<h2 id="title-([^"]+)">([\s\S]*?)</h2>', self.markup)}
        for key, was in release.items():
            with self.subTest(view=key):
                self.assertIn(key, self.routes, "this view of the release disappeared")
                self.assertEqual(self.routes[key][0], was["tab"], "it left its sub-tab")
                self.assertEqual(self.markup.count(f'id="native-{key}"'), 1, "its section disappeared")
                title = self.routes[key][1][1]
                self.assertEqual(headings.get(key), title, "the menu and the heading name different things")
                for old in (was["title"], was["heading"]):
                    if old and old != title:
                        olds, new = RENAMED.get(key, ([], None))
                        self.assertTrue(old in olds and new == title,
                                        f'"{old}" became "{title}" without a line in RENAMED')
        self.assertEqual(sorted(set(RENAMED) - set(release)), [], "RENAMED names a view the release never had")
        for tab in sorted({was["tab"] for was in release.values()}):
            with self.subTest(tab=tab):
                self.assertIn(f'id="tab-{tab}"', self.markup, "this sub-tab disappeared")
        self.assertIn('row("lessons"', self.markup, "the Lessons shortcut disappeared")

    def test_every_view_has_a_family_and_a_sentence(self):
        # Study of 9 Dec 2026, step 2: one registry; the "All tools" catalogue lists every view from it.
        self.assertIsNotNone(self.catalogue, "the view registry is missing")
        families = {key for key, _ in self.catalogue["families"]}
        views = self.catalogue["views"]
        for key in self.routes:
            if key in ("start", "tools"):  # the two pages that lead to the views
                continue
            with self.subTest(view=key):
                self.assertIn(key, views, "this view is missing from the All tools catalogue")
                entry = views[key]
                self.assertIn(entry[0], families, "unknown family")
                self.assertTrue(10 <= len(entry[1]) <= 200 and entry[1].endswith("."), "one plain sentence is needed")
        self.assertEqual(sorted(set(views) - set(self.routes)), [], "the registry names a view that is not a route")
        for family in families:
            with self.subTest(family=family):
                self.assertTrue(any(entry[0] == family for entry in views.values()), "a family without views")

    def test_every_question_is_a_path_through_existing_views(self):
        questions = self.catalogue["questions"]
        inquiries = self.catalogue["inquiries"]
        self.assertEqual([len(questions)] * 2, [len(inquiries), len(self.catalogue["questionIcons"])])
        for (text, keys), (why, plain, odd, still_open) in zip(questions, inquiries):
            with self.subTest(answer=text):
                self.assertEqual(len(why), len(keys), "every step says why one looks there")
                self.assertTrue(all(t.endswith((".", "?")) for t in (*why, plain, odd, still_open)))
        for text, keys in questions:
            with self.subTest(question=text):
                self.assertTrue(text.endswith("?"))
                self.assertTrue(2 <= len(keys) <= 3 and len(set(keys)) == len(keys))
                for key in keys:
                    self.assertIn(key, self.routes, "a question leads to a view that does not exist")

    def test_start_here_is_the_default_and_barcode_still_works(self):
        self.assertIn('routes.get(key) || routes.get("start")', self.markup)
        self.assertIn("barcode", self.routes)
        self.assertIn('id="native-start"', self.markup)

    def test_every_view_drawn_by_horizon_says_how_to_read_it(self):
        # Study step 4: What you see / What would be surprising / What can mislead.
        reading = self.catalogue["reading"]
        for key, (group, view) in self.routes.items():
            if key in ("start", "tools"):
                continue
            with self.subTest(view=key):
                self.assertIn(key, reading, "this view has no reading boxes")
                self.assertEqual(len(reading[key]), 3)
                for text in reading[key]:
                    self.assertTrue(20 <= len(text) <= 300 and text.endswith("."), text)
        self.assertEqual(sorted(set(reading) - set(self.routes)), [])

    def test_views_compared_with_chance_are_the_live_ones(self):
        compared = {key for key, entry in self.catalogue["views"].items() if len(entry) > 2 and entry[2]}
        self.assertEqual(compared, {"disclosure-span", "extremes-live", "gap-lengths", "jumping-champions", "residue-maps", "merit-series", "your-gaps", "fourier-spectrum", "autocorrelation", "recurrence-plot", "gap-after-gap", "three-gaps", "gap-spacing", "ulam-spirals", "ticket-map", "persistence-diagram", "spot-real", "surprise-board", "fingerprint-live", "two-orders", "delays", "matrix-live",
                                    # 17 Dec 2026: the views of the two volumes, redrawn from the gaps of the chain.
                                    "merit-tail", "cap-v2", "close-pairs", "fold", "gap-heatmap", "pattern-lab", "residue-ring", "field-test"})

    def test_both_versions_of_a_view_are_kept(self):
        for key in ("disclosure-span", "two-orders", "cap", "delays"):
            with self.subTest(view=key):
                self.assertIn(key, self.routes)
                self.assertIn(key + "-v2", self.routes)

    def test_nothing_frozen_or_made_up_is_left(self):
        self.assertEqual(sorted(self.payload), ["data", "exports", "groups"])
        self.assertEqual(sorted(self.payload["data"]), ["firstPairs"], "only the exact sieve is embedded")
        self.assertEqual(sorted(self.payload["exports"]), ["firsts-csv"])
        self.assertNotIn("<iframe", self.markup)
        for text in ("27,637", "27637", "Volume I", "Previous test chain", "ynthetic", "Not measurable",
                     "data:image/png", "data:image/jpeg", "data:image/webp", "data:image/gif"):  # icons are drawn, pictures would be frozen
            with self.subTest(text=text):
                self.assertNotIn(text, self.markup)

    def test_embedded_sieve_is_exact(self):
        pairs = self.payload["data"]["firstPairs"]
        prime = lambda n: n > 1 and all(n % d for d in range(2, int(n ** 0.5) + 1))
        self.assertGreater(len(pairs), 50)
        for pair in pairs:
            with self.subTest(gap=pair["d"]):
                self.assertEqual(pair["q"] - pair["p"], pair["d"])
                self.assertTrue(prime(pair["p"]) and prime(pair["q"]))
                self.assertFalse(any(prime(n) for n in range(pair["p"] + 1, pair["q"])))


if __name__ == "__main__":
    unittest.main()
