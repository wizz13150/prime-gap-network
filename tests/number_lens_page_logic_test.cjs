// The logic of the Number Lens page, without a browser: the scripts of the page are loaded in a bare document, the views
// are drawn from rows of published gaps, and the manipulations (window, range, detail, kept settings, lessons) are driven
// through the functions the page exposes. The rows are made up for the shape only: this test shows no number to anyone;
// the figures of the real chain are checked by number_lens_tab_test.cjs in WebView2.
"use strict";
const vm = require("vm"), fs = require("fs"), path = require("path");
const failures = [];
const check = (ok, text) => { if (!ok) failures.push(text); };
const page = name => fs.readFileSync(path.join(__dirname, "..", "tools", "number-lens-page", name), "utf8");
const listed = fs.readFileSync(path.join(__dirname, "data", "number-lens-views.txt"), "utf8").split(/\r?\n/).map(l => l.trim()).filter(l => l && !l.startsWith("#"));

const store = new Map(), bodies = {}, svgs = {}, parts = {};
const element = (tag = "div") => new Proxy({tag, children: [], dataset: {}, style: {}, classList: {add() {}, remove() {}, toggle() {}, contains: () => false}, innerHTML: "", textContent: "", hidden: false, value: "", checked: false, options: [],
  addEventListener() {}, removeEventListener() {}, querySelector: () => null, querySelectorAll: () => [], closest: () => null, matches: () => false, appendChild() {}, before() {}, after() {}, remove() {}, setAttribute() {}, getAttribute: () => null,
  getBoundingClientRect: () => ({left: 0, top: 0, width: 980, height: 300}), focus() {}, insertAdjacentHTML() {}, append() {}, replaceChildren() {}, toggleAttribute() {}, dispatchEvent() {}, hasAttribute: () => false},
  {get: (t, k) => k in t ? t[k] : undefined, set: (t, k, v) => { t[k] = v; return true; }});
const plateOf = id => Object.assign(element("section"), {querySelector: sel => parts[id + sel] ??= Object.assign(element("div"), {querySelector: s2 => parts[id + sel + s2] ??= element("input")})});
const document = {readyState: "complete", body: element("body"), createElement: tag => element(tag), createElementNS: (n, tag) => element(tag), addEventListener() {}, getElementById: () => null, querySelectorAll: () => [], dispatchEvent() {},
  querySelector: sel => { const m = /data-chart="([^"]+)"/.exec(sel); return m ? (svgs[m[1]] ??= Object.assign(element("svg"), {dataset: {chart: m[1]}, closest: () => plateOf(m[1])})) : null; }};
const win = {addEventListener() {}, innerWidth: 1200, innerHeight: 800, location: {hash: ""}, pgnLensChannel: () => true,
  pgnLive: {status: "ready", meta: {genesis: "ab".repeat(32), range_origin: "1000000000000", ticket_width: "1000000000", range_limit: "9999999999999999", height: 200}, rows: []}};
const context = {current: {view: ["range-atlas"]}, window: win, document, console, performance, setTimeout, clearTimeout, setInterval: () => 0, requestAnimationFrame: f => setTimeout(f, 0), location: win.location, history: {}, navigator: {},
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
for (const file of ["vues.js", "arrange.js", "interaction.js", "lessons.js"]) {
  try { vm.runInContext(page(file), context, {filename: file}); } catch (error) { check(false, `${file} does not load: ${error.message}`); }
}

// Every script of the page parses: a broken block silently empties the view it draws.
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  let n = 0;
  for (const m of html.matchAll(/<script>([\s\S]*?)<\/script>/g)) { n++; try { new Function(m[1]); } catch (error) { check(false, "script block " + n + " does not parse: " + error.message); } }
  check(n >= 20, "only " + n + " script blocks");
}
// The door to Horizon and the line of the files, as the page writes them, on a bare line and a clock moved by hand.
{
  const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8");
  const piece = (start, end) => { const from = html.indexOf(start), to = html.indexOf(end, from); check(from > 0 && to > from, "the page has no " + start); return html.slice(from, to); };
  const bare = () => {
    const node = {children: [], dataset: {}, textContent: "", hidden: false, listeners: {}, contains: () => false, focus() {}, setAttribute() {},
      append(...more) { this.children.push(...more); }, replaceChildren(...all) { this.children = all; }, addEventListener(name, run) { this.listeners[name] = run; }};
    return Object.defineProperty(node, "firstChild", {get() { return this.children[0]; }});
  };
  const open = () => {
    const sent = [], clock = [], line = bare(), channels = {};
    const door = new Function("lensHost", "byId", "document", "window", "setTimeout", "clearTimeout", "lensChannels",
      piece("const lensSend = ", "const lensChannels") + piece("let exportFrom = ", "// From the button that asked") + piece("function sendList(", "// The embedded browser opens no window") +
      "return {lensSend, exportAsk, sendList, exportList};")({postMessage: text => sent.push(text)}, () => line, {createElement: bare, activeElement: null},
      {pgnNumber: new Intl.NumberFormat("en-US")}, (run, after) => clock.push({run, after}), at => { if (at) clock[at - 1] = null; }, channels);
    return {...door, sent, clock, line, say: packet => channels.export({channel: "export", ...packet}), text: () => line.children[0]?.textContent, press: n => line.children[3].children[n].listeners.click()};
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
    page.exportList(picked, {key: "workbench-csv", height: 7});
    const [head, got] = whole(page.sent, "export-selection", count);
    check(head.key === "workbench-csv" && head.height === 7, "a list does not say what it is, or up to which block it was read");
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
  check(page.lensSend("any", {text: "x".repeat(40000)}) === false && !page.sent.length && /too long/.test(page.text()), "a message too long is lost in silence");
  // An export that Horizon does not answer ends, and one that it answers does not.
  page = open();
  page.exportAsk(bare());
  check(page.clock.at(-1)?.after === 15000, "an export without an answer waits for ever");
  page.clock.at(-1)?.run();
  check(/did not answer/.test(page.text()), "an export without an answer is not said");
  page = open();
  page.exportAsk(bare());
  page.say({key: "published-csv", status: "naming"});
  check(page.clock.every(t => t === null) && /^Choose where/.test(page.text()), "the dialog is open and the line still waits for Horizon");
  // Two files saved one after the other: the keys of the line open its own.
  for (const saved of [0, 1]) page.say({key: "published-csv", status: "saved", file: saved + ".csv", folder: "C:\\Files", rows: 1, saved});
  page.press(0); page.press(1);
  check(page.sent.slice(-2).join() === '{"event":"export-open","saved":1},{"event":"export-folder","saved":1}', "Open file opens another file: " + page.sent.slice(-2));

  // Disclosure delays: a small question, however long the chain.
  const sent = [], box = {dataset: {view: "delays"}, closest: () => null}, wide = {addEventListener() {}, chrome: {webview: {}}};
  const live = wide.pgnLive = {status: "ready", generation: 4, meta: {height: 60000, waiting: 0}, rows: Array.from({length: 200000}, (_, i) => ({registered: 1 + Math.floor(i / 4), settled: 3 + Math.floor(i / 4) + i % 5}))};
  Object.assign(wide, {pgnNumber: new Intl.NumberFormat("en-US"), pgnPlace: String});
  const from = html.lastIndexOf("<script>", html.indexOf("function delays()")) + 8;
  new Function("window", "document", "byId", "fmt", "lensSend", html.slice(from, html.indexOf("</script>", from)))(wide, {querySelectorAll: () => [box]}, () => bare(), wide.pgnNumber,
    (event, extra) => { sent.push(JSON.stringify({event, ...extra})); return true; });
  wide.pgnLiveViews(); wide.pgnLiveViews();
  check(sent.length === 1 && sent[0].length < 100 && sent[0].includes('"generation":4'), "the delays ask Horizon with " + sent.map(s => s.length) + " characters");
  check(/200,000/.test(box.innerHTML) && /Comparing with chance/.test(box.innerHTML), "the delays of a long chain are not drawn: " + String(box.innerHTML).slice(0, 200));
  live.delayNull = {key: JSON.parse(sent[0] || "{}").key, blocks: 3, drift: {}, clustering: {}};
  wide.pgnLiveViews();
  check(/Too few registration blocks/.test(box.innerHTML), "a chain too short waits for a comparison that will not come");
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

  // Lessons: every step is computable and the first one checks its answer.
  const lessons = win.pgnLessons.check();
  check(lessons.length >= 8, `only ${lessons.length} lessons`);
  for (const lesson of lessons) for (const step of lesson.steps) check(!step.error, `lesson ${lesson.id} step ${step.k}: ${step.error}`);
  win.pgnLessons.start("dot-to-gap");
  win.pgnLessons.answerNow("0.5");
  check(!win.pgnLessons.state().answered, "lesson: a wrong answer is accepted");
  win.pgnLessons.answerNow(best.merit.toFixed(2));
  check(win.pgnLessons.state().answered, "lesson: the right answer is refused");

  if (failures.length) { console.error(`FAIL number lens page logic: ${failures.length} problems\n- ` + failures.join("\n- ")); process.exit(1); }
  console.log(`PASS number lens page logic: ${drawnViews} views of the common script drawn, chart window and detail, ${lessons.length} lessons`);
  process.exit(0);
})().catch(error => { console.error("FAIL number lens page logic:", error.stack); process.exit(1); });
