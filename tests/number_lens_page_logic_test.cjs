// The logic of the Number Lens page, without a browser: the scripts of the page are loaded in a bare document, the views
// are drawn from rows of published gaps, and the manipulations (window, range, detail, kept settings, lessons) are driven
// through the functions the page exposes. The rows are made up for the shape only: this test shows no number to anyone;
// the figures of the real chain are checked by number_lens_tab_test.cjs in WebView2.
"use strict";
const vm = require("vm"), fs = require("fs"), path = require("path");
const failures = [];
const check = (ok, text) => { if (!ok) failures.push(text); };
// The four scripts that draw and drive the views, taken from the page Horizon ships and known by their first words.
const shipped = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
const scripts = [...shipped.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]);
const FIRST_WORDS = {
  views: "// Views drawn from the gaps published in the blocks",
  order: "// Un seul agencement pour toutes les vues",
  hand: "// Une seule couche de manipulation pour toutes les vues",
  lessons: "// Lecons guidees",
};
const listed = fs.readFileSync(path.join(__dirname, "data", "number-lens-views.txt"), "utf8").split(/\r?\n/).map(l => l.trim()).filter(l => l && !l.startsWith("#"));

const store = new Map(), bodies = {}, svgs = {}, parts = {};
const element = (tag = "div") => new Proxy({tag, children: [], dataset: {}, style: {}, classList: {add() {}, remove() {}, toggle() {}, contains: () => false}, innerHTML: "", textContent: "", hidden: false, value: "", checked: false, options: [],
  addEventListener() {}, removeEventListener() {}, querySelector: () => null, querySelectorAll: () => [], closest: () => null, matches: () => false, appendChild() {}, before() {}, after() {}, remove() {}, setAttribute() {}, getAttribute: () => null,
  getBoundingClientRect: () => ({left: 0, top: 0, width: 980, height: 300}), focus() {}, insertAdjacentHTML() {}, append() {}, replaceChildren() {}, toggleAttribute() {}, dispatchEvent() {}, hasAttribute: () => false},
  {get: (t, k) => k in t ? t[k] : undefined, set: (t, k, v) => { t[k] = v; return true; }});
const plateOf = id => Object.assign(element("section"), {querySelector: sel => parts[id + sel] ??= Object.assign(element("div"), {querySelector: s2 => parts[id + sel + s2] ??= element("input")})});
const document = {readyState: "complete", body: element("body"), createElement: tag => tag === "canvas" ? {getContext: () => ({measureText: text => ({width: 7 * text.length})})} : element(tag), createElementNS: (n, tag) => element(tag), addEventListener() {}, getElementById: () => null, querySelectorAll: () => [], dispatchEvent() {},
  querySelector: sel => { const m = /data-chart="([^"]+)"/.exec(sel); return m ? (svgs[m[1]] ??= Object.assign(element("svg"), {dataset: {chart: m[1]}, closest: () => plateOf(m[1])})) : null; }};
const win = {addEventListener() {}, innerWidth: 1200, innerHeight: 800, location: {hash: ""}, pgnLensChannel: () => true,
  pgnLive: {status: "ready", meta: {genesis: "ab".repeat(32), range_origin: "1000000000000", ticket_width: "1000000000", range_limit: "9999999999999999", height: 200}, rows: []}};
const context = {addEventListener() {}, current: {view: ["range-atlas"]}, window: win, document, console, performance, setTimeout, clearTimeout, setInterval: () => 0, requestAnimationFrame: f => setTimeout(f, 0), location: win.location, history: {}, navigator: {},
  localStorage: {getItem: k => store.get(k) ?? null, setItem: (k, v) => store.set(k, String(v)), removeItem: k => store.delete(k)}, MutationObserver: class { observe() {} }, CustomEvent: class {}, Event: class {}, BigInt, Intl,
  fmt: new Intl.NumberFormat("en-US"), esc: s => String(s).replace(/[&<>"]/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;"}[c])), lensChannels: {}, lensHost: undefined, lensSend() {}, getComputedStyle: () => ({}), innerWidth: 1200, innerHeight: 800,
  data: {firstPairs: [{p: 3, q: 5, d: 2}, {p: 7, q: 11, d: 4}, {p: 23, q: 29, d: 6}]},
  byId: id => bodies[id] ??= Object.assign(element("div"), {querySelectorAll: sel => sel === "svg[data-chart]" ? [...bodies[id].innerHTML.matchAll(/data-chart="([^"]+)"/g)].map(m => ({dataset: {chart: m[1]}})) : []})};
context.globalThis = context; Object.assign(win, context); win.window = win;
vm.createContext(context);
// The common writing of a place comes from the page itself (Robert, 22 Dec 2026: 1.5e20, not twenty-one digits).
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  const from = html.indexOf("window.pgnPlace = "), to = html.indexOf("const payload", from);
  check(from > 0 && to > from, "the page has no common writing of a place");
  new Function("window", html.slice(from, to))(win);
  const written = [150000000000000000000n, 150438750000000000000n, 150439000000000000000n, 166131424316656451584n, 123456n].map(win.pgnPlace).join(" ");
  check(written === "1.5e20 1.5043875e20 1.50439e20 ~1.66131424316e20 123456", "places are written " + written);
  check(win.pgnNumber.format(250000000000000n) === "2.5e14" && win.pgnNumber.format(2.5e14) === "2.5e14" && win.pgnNumber.format(23312) === "23,312", "a count is not written as expected");
  check(!/\.length > 23 \?|\.length>23 \?/.test(html), "a view still writes a place in full");
}
// What the page carries with it: its files to export are named and counted by the views.
{
  const carried = shipped.split("\n").find(line => line.replace(/^<script[^>]*>/, "").startsWith('{"groups":'));
  context.publishedBlocks = new Set(); context.publishedTickets = new Set();  // the blocks and the ranges this person mined, told by Horizon
  context.exports = JSON.parse(carried.slice(carried.indexOf("{"), carried.lastIndexOf("}") + 1)).exports;
}
for (const [name, words] of Object.entries(FIRST_WORDS)) {
  const found = scripts.filter(text => text.replace('"use strict";', "").trimStart().startsWith(words));
  check(found.length === 1, `${found.length} script(s) of the page for "${name}"`);
  try { vm.runInContext(found[0] ?? "", context, {filename: name}); } catch (error) { check(false, `${name} does not load: ${error.message}`); }
}

// Every script of the page parses: a broken block silently empties the view it draws.
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  let n = 0;
  for (const m of html.matchAll(/<script>([\s\S]*?)<\/script>/g)) { n++; try { new Function(m[1]); } catch (error) { check(false, "script block " + n + " does not parse: " + error.message); } }
  check(n >= 20, "only " + n + " script blocks");
}
// The notebook and the board of verdicts: what cannot be sent or did not arrive whole is said, never passed over.
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  const at = html.indexOf('"pgn-lens-findings:"'), from = html.lastIndexOf("<script>", at) + 8, parts = {}, said = [], sent = [];
  const get = id => parts[id] ??= {dataset: {}, innerHTML: "", hidden: id !== "native-surprise-board", querySelectorAll: () => [], addEventListener(name, run) { this[name] = run; }};
  const page = {pgnNumber: win.pgnNumber, pgnNothing: win.pgnNothing, pgnClear: win.pgnClear, pgnLensChannel: () => true, addEventListener() {}};
  const shelf = {getItem: () => JSON.stringify(["short", "x".repeat(40000)].map((note, i) => ({view: "ticket-map", title: "Finding " + i, note})))};
  new Function("window", "document", "localStorage", "exportAsk", "exportStatus", "sendList", html.slice(from, html.indexOf("</script>", at)))(
    page, {getElementById: get, addEventListener() {}}, shelf, () => {}, text => said.push(text), (event, rows) => sent.push([event, rows.length]));
  page.pgnLensChannel({channel: "host", genesis: "ab".repeat(32)});
  get("notes-export").click();
  check(!sent.length && /^Finding 2, “Finding 1”, is too long.*Shorten its note/.test(said[0]), "a finding too long is not named: " + said[0] + " " + sent);
  page.pgnLensChannel({channel: "merits", source: "chain", status: "ready", stats: {run: {p: .5, worlds: 99}}});  // one verdict to correct
  page.pgnLensChannel({channel: "surprise", status: "failed", error: "a part of the list did not reach Horizon: try again"});
  check(/not corrected together/.test(get("board-banner").textContent), "verdicts that did not all arrive wait without a word: " + get("board-banner").textContent);
}
// The door to Horizon and the line of the files, as the page writes them, on a bare line and a clock moved by hand.
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  const piece = (start, end) => { const from = html.indexOf(start), to = html.indexOf(end, from); check(from > 0 && to > from, "the page has no " + start); return html.slice(from, to); };
  const bare = () => {
    const node = {children: [], dataset: {}, textContent: "", hidden: false, listeners: {}, contains: () => false, focus() {}, setAttribute() {},
      append(...more) { this.children.push(...more); for (const child of more) child.parent = this; }, remove() { this.parent.children = this.parent.children.filter(c => c !== this); }, replaceChildren(...all) { this.children = all; }, addEventListener(name, run) { this.listeners[name] = run; }};
    return Object.defineProperty(node, "firstChild", {get() { return this.children[0]; }});
  };
  const open = () => {
    const sent = [], clock = [], line = bare(), channels = {};
    const door = new Function("current", "lensHost", "byId", "document", "window", "setTimeout", "clearTimeout", "lensChannels",
      piece("const lensSend = ", "const lensChannels") + piece("let exportFrom = ", "// From the button that asked") + piece("function sendList(", "// The embedded browser opens no window") +
      "return {lensSend, exportAsk, sendList, exportList};")({view: ["residue-maps", "Residue maps"]}, {postMessage: text => sent.push(text)}, () => line, {createElement: bare, activeElement: null},
      {pgnNumber: new Intl.NumberFormat("en-US")}, (run, after) => clock.push({run, after}), at => { if (at) clock[at - 1] = null; }, channels);
    return {...door, sent, clock, line, say: packet => channels.export({channel: "export", ...packet}), lines: () => line.children.map(l => l.children[0]?.textContent), text: () => line.children.at(-1)?.children[0]?.textContent, press: (n, at = -1) => line.children.at(at).children[3].children[n].listeners.click()};
  };
  // A list has no maximum, a message to Horizon has one (32,768 characters): the list leaves in several, whole, in order and counted.
  const whole = (sent, event, count) => {
    const parts = sent.map(text => JSON.parse(text)), got = parts.flatMap(p => p.rows);
    check(sent.every(text => text.length <= 32768), "a part of a list is too large for Horizon: " + event);
    check(parts.every((p, i) => p.event === event && p.first === (i === 0) && p.last === (i === parts.length - 1)) && parts.at(-1).count === count && got.length === count, "the parts of a list are not marked, or not whole: " + event);
    return [parts[0], got];
  };
  for (const count of [1, 60000]) {
    const picked = Array.from({length: count}, (_, i) => ({height: 1 + i, request: "ab".repeat(32), lower: 150000000000000000001n + BigInt(i), gap: 1500})), page = open();
    page.exportList(picked, {key: "workbench-csv", height: 7, op: 77});
    const [head, got] = whole(page.sent, "export-selection", count);
    check(head.key === "workbench-csv" && head.height === 7, "a list does not say what it is, or up to which block it was read");
    check(page.sent.every(text => JSON.parse(text).op === 77), "a part of a list does not say which request it belongs to");
    check(got.every((r, i) => r[0] === 1 + i && r[2] === String(picked[i].lower)), "the selection of " + count + " gaps is not in its order");
  }
  // The notebook and the verdicts of a long session leave the same way.
  for (const [event, rows] of [["export-findings", Array.from({length: 300}, (_, i) => ({view: "ticket-map", title: "Finding " + i, note: "\n\"".repeat(1000)}))],
    ["surprise", Array.from({length: 900}, (_, i) => ({key: "extremes|chain||" + i, label: "Extremes per range · current chain · " + i, p: 0.01}))]]) {
    const page = open();
    page.sendList(event, rows);
    whole(page.sent, event, rows.length);
    check(html.includes('sendList("' + event + '"') && !html.includes('send("' + event + '"'), event + " leaves in one message");
  }
  // A message past the maximum is said and does not count as sent.
  let page = open();
  check(page.lensSend("any", {text: "x".repeat(40000)}) === false && !page.sent.length && /^“Residue maps” asked .* 40,0\d\d characters, and 32,768 fit.*try again/.test(page.text()), "a message too long is lost in silence, or not explained: " + page.text());
  // The notebook says how many findings were saved.
  page = open();
  page.say({key: "findings", status: "saved", file: "f.json", folder: "C:\\Files", rows: 12, saved: 0});
  check(/^Saved 12 findings in f\.json/.test(page.text()), "the notebook does not say what it saved: " + page.text());
  // An export that Horizon does not answer ends, and one that it answers does not.
  page = open();
  page.exportAsk(bare());
  check(page.clock.at(-1)?.after === 15000, "an export without an answer waits for ever");
  page.clock.at(-1)?.run();
  check(/has not answered yet/.test(page.text()) && !/no file/i.test(page.text()), "an export without an answer is not said, or the page claims what it cannot know");
  page = open();
  page.say({key: "published-csv", op: page.exportAsk(bare()), status: "naming"});
  check(page.clock.every(t => t === null) && /^Choose where/.test(page.text()), "the dialog is open and the line still waits for Horizon");
  // Two files saved one after the other: the keys of the line open its own.
  for (const saved of [0, 1]) page.say({key: "published-csv", status: "saved", file: saved + ".csv", folder: "C:\\Files", rows: 1, saved});
  page.press(0); page.press(1);
  check(page.sent.slice(-2).join() === '{"event":"export-open","saved":1,"op":0},{"event":"export-folder","saved":1,"op":0}', "Open file opens another file: " + page.sent.slice(-2));
  // A file being written never speaks for the one asked after it, in whatever order Horizon answers.
  page = open();
  const a = page.exportAsk(bare());
  page.say({key: "published-csv", op: a, status: "writing", file: "a.csv", done: 1, total: 9});
  const b = page.exportAsk(bare());
  page.say({key: "disclosures-csv", op: b, status: "naming"});
  page.say({key: "published-csv", op: a, status: "writing", file: "a.csv", done: 5, total: 9});
  check(page.lines().join("|") === "Writing a.csv|Choose where to save the file…", "the progress of a file takes the place of another one: " + page.lines().join("|"));
  page.press(0, 0);
  check(page.sent.at(-1) === JSON.stringify({event: "export-cancel", op: a}), "Cancel does not say which file: " + page.sent.at(-1));
  page.say({key: "published-csv", op: a, status: "saved", file: "a.csv", folder: "C:\\Files", rows: 9, saved: 0});
  page.say({key: "disclosures-csv", op: b, status: "writing", file: "b.csv"});
  check(/^Saved 9 gaps in a\.csv/.test(page.lines()[0]) && page.lines()[1] === "Writing b.csv", "the end of a file takes the place of another one: " + page.lines().join("|"));
  // A new request takes the place of what is over, not of what is being written; a double click leaves one line.
  const c = page.exportAsk(bare()), d = page.exportAsk(bare());
  page.say({key: "firsts-csv", op: c, status: "joined"}); page.say({key: "firsts-csv", op: d, status: "naming"});
  check(page.lines().join("|") === "Writing b.csv|Choose where to save the file…", "lines pile up, or a file being written loses its own: " + page.lines().join("|"));
  page.say({key: "firsts-csv", op: d, status: "cancelled"}); page.say({key: "disclosures-csv", op: b, status: "cancelled"});
  page.clock.filter(Boolean).forEach(t => t.run());
  check(page.line.hidden && !page.lines().length, "a line that is over stays: " + page.lines().join("|"));

  // Disclosure delays: a small question, however long the chain. The matrix of the same reports is drawn too.
  const sent = [], box = {dataset: {view: "delays"}, closest: () => null}, wide = {addEventListener() {}, chrome: {webview: {}}};
  const live = wide.pgnLive = {status: "ready", generation: 4, meta: {height: 60000, waiting: 0}, origin: 0n, end: 200000n, rows: Array.from({length: 200000}, (_, i) => ({a: BigInt(i), b: BigInt(i + 1), registered: 1 + Math.floor(i / 4), settled: 3 + Math.floor(i / 4) + i % 5}))};
  Object.assign(wide, {pgnNumber: new Intl.NumberFormat("en-US"), pgnPlace: String, pgnMost: win.pgnMost, pgnLeast: win.pgnLeast, pgnBetween: win.pgnBetween, pgnLasting: win.pgnLasting, pgnDrawing: win.pgnDrawing, pgnClear: win.pgnClear, pgnNothing: win.pgnNothing, pgnStale: win.pgnStale, pgnStrips: win.pgnStrips});
  const from = html.lastIndexOf("<script>", html.indexOf("function delays()")) + 8;
  new Function("window", "document", "byId", "fmt", "lensSend", html.slice(from, html.indexOf("</script>", from)))(wide, {querySelectorAll: () => [box]}, () => bare(), wide.pgnNumber,
    (event, extra) => { sent.push(JSON.stringify({event, ...extra})); return true; });
  wide.pgnLiveViews(); wide.pgnLiveViews();
  check(sent.length === 1 && sent[0].length < 100 && sent[0].includes('"generation":4'), "the delays ask Horizon with " + sent.map(s => s.length) + " characters");
  check(/200,000/.test(box.innerHTML) && /Comparing with chance/.test(box.innerHTML), "the delays of a long chain are not drawn: " + String(box.innerHTML).slice(0, 200));
  live.delayNull = {key: JSON.parse(sent[0] || "{}").key, blocks: 3, drift: {}, clustering: {}};
  wide.pgnLiveViews();
  check(/Only 3 registration blocks so far; 8 are needed/.test(box.innerHTML), "a chain too short waits for a comparison that will not come");
  live.delayNull.blocks = 60;
  wide.pgnLiveViews();
  check(!/8 are needed/.test(box.innerHTML) && /average delay is the same/.test(box.innerHTML), "sixty blocks are said to be too few");
  box.dataset.view = "matrix";
  wide.pgnLiveViews();
  check(/Bands × block spans/.test(box.innerHTML), "the matrix of a long chain is not drawn: " + String(box.innerHTML).slice(0, 200));
}
// Rows of published gaps: [height, kind, request, lower prime, gap]; three of them Gold.
const rows = []; let seed = 7;
const random = () => (seed = seed * 48271 % 2147483647) / 2147483647;
for (let i = 0; i < 400; i++) rows.push([100 + i % 30, i < 3 ? "gold" : "near", "ab".repeat(32), String(1000000000000n + BigInt(Math.floor(random() * 60e9)) | 1n), 600 + Math.floor(random() * 800)]);
win.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: 1, page: 0, pages: 1, rows, meta: {}});

(async () => {
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // Every view of the common script is drawn without an error.
  const mistakes = []; let drawnViews = 0;
  for (const id of listed) {
    context.current = {view: [id]}; bodies[id + "-body"] = undefined;
    try { win.pgnScienceShow(id); } catch (error) { mistakes.push(`${id}: ${error.message}`); continue; }
    const m = /could not be drawn: ([^<]*)/.exec(bodies[id + "-body"]?.innerHTML || "");
    if (m) mistakes.push(`${id}: ${m[1]}`); else if (bodies[id + "-body"]?.innerHTML) drawnViews++;
  }
  check(!mistakes.length, "views that fail to draw: " + mistakes.join(" | "));

  // Closest large gaps (Robert, 22 Dec 2026): the first pair is the closest one of a direct count, and a minimum length is obeyed.
  {
    const W = 1000000000n, at = r => BigInt(r[3]), by = new Map(); let best = Infinity, pairs = 0;
    for (const r of rows.filter(r => r[4] >= 900)) { const t = String((at(r) - 1000000000000n) / W); by.set(t, [...(by.get(t) || []), r]); }
    for (const list of by.values()) { list.sort((a, b) => at(a) < at(b) ? -1 : 1); for (let i = 1; i < list.length; i++) { pairs++; best = Math.min(best, Number(at(list[i]) - at(list[i - 1])) - list[i - 1][4]); } }
    bodies["pairs-min"] = Object.assign(element("input"), {value: "900"}); context.current = {view: ["close-pairs"]}; win.pgnScienceShow("close-pairs");
    const drawn = bodies["close-pairs-body"].innerHTML, n = v => new Intl.NumberFormat("en-US").format(v);
    check(drawn.includes("The two closest gaps lie " + (best >= 1e6 ? "" : n(best)) ) && drawn.includes("<strong>" + n(pairs) + "</strong><span>Pairs of neighbours in the same range"), "the closest pair is not the one a direct count finds");
    bodies["pairs-min"] = undefined;
  }

  // Gaps found for each size, in the four views Robert asked for (29 Dec 2026): how many tickets are counted out of how many exist,
  // and partial data never passes for the whole.
  {
    const packet = {channel: "gap-counts", status: "ready", schema: "PGN_NUMBER_LENS_GAP_COUNTS_V1", key: "", tickets: 5744, from: 0, to: 0, audited: 5744, counted: 1334, corpus: 1330, own: 4, partial: 1, unusable: 0, lists: 1334, gaps: 12, sizes: [[980, 9], [982, 2], [1500, 1]]};
    const box = {dataset: {}, remove() { box.innerHTML = ""; }}, seek = document.getElementById;
    document.getElementById = id => id === "native-gap-counts" ? {querySelector: () => box} : seek(id);
    const draw = () => { context.current = {view: ["gap-counts"]}; bodies["gap-counts-body"] = undefined; box.innerHTML = ""; win.pgnScienceShow("gap-counts"); const body = bodies["gap-counts-body"].innerHTML; return [/class="vb-head"[^>]*>([^<]*)</.exec(box.innerHTML)?.[1] || "", body]; };
    const shown = p => { const taken = win.pgnLensChannel(p); return [...draw(), taken]; }, choose = values => { for (const [id, v] of Object.entries(values)) bodies[id] = Object.assign(element("input"), {value: String(v)}); };
    check(/Reading the complete lists of the audited tickets: 300 of 5,744…/.test(shown({channel: "gap-counts", status: "reading", read: 300, total: 5744})[1]), "gap-counts: the count under way is not said");
    let [head, view] = shown(packet);
    check(head === "12 gaps found in 1,334 of 5,744 audited tickets", "gap-counts: a partial count reads " + head);
    check(!/\ball\b|whole|network/i.test(head) && /<td>1,500<\/td><td>[^<]*<\/td><td>1<\/td>/.test(view) && /found 9 times/.test(view), "gap-counts: the table or the figures are wrong");
    const bars = (svgs["gap-counts-project-log"]?.innerHTML.match(/fill="#(69efc5|7fb8ff)"/g) || []).length;
    check(bars === 3, "gap-counts: " + bars + " bars for 3 sizes");
    for (const bad of [{...packet, sizes: null}, {...packet, sizes: [[980, 0]]}, {...packet, sizes: [["x", 1]]}]) check(shown(bad)[2] === false && draw()[0] === head, "gap-counts: a damaged answer takes the place of the figures");
    check(shown({...packet, counted: 5744})[0] === "12 gaps found in all 5,744 audited tickets", "gap-counts: a complete count does not say so");
    // No list here: the gaps of the blocks are drawn, and named for what they are.
    const nothing = {counted: 0, corpus: 0, own: 0, lists: 0, gaps: 0, sizes: []};
    [head, view] = shown({...packet, ...nothing});
    check(head === "0 of 5,744 audited tickets counted: only 400 published gaps are shown" && /Published gaps for each size/.test(view) && /This computer cannot read what this view needs/.test(view), "gap-counts: published gaps pass for a full count: " + head);
    check(shown({channel: "gap-counts", status: "unavailable", error: "no answer"})[0] === "The audited tickets are not counted: only 400 published gaps are shown", "gap-counts: a failed count hides the published gaps");

    // The other views: asked from Horizon, and an answer made for another view is never drawn as this one.
    const one = {...packet, tickets: 1, from: 1064, to: 1064, audited: 1, counted: 1, corpus: 0, own: 1, partial: 0};
    choose({"counts-view": "ticket", "counts-ticket": 1064});
    check(/Counting…/.test(shown(packet)[1]), "gap-counts: the whole project is shown as one ticket");
    check(shown({...one, key: "ticket|1064|0"})[0] === "12 gaps found in ticket 1,064 (1 of 1 ticket counted)", "gap-counts: one ticket reads " + draw()[0]);
    check(/The complete list of ticket 1,064 is not on this computer, 0 of 1 ticket counted\. This computer cannot read what this view needs/.test(shown({...one, ...nothing, key: "ticket|1064|0"})[1]), "gap-counts: a ticket without its list is not said");
    check(/Ticket 1,064 is not audited yet/.test(shown({...one, ...nothing, audited: 0, key: "ticket|1064|0"})[1]), "gap-counts: a ticket not audited is not said");
    // Small counts: the lines of the logarithmic scale never bear the same number twice.
    shown({...one, gaps: 4, sizes: [[980, 2], [982, 1], [990, 1]], key: "ticket|1064|0"});
    const lines = [...(svgs["gap-counts-ticket-log"]?.innerHTML || "").matchAll(/text-anchor="end">([\d,]+)<\/text>/g)].map(m => m[1]);
    check(lines.length > 1 && new Set(lines).size === lines.length, "gap-counts: the vertical scale reads " + lines);
    choose({"counts-view": "own"});
    check(shown({...packet, tickets: 2430, audited: 2427, counted: 900, key: "own|0|0"})[0] === "12 gaps found in 900 of your 2,427 audited tickets", "gap-counts: the own tickets read " + draw()[0]);
    check(shown({...packet, tickets: 7, audited: 7, counted: 7, key: "own|0|0"})[0] === "12 gaps found in all 7 of your audited tickets", "gap-counts: all the own tickets read " + draw()[0]);
    check(/does not know your mining address yet/.test(shown({channel: "gap-counts", status: "unavailable", key: "own|0|0", unknown_owner: true})[1]), "gap-counts: an unknown miner is not said");
    choose({"counts-view": "range", "counts-from": 8001, "counts-to": 12000});
    const range = {...packet, tickets: 4000, from: 8001, to: 12000, audited: 4000, counted: 25, key: "range|8001|12000"};
    [head, view] = shown(range);
    check(head === "12 gaps found in 25 of 4,000 tickets, 8,001 to 12,000" && !/not completed/.test(view), "gap-counts: a range reads " + head);
    check(shown({...range, counted: 4000})[0] === "12 gaps found in all 4,000 tickets, 8,001 to 12,000", "gap-counts: a whole range reads " + draw()[0]);
    [head, view] = shown({...range, audited: 3990, counted: 3990});
    check(head === "12 gaps found in 3,990 of 4,000 tickets, 8,001 to 12,000" && /This range is not completed: 3,990 of its 4,000 tickets are audited/.test(view), "gap-counts: a range not completed passes for a completed one: " + head);
    choose({"counts-from": 9, "counts-to": 4});
    check(/The first ticket comes after the last one/.test(draw()[1]), "gap-counts: a range upside down is not said");
    for (const id of ["counts-view", "counts-ticket", "counts-from", "counts-to"]) bodies[id] = undefined;
    document.getElementById = seek; shown({...packet, ...nothing});
  }

  // The common chart: window bar, chance model, exact window, kept window, detail, reset.
  context.current = {view: ["range-atlas"]}; win.pgnScienceShow("range-atlas");
  const html = bodies["range-atlas-body"].innerHTML, S = win.pgnScience.store.chain;
  check(/data-range="range-atlas"/.test(html) && /name="x0"/.test(html) && /name="y1"/.test(html), "range-atlas: no window bar");
  check(/data-chance="range-atlas"/.test(html), "range-atlas: no chance model to compare with");
  const drawn = svgs["range-atlas"]?.innerHTML || "";
  check(/class="cross"/.test(drawn) && /fill="#ff8fc7" fill-opacity="\.14"/.test(drawn), "range-atlas: no cursor lines or no chance band");
  const best = S.gaps.reduce((b, g) => !b || g.merit > b.merit ? g : b, null), first = win.pgnLensChart.window("range-atlas");
  check(first && !first.zoomed, "range-atlas: not whole at the start");
  win.pgnLensChart.show("range-atlas", [best.ticket - 5, best.ticket + 5], first.full.y);
  const zoomed = win.pgnLensChart.window("range-atlas");
  check(zoomed.zoomed && zoomed.x[1] - zoomed.x[0] <= 10.0001 && zoomed.x[0] >= first.full.x[0], `range-atlas: window ${zoomed.x}`);
  await sleep(400);
  const kept = [...store.keys()].find(k => k.endsWith("zoom:range-atlas"));
  check(kept && k_ok(kept), "range-atlas: the window is not kept");
  function k_ok(k) { const v = JSON.parse(store.get(k)); return v.x[1] - v.x[0] <= 10.0001; }
  win.pgnLensPin = {lower: best.lower, gap: best.gap, merit: best.merit}; win.pgnScienceShow("range-atlas");
  const detail = (parts["range-atlas.detail"]?.innerHTML || "").replace(/<[^>]+>/g, " ").replace(/\s+/g, " ");
  check(/Rank by merit #1 of 400/.test(detail) && detail.includes(best.lower) && detail.includes(String(best.q)), "range-atlas: the detail of the pinned gap is not complete: " + detail.slice(0, 160));
  win.pgnLensChart.reset("range-atlas");
  check(!win.pgnLensChart.window("range-atlas").zoomed, "range-atlas: reset does not show the whole range");
  await sleep(400);
  check(![...store.keys()].some(k => k.endsWith("zoom:range-atlas") && store.get(k) !== "null"), "range-atlas: reset leaves a kept window");

  // Records: a floor of merit, a stretch of blocks and a stretch of tickets narrow the table; emptied, every gap is back.
  check(/id="records-merit"/.test(fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8")), "exact-records: no merit floor in the page");
  const records = (settings = {}) => {
    for (const id of ["records-merit", "records-block-a", "records-block-b", "records-ticket-a", "records-ticket-b"]) bodies[id] = {value: settings[id] ?? ""};
    context.current = {view: ["exact-records"]}; bodies["exact-records-body"] = undefined; win.pgnScienceShow("exact-records");
    return /· ([\d,]+) gaps?\b/.exec(bodies["exact-records-body"].innerHTML)?.[1];
  };
  check(records() === "400", "exact-records: " + records() + " gaps with no range");
  check(records({"records-merit": String(best.merit - 1e-9)}) === "1", "exact-records: a floor of merit does not leave the best gap alone");
  const inBlocks = S.gaps.filter(g => g.height >= 110 && g.height <= 114).length, inTickets = S.gaps.filter(g => g.ticket >= 10 && g.ticket <= 20).length;
  check(records({"records-block-a": "110", "records-block-b": "114"}) === String(inBlocks), "exact-records: a stretch of blocks gives " + records({"records-block-a": "110", "records-block-b": "114"}) + " instead of " + inBlocks);
  check(records({"records-ticket-a": "10", "records-ticket-b": "20"}) === String(inTickets), "exact-records: a stretch of tickets gives the wrong count");
  check(records() === "400", "exact-records: the table does not come back");
  // A block also publishes near misses of other miners: only its Gold is its miner's. The gaps of a range are all theirs.
  {
    const near = win.pgnScience.store.chain.gaps.find(g => !g.gold && g.ticket), mineRows = () => (bodies["exact-records-body"].innerHTML.match(/mine-row/g) || []).length;
    const inBlock = win.pgnScience.store.chain.gaps.filter(g => g.height === near.height), inRange = win.pgnScience.store.chain.gaps.filter(g => g.ticket === near.ticket);
    context.publishedBlocks = new Set([near.height]);
    records({"records-block-a": String(near.height), "records-block-b": String(near.height)});
    check(mineRows() === inBlock.filter(g => g.gold).length, "exact-records: " + mineRows() + " gaps of a block are said to be its miner's, out of " + inBlock.length);
    context.publishedBlocks = new Set(); context.publishedTickets = new Set([near.ticket]);
    records({"records-ticket-a": String(near.ticket), "records-ticket-b": String(near.ticket)});
    check(mineRows() === inRange.length, "exact-records: " + mineRows() + " of the " + inRange.length + " gaps of a range are said to be its miner's");
    context.publishedTickets = new Set();
  }

  // Lessons: every step is computable and the first one checks its answer.
  const lessons = win.pgnLessons.check();
  check(lessons.length >= 8, `only ${lessons.length} lessons`);
  for (const lesson of lessons) for (const step of lesson.steps) check(!step.error, `lesson ${lesson.id} step ${step.k}: ${step.error}`);
  win.pgnLessons.start("dot-to-gap");
  win.pgnLessons.answerNow("0.5");
  check(!win.pgnLessons.state().answered, "lesson: a wrong answer is accepted");
  win.pgnLessons.answerNow(best.merit.toFixed(2));
  check(win.pgnLessons.state().answered, "lesson: the right answer is refused");

  // A long chain: 130,000 tickets, each in its block. A list handed over as the arguments of a call stops the browser past
  // some 100,000 values (Alex, 24 Dec 2026: the matrix and the delays), so every view is drawn from the page itself.
  {
    const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8"), N = 130000, W = 1000000000n, O = 1000000000000n;
    const block = mark => { const at = html.indexOf(mark), from = html.lastIndexOf("<script>", at) + 8; check(at > 0, "the page has no " + mark); return html.slice(from, html.indexOf("</script>", at)); };
    const start = i => O + BigInt(i) * W, hash = i => i.toString(16).padStart(64, "0");
    Object.assign(context.pgnLive || win.pgnLive, {status: "ready", generation: 1, end: start(N), origin: O, unit: W, cells: BigInt(N), covered: BigInt(N) * W,
      meta: {genesis: "ab".repeat(32), range_origin: String(O), ticket_width: String(W), range_limit: "9999999999999999", height: N, waiting: 0, disclosed: N},
      rows: Array.from({length: N}, (_, i) => ({a: start(i), b: start(i + 1), registered: i + 1, settled: Math.min(N, i + 2 + i % 3), audits: ["passed", "passed"], passed: true, ticket: String(i + 1), request: hash(i), root: hash(i), owner: ""}))});
    const S = win.pgnScience.store.chain;
    context.publishedBlocks = new Set(); context.publishedTickets = new Set();  // the Golds and the ranges of the person, told by the page beside these views
    context.exports = {"firsts-csv": ["firsts.csv", "text/csv", "Gap\n2\n"]};
    vm.runInContext(block('const C = {mine:'), context, {filename: "number-lens.html"});
    check(win.pgnScience.store.chain !== S, "the views of the page itself did not load");
    win.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: 1, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: N},
      rows: Array.from({length: N}, (_, i) => [i + 1, i % 5 ? "near" : "gold", hash(i), String(start(i) + BigInt(1 + 2 * (i * 7919 % 400000000))), 600 + 2 * (i * 31 % 400)])});
    let long = 0;
    // The tickets are joined to their gaps once per reading, and no view changes their order.
    const joined = win.pgnScience.ticketRows(), places = joined.map(r => r.t).join();
    // A screen has some thousand columns of pixels: no picture holds one shape per ticket, and no list one line per ticket.
    const marks = text => (String(text || "").match(/<(rect|circle|path|option)\b/g) || []).length;
    for (const id of listed) {
      for (const name of Object.keys(svgs)) delete svgs[name];
      bodies["micro-ticket"] = undefined;
      context.current = {view: [id]}; bodies[id + "-body"] = undefined;
      const began = performance.now();
      try { win.pgnScienceShow(id); } catch (error) { check(false, `${id} with a long chain: ${error.message}`); continue; }
      const drawnHere = bodies[id + "-body"]?.innerHTML || "", wrong = /could not be drawn: ([^<]*)/.exec(drawnHere);
      check(!wrong, `${id} with a long chain: ${wrong?.[1]}`);
      if (drawnHere && !wrong) long++;
      const most = Math.max(marks(drawnHere), marks(bodies["micro-ticket"]?.innerHTML), ...Object.values(svgs).map(svg => marks(svg?.innerHTML)));
      check(most <= 12000, `${id} with a long chain: ${most} shapes or lines in one picture`);
      if (process.env.PGN_LENS_TIMES) console.log(id, Math.round(performance.now() - began), "ms", drawnHere.length);
    }
    // Any ticket of a long chain is reached by its number; one without a gap is said, and the last one stays.
    const reach = number => { context.current = {view: ["ticket-microscope"]}; (bodies["micro-number"] ??= element()).value = number; win.pgnScienceShow("ticket-microscope"); return bodies["ticket-microscope-body"].innerHTML; };
    check(reach("129000").includes("Ticket 129,000 ·") && bodies["micro-ticket"].innerHTML.includes('value="129000"') && !bodies["micro-number"].value, "a ticket is not reached by its number");
    check(/Ticket 999,999 has no published gap\. Ticket 129,000 stays/.test(reach("999999")), "an unknown ticket is not said, or loses the one on screen");
    check(win.pgnScience.ticketRows() === joined && joined.length === N, "the list of tickets is built again without a new reading");
    check(joined.map(r => r.t).join() === places, "a view changes the order of the tickets for the others");
    // Exact checks finds the report of every gap in one walk: none is missing, then exactly the two taken away.
    const checked = () => { context.current = {view: ["method"]}; win.pgnScienceShow("method"); return /([\d,]+ gaps?) comes? from a ticket whose report is not revealed yet: ([^.]*)/.exec(bodies["method-body"].innerHTML)?.slice(1).join(" · "); };
    const all = win.pgnLive.rows;
    check(checked() === undefined, "a gap is said to have no report: " + checked());
    win.pgnLive.rows = all.filter((r, i) => i !== 6 && i !== N - 1);
    check(checked() === "2 gaps · ticket 7, ticket " + win.pgnNumber.format(N), "the gaps without a report are not found: " + checked());
    check(win.pgnScience.ticketRows().length === N - 2, "the list of tickets does not follow a new reading");
    win.pgnLive.rows = all;
    // Every report of this computer, in the view of the ceiling.
    win.pgnLensChannel({channel: "declared", status: "ready", rows: Array.from({length: N}, (_, i) => [hash(i), String(start(i)), "", String(90 + i % 60), Math.min(100, 90 + i % 60)])});
    context.current = {view: ["cap"]};
    try { win.pgnScienceShow("cap"); } catch (error) { check(false, "cap with 130,000 reports: " + error.message); }
    check(/<svg/.test(bodies["cap-body"].innerHTML), "the ceiling is not drawn with 130,000 reports: " + bodies["cap-body"].innerHTML.slice(0, 120));
    // The pointer over a long chain: the point found is the one a direct count finds, no point is read again while the window
    // stays the same, and one place is worked out per picture however often the pointer moves.
    {
      const at = html.indexOf("const REACH = 14"), cut = html.slice(at, html.indexOf("let last = null;", at)), follow = html.slice(html.indexOf("let last = null;", at), html.indexOf("function follow(ev)", at));
      check(at > 0 && follow.length > 50, "the page has no index of its points");
      let read = 0;
      const pts = Array.from({length: N}, (_, i) => { const x = i * 7919 % N, y = i * 31 % 400; return {get x() { read++; return x; }, get y() { return y; }}; });
      const o = {w: 980, h: 390, pts}, d = {x: [0, N], y: [0, 400]}, span = f => Object.assign(f, {from: 60, to: 960, lo: d.x[0], hi: d.x[1]}), X = v => 60 + (v - d.x[0]) / (d.x[1] - d.x[0]) * 900, Y = v => 350 - (v - d.y[0]) / (d.y[1] - d.y[0]) * 330;
      const near = new Function("frame", "locate", cut + "return nearest;")(() => ({o, d, X: span(X), Y}), (svg, ev) => ev);
      const direct = (x, y) => { let found = null, far = 14 ** 2; for (const p of pts) { const e = (X(p.x) - x) ** 2 + (Y(p.y) - y) ** 2; if (e < far) { far = e; found = p; } } return found; };
      const same = () => { for (let i = 0; i < 40; i++) { const x = i * 97 % 980, y = i * 53 % 390; if (near({dataset: {}}, [x, y]) !== direct(x, y)) return false; } return true; };
      check(same(), "the point under the pointer is not the closest one");
      read = 0; near({dataset: {}}, [500, 200]);
      check(read === 0, "a move of the pointer reads " + read + " points again");
      d.x = [1000, 1300];
      check(same(), "after a zoom, the point under the pointer is not the closest one");
      // A window of 2 % of the chain reads some 2 % of it, in the same order, whatever the order of the points.
      const {within} = new Function("frame", "locate", cut + "return {within};")(() => ({}), () => []), exact = () => pts.filter(p => p.x >= d.x[0] && p.x <= d.x[1]);
      d.x = [0, N]; within(pts, span(X)); d.x = [50000, 50000 + N / 50]; within(pts, span(X)); read = 0;
      const seen = within(pts, span(X)), asked = read;
      check(asked === 0 && seen.length < N / 40, "a small window walks through the whole chain: " + asked + " reads, " + seen.length + " points");
      const kept = seen.filter(p => p.x >= d.x[0] && p.x <= d.x[1]), all = exact();
      check(kept.length === all.length && kept.every((p, i) => p === all[i]), "a window loses points, or changes their order");
      // The pointer looks around itself only: a zoomed window does not lay out its neighbours.
      const {squares} = new Function("frame", "locate", cut + "return {squares};")(() => ({}), () => []), around = {w: 980, h: 390, pts};
      squares({o: around, d, X: span(X), Y}); d.x = [50000, 50000 + N / 50 + 1];
      const laid = squares({o: around, d, X: span(X), Y}).pts.length;
      check(laid < all.length * 1.1, "the pointer lays out " + laid + " points for " + all.length + " in the window");
      // Two lines of one ticket whose ends are far out of a tight window stay two lines.
      const line = html.indexOf("const posts = "), posts = new Function("within", html.slice(line, html.indexOf("const circles = ", line)) + "return posts;")(list => list);
      const drawn = posts([{x: 100, from: 0, to: 20010}, {x: 100, from: .1, to: 10}], Object.assign(v => v, {from: 60, to: 960}), Object.assign(v => v, {from: 0, to: 400}));
      check(line > 0 && drawn.split("M").length === 3, "two lines are taken for one: " + drawn);
      // The gaps may be read further than the reports: the chain is then at the block of the gaps.
      const top = html.indexOf("function band() {"), says = {}, held = (chain, height) => { new Function("store", "live", "best", "byId", "n0", "f2", "plural", html.slice(top, html.indexOf("function startGap() {", top)) + "band();")(
        {chain, own: {status: "loading"}}, {status: "ready", meta: {height, genesis: "a"}, rows: []}, () => null, id => says[id] ??= {}, String, String, String); return says["band-block"].textContent; };
      const read450 = {status: "ready", gaps: [], byTicket: new Map(), meta: {height: 450, genesis: "a"}};
      check(held(read450, 401) === "450" && held(read450, 460) === "460" && held({...read450, status: "loading"}, 401) === "401" && held({...read450, meta: {height: 450, genesis: "b"}}, 401) === "401", "the block of the chain is behind the gaps shown: " + says["band-block"].textContent);
      const frames = [], heard = {}, done = [];
      new Function("document", "requestAnimationFrame", "follow", follow)({addEventListener: (name, run) => { heard[name] = run; }}, run => frames.push(run), ev => done.push(ev));
      for (let i = 1; i < 50; i++) heard.pointermove(i);
      check(frames.length === 1 && !done.length, "every move of the pointer is worked out");
      heard.pointerup(); frames[0]();
      check(done.join() === "49", "the last place of the pointer is lost, or worked out twice: " + done);
    }
    // Two readings with as many tickets, not the same ones: the list of the microscope follows.
    const three = (generation, tickets) => { win.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: N},
      rows: tickets.map(t => [t, "gold", hash(t), String(start(t - 1) + 1n), 900])}); context.current = {view: ["ticket-microscope"]}; win.pgnScienceShow("ticket-microscope"); return (bodies["micro-ticket"].innerHTML.match(/value="\d+"/g) || []).join(); };
    const before = three(2, [1, 2, 3]), after = three(3, [1, 2, 5]);
    check(before.includes('"3"') && after.includes('"5"') && !after.includes('"3"'), "the microscope keeps the tickets of the reading before: " + before + " then " + after);
    // The two views Horizon feeds with one point per ticket.
    for (const [mark, show, view] of [["window.pgnMeritsData = ", "pgnMeritsShow", "merits-body"], ["window.pgnScaleLiveShow = ", "pgnScaleLiveShow", "scale-live-body"]]) {
      const parts = {}, page = {addEventListener() {}, pgnNumber: win.pgnNumber, pgnPlace: win.pgnPlace, pgnMost: win.pgnMost, pgnLeast: win.pgnLeast, pgnBetween: win.pgnBetween, pgnLasting: win.pgnLasting, pgnDrawing: win.pgnDrawing, pgnClear: win.pgnClear, pgnNothing: win.pgnNothing, pgnStale: win.pgnStale, pgnStrips: win.pgnStrips, pgnLensChannel: () => true, pgnLensRole: "full_node"};
      const get = id => parts[id] ??= Object.assign(element(), {value: /source/.test(id) ? "chain" : ""});
      new Function("window", "document", "console", block(mark))(page, {getElementById: get, addEventListener() {}, createElement: element}, {error: e => check(false, view + " with a long chain: " + e)});
      try {
        for (const source of ["chain", "mine"]) page.pgnLensChannel({channel: "merits", schema: "PGN_NUMBER_LENS_MERITS_V1", source, status: "too_few", tickets: N, mean: [], points: Array.from({length: N}, (_, i) => [i + 1, 20 + i % 90 / 10]),
          gaps: Array.from({length: N}, (_, i) => 900 + 2 * (i % 90)), lowers: Array.from({length: N}, (_, i) => String(start(i) + 1n))});
        page[show]();
      } catch (error) { check(false, view + " with a long chain: " + error.message); }
      check(/<svg/.test(parts[view]?.innerHTML), view + " is not drawn with a long chain");
    }
    check(!/\(\.\.\.live\.rows/.test(html), "the reports are handed over one by one as arguments");
    check(long >= drawnViews, `only ${long} views are drawn with a long chain`);
  }

  if (failures.length) { console.error(`FAIL number lens page logic: ${failures.length} problems\n- ` + failures.join("\n- ")); process.exit(1); }
  console.log(`PASS number lens page logic: ${drawnViews} views of the common script drawn, chart window and detail, ${lessons.length} lessons`);
  process.exit(0);
})().catch(error => { console.error("FAIL number lens page logic:", error.stack); process.exit(1); });
