"""Number Lens: no view may disappear (Alex, 9 Dec 2026: enrich, never simplify).

Runs the page's own routing script (assets/number-lens.html, up to the route table) in Node with a minimal
document, then checks that:
- every view listed in tests/data/number-lens-views.txt is a route, and no route is missing from that list
  (a new view is added to the list in the same commit, so the list only grows);
- every route leads somewhere: a section of its volume that exists, or a native pane "native-<id>" in the page.
"""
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
  script + "\nreturn [...routes].map(([key, route]) => [key, route.group, route.view]);");
process.stdout.write(JSON.stringify(run(document, window, {}, {hash: ""})));
"""


@unittest.skipIf(NODE is None, "Node.js is needed to run the page's routing script")
class NumberLensViews(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = subprocess.run([NODE, "-e", HARNESS, str(PAGE)], capture_output=True, text=True, encoding="utf-8",
                             timeout=120, check=True).stdout
        cls.routes = {key: (group, view) for key, group, view in json.loads(out)}
        text = PAGE.read_text(encoding="utf-8")
        lines = text.split("\n")
        payload = json.loads(next(line for line in lines if line.startswith('{"groups":')))
        cls.volumes = payload["volumes"]
        cls.markup = text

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
                volume = view[4] if len(view) > 4 else None
                if volume:
                    section = view[5] if len(view) > 5 and view[5] else key
                    document = self.volumes[volume - 1]
                    self.assertIn(f'id="{section}"', document, f"volume {volume} has no section {section}")
                else:
                    self.assertRegex(self.markup, rf'id="native-{re.escape(key)}"', "no native pane for this view")

    def test_volume_two_demonstrations_are_reachable_beside_the_live_views(self):
        for key in ("disclosure-span", "two-orders", "cap", "delays"):
            with self.subTest(view=key):
                live, frozen = self.routes[key][1], self.routes[key + "-v2"][1]
                self.assertFalse(len(live) > 4 and live[4], "the live view reads the chain, not a volume")
                self.assertEqual(frozen[4], 2)
                self.assertEqual(self.routes[key][0], self.routes[key + "-v2"][0], "the two versions share a group")


if __name__ == "__main__":
    unittest.main()
