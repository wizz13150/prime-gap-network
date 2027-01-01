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
  context.goldTargets = new Map(); context.publishedBlocks = new Set(); context.publishedTickets = new Set();  // the blocks and the ranges this person mined, told by Horizon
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

  // Closest large gaps (Robert, 22 Dec 2026 and 1 Jan 2027): the page asks for an even length of 1,000 or more, draws only the pairs out
  // of the norm with both primes of each, and says how many random places would give.
  {
    const sent = [], keptSend = context.lensSend, keptTimer = context.setTimeout; Object.assign(context, {lensSend: (event, more) => sent.push([event, more]), setTimeout: f => { f(); return 0; }});
    const body = () => bodies["close-pairs-body"].innerHTML, show = () => { context.current = {view: ["close-pairs"]}; win.pgnScienceShow("close-pairs"); };
    bodies["pairs-min"] = Object.assign(element("input"), {value: "1011"}); show();
    const ask = sent.filter(x => x[0] === "close-gaps").at(-1)?.[1];
    check(ask?.least === 1012 && ask.source === "chain", "close pairs: an odd length is asked as " + JSON.stringify(ask));
    check(/Reading the exact place/.test(body()), "close pairs: the reading is not said");
    const side = (beyond, rows) => ({beyond, rows}), none = side([0, 0, 0], []);
    const packet = {channel: "close-gaps", status: "ready", key: ask?.key, source: "chain", least: 1012, tickets: 40, gaps: 9000, numbers: 1e16, sizes: [1012, 6000, 1020, 3000],
      all: {pairs: 8960, median: 7e11, close: side([14, 2, 1], [["148000000000000000001", 1012, "148000000000000009013", 1020, "8000", 7.2e-9, 5.67], ["149000000000000000003", 1020, "149000000000030001023", 1012, "30000000", 2.7e-5, 4.04]]), far: none},
      same: {pairs: 8900, median: 9e11, close: none, far: none}};
    win.pgnLensChannel(packet); show();
    check(body().includes("148000000000000000001") && body().includes("148000000000000009013") && !body().includes("149000000000000000003"), "close pairs: the pair at 5 sigma is not alone, with both primes");
    bodies["pairs-sigma"] = Object.assign(element("select"), {value: "4"}); show();
    check(body().includes("149000000000000000003") && body().includes("149000000000030001023"), "close pairs: the pairs at 4 sigma are not shown");
    bodies["pairs-min"].value = "1200"; show();
    check(/gap of 1,200 or more/.test(body()) && !body().includes("148000000000000000001"), "close pairs: the answer to another length stays on screen");
    bodies["pairs-min"] = bodies["pairs-sigma"] = undefined; Object.assign(context, {lensSend: keptSend, setTimeout: keptTimer});
  }

  // Gaps found for each length, in the four views Robert asked for (29 Dec 2026): the script of the page itself, fed with the packets
  // of channels "gap-tickets" and "gap-tickets-own", which are written here from their description in src/science/gap_counts.h.
  {
    const classes = () => { const set = new Set(); return {set, add: c => set.add(c), remove: c => set.delete(c), contains: c => set.has(c), toggle: (c, on = !set.has(c)) => (on ? set.add(c) : set.delete(c), on)}; };
    const written = {}, bars = {}, part = (id, more = {}) => bodies["gp-" + id] = Object.assign(element("div"), {classList: classes(), setPointerCapture() {}, ...more});
    const canvas = id => part(id, {getContext: () => (written[id] = [], bars[id] = 0, new Proxy({}, {get: (t, k) => k in t ? t[k] : k === "fillText" ? (text, x, y) => written[id].push([String(text), x, y]) : k === "roundRect" ? (x, y, w, h) => { bars[id] += h > 1; } : () => {}, set: (t, k, v) => (t[k] = v, true)}))});
    const title = element("b"), words = element("span"), page = bodies["gap-page"] = Object.assign(element("div"), {classList: classes(), offsetParent: {}, querySelectorAll: () => [title, words], querySelector: sel => sel === "#gp-none b" ? title : sel === "#gp-none span" ? words : null});
    for (const id of ["views", "form", "scale", "big", "say", "tip", "none", "prev", "next", "step", "zoom0", "plot", "strip"]) part(id);
    canvas("c"); canvas("s");
    title.textContent = "No complete gap list on this computer yet"; words.textContent = "The lists come from the tickets mined here.";
    // Every frame asked for is drawn when the test says so.
    const frames = [], kept = {frame: context.requestAnimationFrame, send: context.lensSend, all: document.querySelectorAll}, asked = []; let clock = 0, budget, endless = false;
    document.querySelectorAll = () => [];
    Object.assign(context, {requestAnimationFrame: f => frames.push(f), lensSend: event => event === "gap-tickets" && asked.push(event), atob, URLSearchParams, devicePixelRatio: 1});
    const settle = () => { for (budget = 500; frames.length && budget; budget--) frames.shift()(clock += 100); if (!budget) { endless = true; frames.length = 0; } };
    const source = scripts.filter(text => text.includes("window.pgnGapPage=")); check(source.length === 1, source.length + " script(s) draw the gaps of each length");
    vm.runInContext(source[0], context, {filename: "gaps"});
    context.current = {view: ["gap-counts"]};
    const show = () => { win.pgnScienceShow("gap-counts"); settle(); };

    // One packet: whole numbers seven bits at a time, a ticket after the other, the numbers as steps.
    const pack = (tickets, about = {}) => {
      const bytes = [], owners = [...new Set(tickets.map(t => t.owner || "a"))], whole = v => { for (; v >= 128; v = Math.floor(v / 128)) bytes.push(v % 128 + 128); bytes.push(v); }; let last = 0;
      for (const t of tickets) {
        whole(0); whole(t.number - last); last = t.number; whole(owners.indexOf(t.owner || "a")); whole(t.sizes.length);
        let before = 0; for (const [gap, times] of t.sizes) { whole((gap - before) / 2); whole(times); before = gap; }
      }
      return {channel: "gap-tickets", status: "ready", schema: "PGN_NUMBER_LENS_GAP_TICKETS_V1", generation: 1, page: 0, pages: 1, reset: true, origin: "148000000000000000000", width: "250000000000000", audited: 0, off_grid: 0, runs: [], owners,
        counted: tickets.length, gaps: tickets.reduce((n, t) => n + t.sizes.reduce((m, [, times]) => m + times, 0), 0), data: btoa(String.fromCharCode(...bytes)), ...about};
    };
    const receive = (...packets) => { for (const p of packets) win.pgnLensChannel(p); settle(); };
    const read = () => bodies["gp-big"].textContent + " " + bodies["gp-say"].textContent, none = () => page.classList.contains("none");
    const press = (id, data) => { bodies["gp-" + id].onclick({target: {dataset: data}}); settle(); }, view = v => press("views", {v});
    // The pop-up over the bar of a length: the drawing leaves 64 points on its left and 22 on its right, of 980.
    const over = (gap, [low, high]) => { const n = (Math.max(high, low + 60) - low) / 2 + 1; bodies["gp-plot"].onpointermove({clientX: 64 + ((gap - low) / 2 + .5) * 894 / n, clientY: 150}); const tip = bodies["gp-tip"]; return tip.classList.contains("on") ? tip.innerHTML.replace(/<[^>]+>/g, " ").replace(/\s+/g, " ").trim() : null; };
    const leave = () => bodies["gp-plot"].onpointerleave();

    // Tickets 1 to 3 and 5 to 11 are audited, 4 is not.
    const audited = {audited: 10, runs: [1, 3, 5, 7]};
    // Nothing yet, no answer, no list: each one said, never a figure.
    show(); show();
    check(asked.length === 1, "gap-tickets: the page asks " + asked.length + " times");
    check(none() && /^Reading the complete lists/.test(title.textContent) && read().trim() === "", "gap-tickets: the reading under way is not said: " + title.textContent);
    receive({channel: "gap-tickets", status: "unavailable", error: "The node does not answer"});
    check(none() && title.textContent === "The audited tickets could not be read" && words.textContent === "The node does not answer", "gap-tickets: a refusal is not said: " + title.textContent);
    receive(pack([], audited), {channel: "gap-tickets-own", status: "unknown"});
    check(none() && title.textContent === "No complete gap list on this computer yet" && read().trim() === "" && win.pgnGapPage.counted === 0 && win.pgnGapPage.verdict === null, "gap-tickets: no list at all reads " + title.textContent + read());

    // Three tickets of ten: the four views against a count made here.
    const a = {number: 2, owner: "a", sizes: [[1030, 9], [1032, 2], [1500, 1]]}, b = {number: 6, owner: "b", sizes: [[1030, 1], [1040, 200]]}, c = {number: 9, owner: "a", sizes: [[1032, 1], [1320, 3]]}, d = {number: 11, owner: "c", sizes: [[1030, 5], [1600, 1]]};
    const ends = [1030, 1500];
    const total = (list, gap) => list.reduce((n, t) => n + t.sizes.reduce((m, [size, times]) => m + (gap === undefined || size === gap ? times : 0), 0), 0), n = v => v.toLocaleString("en-US");
    receive(pack([a, b, c], {generation: 2, ...audited}));
    check(!none() && read() === `${total([a, b, c])} gaps in 3 of 10 audited tickets` && win.pgnGapPage.counted === 3, "gap-tickets: the whole project reads " + read());
    view("own"); check(read().endsWith("Your tickets are not known yet"), "gap-tickets: an unknown owner reads " + read());
    receive({channel: "gap-tickets-own", status: "ready", audited: 4, counted: 2, gaps: total([a, c]), runs: [2, 1, 7, 3]});
    check(read() === `${total([a, c])} gaps in 2 of your 4 audited tickets`, "gap-tickets: the tickets of this person read " + read());
    // A click on the line of the tickets opens the nearest one.
    bodies["gp-strip"].onpointerdown({offsetX: 14 + 8 / 10 * 952, pointerId: 1}); settle(); check(read() === `${total([c])} gaps in ticket 9 · from 148.002 × 10¹⁸`, "gap-tickets: one ticket reads " + read());
    bodies["gp-prev"].onclick(); settle(); check(read().startsWith(`${total([b])} gaps in ticket 6 `), "gap-tickets: the ticket before reads " + read());
    view("range"); check(read() === `${total([b, c])} gaps in 2 of the 7 audited tickets from 148.001 × 10¹⁸ to 148.002 × 10¹⁸`, "gap-tickets: the range proposed is not the longest completed one: " + read());
    // The first handle to the first ticket: ticket 4 is not audited, and the range does not pass for a completed one.
    bodies["gp-strip"].onpointerdown({offsetX: 14 + 4 / 10 * 952, pointerId: 1}); bodies["gp-strip"].onpointermove({offsetX: 14}); bodies["gp-strip"].onpointerup(); settle();
    check(read() === `${total([a, b, c])} gaps in 3 of the 10 audited tickets from 148.000 × 10¹⁸ to 148.002 × 10¹⁸ · 1 not audited yet`, "gap-tickets: a range not completed reads " + read());

    // The bars: once the movement is over, one for each length found in the view, none at the height it had before.
    const flat = [];
    for (const [v, list] of [["one", [b]], ["own", [a, c]], ["range", [a, b, c]], ["all", [a, b, c]]]) { view(v); const kinds = new Set(list.flatMap(t => t.sizes.map(([size]) => size))).size; if (bars.c !== kinds) flat.push(`${v}: ${bars.c} of ${kinds}`); }
    check(!endless, "gap-tickets: the bars never finish rising: the page draws the same picture again at every frame");
    check(!flat.length, "gap-tickets: bars standing once the movement is over: " + flat.join(", "));

    // The pop-up at the bar: its length, its count in the view, and the same length in each view.
    for (const [v, list] of [["all", [a, b, c]], ["own", [a, c]], ["one", [b]], ["range", [a, b, c]]]) for (const s of ["log", "lin"]) {
      view(v); press("scale", {s});
      for (const gap of [1030, 1032, 1040, 1320, 1500]) {
        const times = total(list, gap), want = new RegExp(`^Gap length ${n(gap)} .* ${n(times)} ${times === 1 ? "time" : "times"} Ticket 6 ${total([b], gap)} My tickets ${total([a, c], gap)} The range ${total([a, b, c], gap)} Whole project ${total([a, b, c], gap)}$`), tip = over(gap, ends);
        check(want.test(tip), `gap-tickets, ${v}, ${s}: the pop-up at ${gap} reads ${tip}`);
      }
      leave(); check(!bodies["gp-tip"].classList.contains("on"), `gap-tickets, ${v}: the pop-up stays when the pointer has left`);
      // The numbers of the vertical scale: whole, each once.
      const marks = written.c.filter(([text, x]) => x === 54 && /^[\d,.]+$/.test(text)).map(([text]) => text);
      check(marks.length > 1 && new Set(marks).size === marks.length && marks.every(m => /^[\d,]+$/.test(m)), `gap-tickets, ${v}, ${s}: the vertical scale reads ${marks}`);
    }
    view("all"); press("scale", {s: "log"});
    check(win.pgnGapPage.verdict?.text === "Length 1,040 is the most frequent: 200 times. The longest is 1,500, found 1 time", "gap-tickets: the verdict reads " + win.pgnGapPage.verdict?.text);

    // What is damaged never takes the place of the figures. A step that does not add up asks for everything again.
    const before = read(), again = () => asked.splice(0).join();
    again();
    const whole = pack([a, b, c, d], {generation: 3, ...audited});
    for (const bad of [{...whole, data: whole.data.slice(0, -4)}, {...whole, gaps: whole.gaps + 1}, {...whole, counted: 3}, {...whole, owners: []}]) { receive(bad); check(read() === before && again() === "", "gap-tickets: a damaged state is drawn: " + read()); }
    receive(pack([d], {generation: 4, ...audited, reset: false, counted: 5, gaps: total([a, b, c, d])}));
    check(read() === before && again() === "gap-tickets", "gap-tickets: a step that does not add up is drawn, or nothing is asked again");

    // One ticket more, in two parts, the last one first: nothing changes before both are here.
    const step = {generation: 5, ...audited, reset: false, pages: 2, counted: 4, gaps: total([a, b, c, d])};
    receive(pack([d], {...step, page: 1})); check(read() === before, "gap-tickets: half of a state is drawn: " + read());
    receive(pack([], {...step, page: 0})); check(read() === `${total([a, b, c, d])} gaps in 4 of 10 audited tickets` && again() === "", "gap-tickets: one ticket more reads " + read());
    receive(pack([a], {generation: 4, ...audited})); check(read().startsWith(total([a, b, c, d]) + " gaps"), "gap-tickets: an older state takes the place of the last one");
    // A ticket left the chain: its gaps leave every view, and nothing else does.
    receive(pack([b, c, d], {generation: 6, audited: 9, runs: [1, 1, 3, 1, 5, 7]}), {channel: "gap-tickets-own", status: "ready", audited: 3, counted: 1, gaps: total([c]), runs: [7, 3]});
    check(read() === `${total([b, c, d])} gaps in 3 of 9 audited tickets`, "gap-tickets: a ticket that left the chain stays: " + read());
    view("own"); check(read() === `${total([c])} gaps in 1 of your 3 audited tickets`, "gap-tickets: a ticket that left the chain stays among those of this person: " + read());
    view("range"); check(read().includes("in 3 of the 9 audited tickets") && read().endsWith("2 not audited yet"), "gap-tickets: the range after a ticket left reads " + read());
    view("one"); check(/^201 gaps in ticket 6 /.test(read()), "gap-tickets: the ticket on screen changed when another one left: " + read());

    // Landscape: the same counts, and the pop-up says how many of them stand in the row under the pointer.
    const land = (what, list) => { try { press("form", {f: "1"}); settle(); check(read().startsWith(total(list) + " gaps"), `gap-tickets, landscape, ${what}: reads ${read()}`); } catch (error) { check(false, `gap-tickets, landscape, ${what}: ${error.message}`); frames.length = 0; } try { press("form", {f: "0"}); settle(); } catch { frames.length = 0; } };
    view("all"); land("whole project", [b, c, d]); view("one"); land("one ticket", [b]); view("range"); land("range", [b, c, d]);
    // Nobody known: the landscape of no ticket is drawn like the others.
    receive({channel: "gap-tickets-own", status: "unknown"}); view("own"); land("no ticket", []);

    // A full node fetches what is missing: the ticket clicked, then the range. Nothing is drawn for it before its list is here.
    const wanted = [], timers = [], clocks = {set: context.setTimeout, clear: context.clearTimeout};
    Object.assign(context, {lensSend: (event, more) => event === "gap-wanted" && wanted.push(more.tickets.join()), setTimeout: f => timers.push(f), clearTimeout: id => { if (id) timers[id - 1] = null; }});
    const wait = () => { for (const f of timers.splice(0)) f?.(); settle(); };
    receive({channel: "gap-tickets-own", status: "ready", audited: 3, counted: 1, gaps: total([c]), runs: [7, 3], fetch: true});
    view("one"); bodies["gp-strip"].onpointerdown({offsetX: 14 + 952, pointerId: 1}); settle(); check(read().startsWith(total([d]) + " gaps in ticket 11 "), "gap-wanted: a ticket already here reads " + read());
    bodies["gp-strip"].onpointerdown({offsetX: 14 + 2 / 10 * 952, pointerId: 1}); wait(); check(wanted.join("|") === "3" && read().trim() === "Ticket 3 · no connected computer offers its complete list yet" || /getting its complete list/.test(read()), "gap-wanted: ticket 3 asks for " + wanted + " and reads " + read());
    const three = {number: 3, owner: "c", sizes: [[1030, 4]]};
    receive(pack([three, b, c, d], {generation: 7, audited: 9, runs: [1, 1, 3, 1, 5, 7]})); check(read().startsWith("4 gaps in ticket 3 "), "gap-wanted: the list that arrives is not shown: " + read());
    view("range"); wait(); check(wanted.at(-1) && !wanted.at(-1).split(",").some(n => [6, 9, 11].includes(+n)), "gap-wanted: the range asks for " + wanted.at(-1));
    Object.assign(context, {setTimeout: clocks.set, clearTimeout: clocks.clear, lensSend: event => event === "gap-tickets" && asked.push(event)});

    // Every list gone: said again, no figure left.
    view("all"); receive(pack([], {generation: 8, ...audited})); check(none() && read().trim() === "" && win.pgnGapPage.verdict === null, "gap-tickets: figures stay when no list is left: " + read());
    receive(pack([a], {generation: 9, ...audited})); check(!none() && read() === "12 gaps in 1 of 10 audited tickets", "gap-tickets: the first list after none reads " + read());
    // Nothing under 1,000 is shown (Robert, 1 Jan 2027), and the totals of the packet still hold.
    receive(pack([{number: 2, owner: "a", sizes: [[976, 7], [998, 5], [1000, 3]]}], {generation: 10, ...audited})); check(read() === "3 gaps in 1 of 10 audited tickets", "gap-tickets: gaps under 1,000 are counted: " + read());
    // Gaps by merit against the theories: Cramér counted here on its own, and nothing said of a chain the table does not know.
    const many = [], lengths = [1000, 1002, 1020, 1050, 1200]; for (let i = 1; i <= 7; i++) many.push({number: i, owner: "a", sizes: lengths.map((g, k) => [g, 90 - 15 * k])});
    receive(pack(many, {generation: 11, audited: 7, runs: [1, 7]}));
    const seen = 7 * (90 + 75 + 60 + 45 + 30); let cramer = 0; const ln = Math.log(148e18); for (let g = 1000; g <= 1700; g += 2) cramer += 2 * 7 * 2.5e14 / ln ** 2 * Math.exp(-g / ln);
    context.current = {view: ["merit-tail"]}; win.pgnScienceShow("merit-tail");
    const law = bodies["merit-tail-body"].innerHTML, row = [...law.matchAll(/<tr><td>(?:Multiples of 210|Other multiples of 30|Other multiples of 6|All other lengths)<\/td>(.*?)<\/tr>/g)].map(m => [...m[1].matchAll(/<td>([\d,]+)<\/td>/g)].map(x => Number(x[1].replaceAll(",", ""))));
    const sums = [0, 1].map(k => row.reduce((t, r) => t + r[k], 0));
    check(row.length === 4 && sums[0] === seen && Math.abs(sums[1] / cramer - 1) < .003, `merit-tail: ${sums} against ${seen} gaps and ${Math.round(cramer)} of Cramér`);
    Object.assign(context, {requestAnimationFrame: kept.frame, lensSend: kept.send}); document.querySelectorAll = kept.all;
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
    // Each range is compared with chance from the floor of its own start. 400 ranges draw their gaps from the law itself; a half
    // publishes down to merit 24.5, the other, started at a higher difficulty, down to 26. One floor for all of them would
    // find the merits far too high and the counts far too uneven.
    {
      const seed = {v: 7}, rnd = () => ((seed.v = seed.v * 48271 % 2147483647) / 2147483647), rows = [], targets = Array(1200).fill(27.5 * 65536);
      for (let h = 600; h < 1200; h++) targets[h] = 29 * 65536;
      for (let t = 0; t < 400; t++) {
        const late = t % 2, height = late ? 900 + t : 300 + t / 2, low = late ? 26 : 24.5, ln = Math.log(Number(start(t)));
        for (let at = 1; at <= 12; at++) {
          const x = 24.5 - Math.log(rnd());
          const gap = 2 * Math.ceil(x * ln / 2); if (gap / ln >= low) rows.push([height, gap / ln >= low + 3 ? "gold" : "near", hash(t), String(start(t) + BigInt(1 + at * 60000000)), gap]);
        }
      }
      rows.sort((a, b) => a[0] - b[0]);
      win.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: 2, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: 1400, targets_q16: targets.concat(Array(200).fill(29 * 65536))}, rows});
      const e = win.pgnScience.excess(win.pgnScience.store.chain), found = rows.filter(r => r[4] / Math.log(Number(r[3])) >= 27).length;
      check(e.n > 500 && Math.abs(e.z) < 3.5, `gaps drawn from the law stand ${e.z.toFixed(1)} sigmas away from it (${e.n} gaps)`);
      check(Math.abs(e.from - 26) < .05, `the law is drawn from merit ${e.from}, not from the highest floor`);
      check(Math.abs(found - e.law(27)) < 4 * Math.sqrt(e.law(27)), `${found} gaps of merit 27 or more, ${e.law(27).toFixed(0)} expected`);
    }
    win.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: 3, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: N},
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
