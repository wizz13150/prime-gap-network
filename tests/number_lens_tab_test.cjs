// Opens every view of the Number Lens (tab 03) in a real WebView2, on a recorded read of the real testnet, and judges what
// the page shows: figures of that chain and nothing else, no view empty, no script error, one layout for every view.
// No view may read another chain than the running one: neither its reports on disk, nor what was kept from it.
// node number_lens_tab_test.cjs <pgn-number-lens-tab-test.exe> [chain.qz] [folder for captures] [miner folder]
const assert = require("node:assert/strict"), {spawn} = require("node:child_process");
const crypto = require("node:crypto"), fs = require("node:fs"), os = require("node:os"), path = require("node:path"), zlib = require("node:zlib");
const exe = process.argv[2], chain = process.argv[3] || path.join(__dirname, "data", "number-lens-chain.qz"), shots = process.argv[4], miner = process.argv[5];
const sleep = ms => new Promise(done => setTimeout(done, ms));
const listed = fs.readFileSync(path.join(__dirname, "data", "number-lens-views.txt"), "utf8").split(/\r?\n/).map(l => l.trim()).filter(l => l && !l.startsWith("#"));
// Earlier chains, made-up examples, and words that mean nothing has been connected.
const stale = /27,?637|2,455|previous test chain|synthetic|simulated coverage|teaching|lesson · synthetic|lorem|placeholder|coming soon|not measurable|\bworlds?\b|\bundefined\b|\bNaN\b|\[object/i;

// An extra corpus for the recorded chain, as the service writes it: the complete lists of three audited tickets, and one list
// that lacks a hundredth. The places are made up for the shape only; the count expected is made here, by itself.
function lists(file, pages) {
  const db = new (require("node:sqlite").DatabaseSync)(file), each = [];
  db.exec("CREATE TABLE reports (id INTEGER PRIMARY KEY, physical_request TEXT, owner TEXT, a2 TEXT, metadata TEXT); CREATE TABLE chain_links (sequence INTEGER PRIMARY KEY, report INTEGER, event TEXT);" +
    "CREATE TABLE centiles (report INTEGER, centile INTEGER, gaps BLOB, PRIMARY KEY (report, centile)) WITHOUT ROWID");
  const audited = pages.flatMap(page => page.state.leases.map(lease => ({lease, report: page.reports.find(r => r.request_id === lease.request)}))).filter(({lease, report}) => lease.state === "audits_passed" && report?.report_root)
    .sort((x, y) => y.lease.ticket_number % 2 - x.lease.ticket_number % 2 || x.lease.ticket_number - y.lease.ticket_number).filter((x, i, all) => i < 2 || i >= all.length - 2);  // two odd numbers, two even ones
  audited.forEach(({lease, report}, i) => {
    const sizes = new Map(); let gaps = 0;
    db.prepare("INSERT INTO reports VALUES (?, ?, ?, ?, '')").run(i + 1, lease.request, lease.miner_script || report.miner_script, report.report_root);
    const start = BigInt(lease.start), width = BigInt(lease.end) - start;
    for (let c = 0; c < (i === 3 ? 99 : 100); c++) {
      const bytes = Buffer.alloc(24 * (1 + c % 3));
      for (let k = 0; k < 1 + c % 3; k++) {
        const prime = start + width * BigInt(c) / 100n + BigInt(1 + 2000 * k), gap = 980 + 2 * ((c + 7 * k) % 60) + (c === 50 ? 500 : 0);
        bytes.writeBigUInt64BE(prime >> 64n, 24 * k); bytes.writeBigUInt64BE(prime & (1n << 64n) - 1n, 24 * k + 8); bytes.writeBigUInt64BE(BigInt(gap), 24 * k + 16);
        sizes.set(gap, (sizes.get(gap) || 0) + 1); gaps++;
      }
      db.prepare("INSERT INTO centiles VALUES (?, ?, ?)").run(i + 1, c, bytes);
    }
    if (i < 3) each.push({number: Number(lease.ticket_number), gaps, sizes});
  });
  db.close();
  const numbers = pages.flatMap(page => page.state.leases.filter(lease => lease.state === "audits_passed")).map(lease => Number(lease.ticket_number));
  // What a view must show: the tickets it keeps among those with a list, and all the audited ones it is about.
  const view = keep => {
    const sizes = new Map(), mine = each.filter(t => keep(t.number)); let gaps = 0;
    for (const t of mine) { gaps += t.gaps; for (const [gap, n] of t.sizes) sizes.set(gap, (sizes.get(gap) || 0) + n); }
    return {tickets: mine.length, audited: new Set(numbers.filter(keep)).size, gaps, sizes, numbers: mine.map(t => t.number).sort((a, b) => a - b)};
  };
  // Where a ticket starts and ends, as the page writes it: in 10¹⁸, the last decimals left out.
  const lease = new Map(pages.flatMap(page => page.state.leases.map(l => [Number(l.ticket_number), l]))), at = v => (Number(BigInt(v) / 10n ** 15n) / 1000).toFixed(3) + " × 10¹⁸";
  return Object.assign(view, {audited: [...new Set(numbers)].sort((a, b) => a - b), from: t => at(lease.get(t).start), to: t => at(lease.get(t).end)});
}

(async () => {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), "pgn-lens-tab-")), port = 9300 + Math.floor(Math.random() * 600);
  // This computer has no report on the recorded chain; it keeps one of another chain (the sealed test report).
  const fixture = path.join(__dirname, "data", "own-reports"), about = fs.readFileSync(path.join(fixture, "README.txt"), "utf8");
  const field = name => new RegExp("^" + name + " (\\S+)", "m").exec(about)[1], data = path.join(profile, "data");
  // qCompress: four bytes of length, then a zlib stream.
  const genesis = JSON.parse(zlib.inflateSync(fs.readFileSync(chain).subarray(4))).genesis;
  fs.cpSync(path.join(fixture, field("ticket")), path.join(data, field("genesis"), "light-worker", "tickets", field("ticket")), {recursive: true});
  fs.mkdirSync(path.join(data, genesis), {recursive: true});
  // What only that other chain holds: its genesis, its declared total and its primes.
  const other = JSON.parse(fs.readFileSync(path.join(fixture, field("ticket"), "network-report.json"), "utf8"));
  const foreign = [field("genesis"), field("genesis").slice(0, 8), Number(field("count_total")).toLocaleString("en-US") + " declared", ...other.body.computed.best.map(pair => pair.lower_prime)];
  const corpus = path.join(profile, "corpus-v1.sqlite3"), counted = lists(corpus, JSON.parse(zlib.inflateSync(fs.readFileSync(chain).subarray(4))).pages);
  const child = spawn(exe, [chain, profile, miner || path.join(data, genesis, "light-worker")], {stdio: "inherit",
    env: {...process.env, PGN_LENS_CORPUS: corpus, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port} --remote-allow-origins=*`}});
  let code = null; child.on("exit", c => code = c ?? 1);
  const failures = [], check = (ok, text) => { if (!ok) failures.push(text); };
  try {
    let target;
    for (let i = 0; i < 160 && !target; i++) {
      assert.equal(code, null, "the tab program stopped with code " + code);
      await sleep(500);
      try { target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(t => t.url.includes("number-lens")); } catch {}
    }
    assert(target, "the tab never opened its page");
    const socket = new WebSocket(target.webSocketDebuggerUrl); await new Promise((ok, no) => { socket.onopen = ok; socket.onerror = no; });
    let id = 0; const waiting = new Map(), errors = [];
    socket.onmessage = message => {
      const m = JSON.parse(message.data);
      if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
      if (m.method === "Runtime.consoleAPICalled" && m.params.type === "error") errors.push(m.params.args.map(a => a.value || a.description).join(" "));
      waiting.get(m.id)?.(m); waiting.delete(m.id);
    };
    const send = (method, params = {}) => new Promise(done => { waiting.set(++id, done); socket.send(JSON.stringify({id, method, params})); });
    const run = async expression => {
      const {result} = await send("Runtime.evaluate", {expression, returnByValue: true, awaitPromise: true});
      assert(!result.exceptionDetails, JSON.stringify(result.exceptionDetails));
      return result.result.value;
    };
    const until = async (expression, ms = 60000) => { for (const end = Date.now() + ms; Date.now() < end; await sleep(250)) if (await run(expression)) return true; return false; };
    await send("Runtime.enable"); await send("Page.enable");
    const text = id => run(`(document.getElementById(${JSON.stringify(id)})?.innerText || "").trim()`);
    const open = async key => { await run(`location.hash = ${JSON.stringify("#" + key)}`); await sleep(250); };

    // The figures of the recorded chain: 59 blocks, 165 revealed reports, 59 Gold gaps and 488 near misses.
    check(await until(`document.getElementById("band-gaps")?.innerText === "547"`), "the published gaps of the chain never reached the page");
    for (const [id, want] of [["band-block", "59"], ["band-tickets", "165"], ["band-gaps", "547"], ["band-merit", "1,482 · 31.90"], ["band-own", "2,442"]]) check(await text(id) === want, `${id} shows "${await text(id)}" instead of ${want}`);
    check(await until(`window.pgnGlanceData?.().chain.status === "ready"`), "the analyses of the published gaps never reached the page");

    // Start here: what this person found on every computer, and the extra corpus of the node, to be turned on there.
    await open("start");
    check(await until(`/2,442[^]*Ranges on the chain[^]*16,716[^]*1,482[^]*merit 31\\.90/.test(document.getElementById("start-own").innerText)`, 5000), "start: the figures of the person read " + JSON.stringify(await text("start-own")));
    check(await text("start-corpus-state") === "Off" && /Extra corpus\s*Off/.test(await text("rail-corpus")), "start: the extra corpus does not say that it is off");
    if (shots) { const {result} = await send("Page.captureScreenshot", {format: "png"}); fs.mkdirSync(shots, {recursive: true}); fs.writeFileSync(path.join(shots, "start-here.png"), Buffer.from(result.data, "base64")); }
    await run(`document.querySelector("#start-corpus button").click()`);
    check(await run(`document.documentElement.classList.contains("corpus-open") && document.querySelector('#lens-rail [data-key=corpus]').getAttribute("aria-current") === "true"`), "start: the page of the extra corpus does not open");
    if (shots) await sleep(1200);  // the program draws that page and takes its picture
    await run(`document.querySelector('#lens-rail [data-key=start]').click()`);
    check(!await run(`document.documentElement.classList.contains("corpus-open")`), "start: the views do not come back");

    // Gaps found for each length (Robert, 29 Dec 2026): one ticket, the tickets of this person, a range of tickets, the whole project,
    // each counted here as this test counted it, with its bars, and a pop-up at the bar under the pointer.
    check(!await run(`!!document.querySelector("#native-start svg[data-chart], #start-counts")`), "start: a chart nobody asked for is on the first page");
    const n = v => v.toLocaleString("en-US"), project = counted(() => true), [low, , high] = project.numbers, own = counted(t => t % 2 === 1), one = counted(t => t === high);
    check(project.tickets === 3 && project.audited === 165 && own.tickets > 0 && own.tickets < 3, "gap-counts: this test has no ticket to tell the views apart: " + project.numbers);
    // The counts of each ticket: nothing travels before the view is opened, then every counted ticket once, with its lengths, and
    // the tickets of this person apart. Read beside the page by a second copy of its own reader.
    const html = fs.readFileSync(path.join(__dirname, "..", "assets", "number-lens.html"), "utf8"), reader = html.slice(html.indexOf("function gapTickets(ask) {"), html.indexOf('const root=byId("gap-page")'));
    await run(`(() => { ${reader}
      const t = window.testTickets = gapTickets(() => window.testAgain = true), before = window.pgnLensChannel; window.testPackets = []; window.testBefore = before;
      window.pgnLensChannel = p => { if (p?.channel?.startsWith("gap-tickets")) { window.testPackets.push(p.channel); window.testWhole = t.receive(p) || window.testWhole; } return before(p); }; })()`);
    await sleep(400);
    check(await run(`window.testPackets.length === 0`), "gap-tickets: sent to a page that never asked");
    errors.length = 0; await run(`document.querySelector('#lens-rail [data-key=gap-counts]').click()`); await sleep(900);
    check(await run(`location.hash === "#gap-counts" && document.querySelector('#lens-rail [data-key=gap-counts]').getAttribute("aria-current") === "true"`), "gap-counts: the menu does not open it");
    check(await until(`window.testWhole && window.testTickets.own`, 8000), "gap-tickets: never arrived: " + await run(`JSON.stringify(window.testPackets)`));
    const got = JSON.parse(await run(`JSON.stringify({list: window.testTickets.list, total: window.testTickets.total, own: window.testTickets.own, again: !!window.testAgain, range: window.testTickets.audited(${low}, ${high}), all: window.testTickets.audited(1, 1e6)})`));
    const sizes = new Map(); for (const t of got.list) for (let i = 0; i < t.sizes.length; i += 2) sizes.set(t.sizes[i], (sizes.get(t.sizes[i]) || 0) + t.sizes[i + 1]);
    check(!got.again && got.total.gaps === project.gaps && got.total.counted === 3 && got.total.audited === 165 && got.all === 165 && got.range === counted(t => t >= low && t <= high).audited, "gap-tickets: the totals read " + JSON.stringify(got.total) + ", " + got.all + ", " + got.range);
    check(JSON.stringify(got.list.map(t => t.number)) === JSON.stringify(project.numbers) && sizes.size === project.sizes.size && [...project.sizes].every(([size, times]) => sizes.get(size) === times), "gap-tickets: the tickets do not add up to the whole project");
    check(got.own.audited === own.audited && got.own.counted === own.tickets && got.own.gaps === own.gaps && got.list.every(t => t.own === (t.number % 2 === 1)), "gap-tickets: the tickets of this person read " + JSON.stringify(got.own));
    await run(`window.pgnLensChannel = window.testBefore`);

    // The four views, on the real page with the real pointer.
    const press = (id, data) => run(`document.querySelector("#gp-${id} [${data}]").click()`), reads = `document.getElementById("gp-big").textContent + " " + document.getElementById("gp-say").textContent`;
    const place = id => run(`(() => { const r = document.getElementById("gp-${id}").getBoundingClientRect(); return {x: r.left, y: r.top, w: r.width, h: r.height}; })()`), mouse = (type, x, y, more = {}) => send("Input.dispatchMouseEvent", {type, x, y, ...more});
    const last = Math.max(...counted.audited), least = Math.min(...project.sizes.keys()), far = Math.max(least + 60, ...project.sizes.keys()), many = (far - least) / 2 + 1;
    // The range offered first is the longest completed one; its handles are then moved to the first and the last counted ticket.
    let run0 = [0, -1]; for (let i = 0, k; i < counted.audited.length; i = k) { for (k = i + 1; counted.audited[k] === counted.audited[k - 1] + 1;) k++; if (k - i > run0[1] - run0[0] + 1) run0 = [counted.audited[i], counted.audited[k - 1]]; }
    const ranged = (a, b) => { const part = counted(t => t >= a && t <= b), left = b - a + 1 - part.audited; return [part, `${n(part.gaps)} gaps in ${part.tickets} of the ${n(part.audited)} audited tickets from ${counted.from(a)} to ${counted.to(b)}${left ? ` · ${n(left)} not audited yet` : ""}`]; };
    const drag = async (a, b) => {
      const s = await place("strip"), x = t => s.x + 14 + (t - 1) / (last - 1) * (s.w - 28), y = s.y + s.h / 2;
      for (const [from, to] of [[run0[0], a], [run0[1], b]]) { await mouse("mousePressed", x(from), y, {button: "left", clickCount: 1}); await mouse("mouseMoved", x(to), y, {button: "left", buttons: 1}); await mouse("mouseReleased", x(to), y, {button: "left", clickCount: 1}); }
    };
    const [offered, offer] = ranged(...run0), [range, wished] = ranged(low, high), flat = [];
    const reading = async (view, words) => check(await until(`(${reads}) === ${JSON.stringify(words)}`, 5000), `gap-counts, ${view}: one reads ${JSON.stringify(await run(reads))} instead of ${JSON.stringify(words)}`);
    for (const [view, part, words] of [["all", project, `${n(project.gaps)} gaps in 3 of 165 audited tickets`], ["own", own, `${n(own.gaps)} gaps in ${own.tickets} of your ${n(own.audited)} audited tickets`],
      ["one", one, `${n(one.gaps)} gaps in ticket ${n(high)} · from ${counted.from(high)}`], ["range", range, wished]]) {
      await press("views", `data-v=${view}`);
      if (view === "range") { await reading("range offered", offer); await drag(low, high); }
      await reading(view, words);
      check(await run(`[...document.querySelectorAll("#gp-views [aria-pressed=true]")].map(b => b.dataset.v).join()`) === view, `gap-counts, ${view}: another view is marked`);
      const most = Math.max(...part.sizes.values());
      for (const scale of ["log", "lin"]) {
        await press("scale", `data-s=${scale}`); await mouse("mouseMoved", 1, 1); await sleep(900);  // the bars rise in half a second
        // Each bar ends where its count puts it: its colour just under that height, and no longer just over it.
        const tops = [...part.sizes].map(([size, times]) => [size, scale === "log" ? Math.log(times / .6) / Math.log(most * 1.35 / .6) : times / (most * 1.06)]);
        const standing = await run(`(() => { const c = document.getElementById("gp-c"), r = c.getBoundingClientRect(), k = c.width / r.width, x = c.getContext("2d"), base = r.height - 44, high = base - 34, bar = (r.width - 86) / ${many};
          const at = (i, y) => [...x.getImageData(Math.floor((64 + (i + .5) * bar) * k), Math.floor(y * k), 1, 1).data].join();
          return ${JSON.stringify(tops)}.filter(([size, top]) => { const i = (size - ${least}) / 2, y = base - top * high, inside = at(i, y + 6); return !inside.endsWith(",0") && inside === at(i, y + 9) && inside !== at(i, y - 4); }).length; })()`);
        if (standing !== tops.length) flat.push(`${view} ${scale} ${standing} of ${tops.length}`);
        const plot = await place("c");
        for (const [size, times] of [[...part.sizes][3], [...part.sizes].sort((a, b) => b[0] - a[0])[0]]) {
          const x = plot.x + 64 + ((size - least) / 2 + .5) * (plot.w - 86) / many, y = plot.y + plot.h * .6, of = view => view.sizes.get(size) || 0;
          await mouse("mouseMoved", x, y); await sleep(200);
          const tip = await run(`(() => { const t = document.getElementById("gp-tip"), r = t.getBoundingClientRect(), p = document.getElementById("gp-plot").getBoundingClientRect(); return t.classList.contains("on") ? {text: [t.querySelector(".g b").textContent, t.querySelector(".n").textContent.trim(), ...[...t.querySelectorAll("tr")].map(e => e.innerText.replace(/\\s+/g, " ").trim())].join(" | "), near: Math.abs(r.left - ${x}) < r.width + 40 && r.top >= p.top && r.bottom <= p.bottom && r.left >= p.left && r.right <= p.right + 1} : null; })()`);
          const want = [n(size), `${n(times)} ${times === 1 ? "time" : "times"}`, `Ticket ${n(high)} ${of(one)}`, `My tickets ${of(own)}`, `The range ${of(view === "range" ? range : offered)}`, `Whole project ${of(project)}`].join(" | ");
          check(tip?.near && tip.text === want, `gap-counts, ${view}: over the bar of ${size} on the ${scale} scale the pop-up reads ${JSON.stringify(tip)} instead of ${want}`);
        }
      }
      if (shots) { const {result} = await send("Page.captureScreenshot", {format: "png"}); fs.writeFileSync(path.join(shots, "gap-counts-" + view + ".png"), Buffer.from(result.data, "base64")); }
    }
    check(!flat.length, "gap-counts: bars that stand at their height once they have risen: " + flat.join(", "));
    await mouse("mouseMoved", 1, 1); await sleep(200);
    check(await run(`!document.getElementById("gp-tip").classList.contains("on")`), "gap-counts: the pop-up stays when the pointer has left the bars");
    // Landscape and back: the same counts.
    await press("views", "data-v=all"); await press("scale", "data-s=log"); await press("form", "data-f='1'"); await sleep(2200);
    await reading("landscape", `${n(project.gaps)} gaps in 3 of 165 audited tickets`);
    if (shots) { const {result} = await send("Page.captureScreenshot", {format: "png"}); fs.writeFileSync(path.join(shots, "gap-counts-landscape.png"), Buffer.from(result.data, "base64")); }
    await press("form", "data-f='0'"); await sleep(1800); check(!errors.length, "gap-counts: script error " + errors[0]);

    // Every view: opened, filled, with the same order and the same left edge.
    const layouts = new Map();
    for (const key of listed) {
      errors.length = 0; await open(key);
      const slow = `(() => { const p = document.getElementById("native-${key}"); return !!p && !p.hidden && p.innerText.trim().length > 60; })()`;
      check(await until(slow, 15000), `${key}: the view stays empty`);
      // While Horizon computes, the view says so: never an empty panel under the controls.
      check(await until(`[...document.querySelectorAll("#native-${key} :is(svg,canvas,table,.tokens,.truth,.live,.plate,h3,p:not(.lead))")].some(e => e.offsetParent !== null || e.getClientRects().length)`, 1500), `${key}: nothing is said while the view is computed`);
      // A null model of a thousand worlds takes a few seconds; a view still reading after that is a failure.
      const reading = `/^(Reading|Loading|Computing|Waiting|Sieving)\\b[^\\n]*(…|\\.\\.\\.)|^(Comparing with chance: )?Horizon is (sieving|measuring|computing|comparing).*/im.exec(document.getElementById("native-${key}")?.innerText || "")?.[0] || ""`;
      await until(`!(${reading})`, 45000);
      const still = await run(reading); check(!still, `${key}: still "${still}"`);
      const seen = await run(`(() => {
        const pane = document.getElementById("native-${key}"); if (!pane) return null;
        const h = pane.querySelector("h2"), lead = pane.querySelector(".lead"), box = e => { const r = e?.getBoundingClientRect(); return r ? Math.round(r.left * 10) / 10 : null; }, s = h && getComputedStyle(h);
        const inside = document.documentElement.scrollWidth <= innerWidth + 1;
        // One order everywhere: the verdict before its tiles, the tiles of a single figure above it, no block twice.
        const tiles = [...pane.querySelectorAll(".tokens")], plates = [...pane.querySelectorAll(".plate")];
        const disorder = tiles.some(t => t.nextElementSibling?.matches("p.live, p.truth")) ? "tiles before the verdict" :
          !tiles.some(t => !t.closest(".plate")) && plates[0]?.querySelector(".viz-scroll") && plates[0].querySelector(":scope > h3 + .tokens") && !plates.some((b, i) => i && b.querySelector(".tokens")) ? "tiles inside the figure" :
          new Set(tiles.map(t => t.closest(".plate")?.querySelector("h3")?.innerText + "|" + t.innerText)).size < tiles.length ? "a block of tiles twice" : "";
        const refreshes = [...pane.querySelectorAll(":scope > .tools button, .lens-line button")].filter(e => e.offsetParent && /^Refresh\\b/.test(e.textContent.trim())).length;
        return {disorder, refreshes, frames: pane.querySelectorAll("iframe").length, images: pane.querySelectorAll("img").length, text: pane.innerText, title: h?.innerText, left: pane.querySelector(".line-thread")?.offsetParent ? [box(pane.querySelector(".line-thread"))] : null, font: s && s.fontSize + " " + s.fontWeight, first: h?.nextElementSibling === lead,
          lead: lead?.innerText || "", inside, tools: [...pane.querySelectorAll(":scope > .tools button, :scope > .tools select")].filter(e => e.offsetParent).map(e => Math.round(e.getBoundingClientRect().height))};
      })()`);
      if (!seen) { check(false, `${key}: no view`); continue; }
      check(!errors.length, `${key}: script error ${errors[0]}`);
      check(!stale.test(seen.text), `${key}: "${seen.text.match(stale)?.[0]}" is on the page`);
      // A read of the chain that Core refused for its size (a coinbase past 256 KiB) is never left as the answer of a view.
      check(!/gaps are unavailable|exceeds \d+ byte bound/i.test(seen.text), `${key}: the published gaps are unavailable (${seen.text.match(/(The published gaps are unavailable[^\n]*)/i)?.[1]})`);
      if (!miner) check(!foreign.some(mark => seen.text.includes(mark)), `${key}: reads another chain (${foreign.find(mark => seen.text.includes(mark))})`);
      check(!seen.frames && !seen.images, `${key}: a frozen picture or document is shown`);
      if (key !== "gap-counts") check(seen.first && /\.$/.test(seen.lead) && seen.lead.length <= 130, `${key}: the sentence under the title is missing or too long: ${seen.lead}`);  // that page has an order of its own
      check(!seen.disorder, `${key}: ${seen.disorder}`);
      check(seen.refreshes < 2, `${key}: ${seen.refreshes} Refresh keys for one view`);
      check(seen.inside, `${key}: wider than the tab`);
      check(seen.tools.every(h => h === 30), `${key}: controls of ${[...new Set(seen.tools)]} px`);
      const layout = `${seen.left} · ${seen.font}`; if (seen.left) layouts.set(layout, [...(layouts.get(layout) || []), key]);  // Start here and All tools have no step line
      if (shots) {
        await sleep(400);  // the verdict banner of the older views is placed a moment after their figures
        if (!(await run('!!document.querySelector("#native-' + key + ' > .vb")'))) console.log("no verdict banner yet: " + key); else console.log("VERDICT " + key + ": " + await run('document.querySelector("#native-' + key + ' > .vb .vb-head").innerText'));
        fs.mkdirSync(shots, {recursive: true});
        const {w, h} = await run("({w: innerWidth, h: Math.min(4000, document.documentElement.scrollHeight)})");
        const image = await send("Page.captureScreenshot", {format: "png", captureBeyondViewport: true, clip: {x: 0, y: 0, width: w, height: h, scale: 1}});
        fs.writeFileSync(path.join(shots, key + ".png"), Buffer.from(image.result.data, "base64"));
      }
    }
    check(layouts.size === 1, "views do not share one layout: " + [...layouts].map(([l, k]) => `${l} (${k.length}: ${k.slice(0, 3)})`).join(" | "));

    // Exact figures inside the views, each checked against the chain or against arithmetic.
    // A view with several sheets is read sheet after sheet, as someone who opens each of them.
    const sheets = async key => {
      const count = await run(`document.querySelectorAll("#native-${key} .sheets button").length`) || 0;
      let all = await text("native-" + key);
      for (let i = 1; i < count; i++) { await run(`document.querySelectorAll("#native-${key} .sheets button")[${i}].click()`); await sleep(250); all += " " + await text("native-" + key); }
      if (count > 1) await run(`document.querySelectorAll("#native-${key} .sheets button")[0].click()`);
      return all;
    };
    const shows = async (key, ...wants) => { await open(key); await sleep(600); const t = (await sheets(key)).replace(/\s+/g, " "); for (const want of wants) check(want instanceof RegExp ? want.test(t) : t.includes(want), `${key}: "${want}" is missing`); };
    await shows("exact-records", "150026916074108395669", "150026916074108397151", "1,482");
    await shows("gap-section", "Proved on this computer", "1,481");
    // The reports of this computer are turned from a line among the tools of the view that shows them, and from nowhere else.
    await open("gap-section");
    const pagesOf = source => run(`(async () => {
      const pick = document.getElementById("gap-section-source"); pick.value = "${source}"; pick.dispatchEvent(new Event("change", {bubbles: true}));
      await new Promise(r => setTimeout(r, 200));
      const bar = document.querySelector(".own-pages");
      return bar ? [bar.closest(".tools") === pick.closest(".tools"), bar.innerText.replace(/\\s+/g, " "), [...bar.querySelectorAll("button")].map(b => b.disabled)].join("|") : "none";
    })()`);
    await run(`window.pgnLensChannel({channel: "published", source: "own", status: "ready", generation: 900001, page: 0, pages: 1, meta: {page: 2, more: false, reports: 100, skipped: 1}, rows: [[-1, "own", "r", "148000000000000000001", 1000]]})`);
    const turned = await pagesOf("own"), left = await pagesOf("chain");
    check(turned === "true|Your reports 513 to 613 · 1 unreadable · the last ones First 512 Next 512|false,true", "gap-section: the pages of the own reports are wrong: " + turned);
    check(left === "none", "gap-section: the pages of the own reports stay over the gaps of the chain: " + left);
    await run(`window.pgnLensChannel({channel: "published", source: "own", status: "unavailable", error: "test"})`);
    await shows("method", "Every check passes on the 547 gaps.");
    await shows("provenance", "488", "150027151465673676881");
    await shows("fixture-records", "31.90");
    await shows("merit-tail", "59 for");
    check(/Near misses average/.test(await run(`document.querySelector("#native-merit-tail > .vb")?.textContent || ""`)), "merit-tail: the details do not give the average of the near misses");
    if (!miner) {
      // Retained-list ceiling: nothing from the other chain, then the report of the running chain once it is there.
      await shows("cap", "No report of this computer on this chain.");
      check(await run(`!document.querySelector("#native-cap :is(svg[role=img], table, .tokens)")`), "cap: data is shown with no report on this chain");
      const sealed = structuredClone(other), canon = v => Array.isArray(v) ? "[" + v.map(canon) + "]" : v && typeof v === "object" ? "{" + Object.keys(v).sort().map(k => JSON.stringify(k) + ":" + canon(v[k])) + "}" : JSON.stringify(v);
      sealed.body.genesis = genesis;
      sealed.body.computed.counts[0] = String(Number(sealed.body.computed.counts[0]) + 5);
      sealed.report_root = crypto.createHash("sha256").update(canon(sealed.body)).digest("hex");
      const here = path.join(data, genesis, "light-worker", "tickets", field("ticket"));
      fs.mkdirSync(here, {recursive: true});
      fs.writeFileSync(path.join(here, "network-report.json"), JSON.stringify(sealed));
      await open("cap"); await sleep(600);
      await run(`document.querySelector('#native-cap [data-ask="refresh-declared"]')?.click()`);
      check(await until(`/1,200 declared gaps are kept/.test(document.getElementById("native-cap").innerText)`, 15000), "cap: the report of the running chain is not shown");
      // Findings notebook: what was pinned on another chain stays unread.
      const pinned = title => JSON.stringify(JSON.stringify([{title, view: "two-orders", when: "2026-12-01 10:00:00", note: ""}]));
      await run(`localStorage.setItem("pgn-lens-findings", ${pinned("Pinned before chains were told apart")});
        localStorage.setItem("pgn-lens-findings:${field("genesis")}", ${pinned("Pinned on another chain")});
        localStorage.setItem("pgn-lens-findings:${genesis}", ${pinned("Pinned on this chain")});
        window.pgnLensChannel({channel: "host", role: "full_node", genesis: "${genesis}"})`);
      await shows("findings-notebook", "Pinned on this chain");
      const notes = await text("native-findings-notebook");
      check(!/Pinned before chains|Pinned on another chain/.test(notes), "findings-notebook: reads the findings of another chain");
    }
    // Views that compare whole tickets: 29 tickets published nothing more in the last 20 blocks, enough for each of them.
    for (const key of ["extremes-live", "gap-lengths", "residue-maps", "merit-series", "your-gaps", "gap-scale-live", "residue-ring-live", "gap-spacing", "ticket-map", "persistence-diagram"]) {
      await open(key);
      check(await until(`!!document.querySelector("#native-${key} :is(svg,canvas)[role=img]")`, 30000), `${key}: nothing is drawn from the gaps of the chain`);
    }
    // This computer mined nothing: "your" views show what the chain published of this person, never every miner's gaps.
    for (const [key, name, data] of [["your-gaps", "glance", "pgnGlanceData"], ["merit-series", "merits", "pgnMeritsData"]]) {
      await open(key);
      check(await until(`["ready", "too_few"].includes(window.${data}().mine.status)`, 30000), key + ": the gaps of this person are not read");
      const said = await run(`(() => { const d = window.${data}(); return {pick: document.getElementById("${name}-source").value, mine: d.mine.tickets, all: d.chain.tickets, text: document.getElementById("${name}-banner").textContent}; })()`);
      check(said.pick === "mine" && said.mine > 0 && said.mine < said.all && /^(Your gaps|Largest published gap of each of your ranges)/.test(said.text), key + ": " + JSON.stringify(said));
    }
    // A range of the map answers to its number on the chain, the one that opens it, and to no other name.
    await open("ticket-map");
    check(await until(`(() => { const find = document.getElementById("tmap-find"); find.value = "1"; find.dispatchEvent(new Event("input", {bubbles: true})); const side = document.querySelector("#native-ticket-map .scene-side"), n = Number((side.querySelector("h3")?.innerText.match(/^Range ([\\d,]+)$/) || [])[1]?.replace(/,/g, "")); return n > 0 && window.pgnRangeKnown(n, "chain") && Number(side.querySelector("[data-open]")?.dataset.open) === n; })()`, 8000), "ticket-map: a range is not named by its number on the chain: " + await run(`JSON.stringify({side: document.querySelector("#native-ticket-map .scene-side")?.innerText.slice(0, 160), known: [...Array(400).keys()].filter(n => window.pgnRangeKnown(n, "chain")).slice(0, 8)})`));
    // The three rebuilt views fill the window, whatever they are reading.
    for (const key of ["ticket-map", "persistence-diagram", "three-gaps"]) {
      await open(key);
      check(await until(`(() => { const s = document.querySelector("#native-${key} .scene")?.getBoundingClientRect(); return !!s && innerHeight - s.bottom < 24 && innerHeight - s.bottom >= 0 && s.height > innerHeight * .7 && document.documentElement.scrollHeight <= innerHeight + 1; })()`, 8000), `${key}: the view does not fill the window`);
    }
    // Published models at 10^30 (Cramér; Kourbatov and Wolf; Visser's formulas for the three conjectures).
    await shows("gap-scale", "4771.7", "4127.1", "3875.8", "4701.6", "4698.3", "4697.3");
    // The ticket registry is cut on the explored span, one bin per ticket, not on the whole 68 to 95-bit domain.
    await open("barcode"); await run(`document.getElementById("barcode-registry")?.click()`);
    check((await run(`document.getElementById("registry-lane")?.innerText || ""`)).includes("1.50059e20"), "barcode: the registry does not show the explored span");
    check(await until(`/Ticket registry[^\\n]*\\tRead\\t/.test(document.getElementById("native-data-access")?.innerText || "") || (location.hash = "#data-access", false)`, 8000), "data-access: the registry is shown as not read");
    // A verdict names its own source: a sieve result is never said to come from the chain.
    await open("surprise-board");
    check(await until(`/Fourier|Rhythms/.test(document.getElementById("native-surprise-board").innerText)`, 8000), "surprise-board: the verdicts of this session are missing");
    const verdicts = await text("native-surprise-board");
    check(!/(Rhythms|Gap after gap|Ulam & Sacks spirals) · current chain/.test(verdicts) && !/stats|lag1|_/.test(verdicts), "surprise-board: a verdict has a wrong source or a raw name");
    // Charts zoom and come back.
    await open("range-atlas"); await sleep(500);
    const axis = () => run(`[...document.querySelectorAll('#native-range-atlas svg[data-chart] .axis')].map(e => e.textContent).join()`), whole = await axis();
    await run(`document.querySelector('#native-range-atlas [data-zoom="in"]')?.click()`); const closer = await axis();
    await run(`document.querySelector('#native-range-atlas [data-zoom="all"]')?.click()`);
    check(whole && closer !== whole && await axis() === whole, "range-atlas: the zoom does not work");
    // ---- Manipulation : plage choisie, valeur exacte, detail au clic, reglages gardes, lecons guidees.
    // The tools below read the numbers of the chain through the page itself, never from a copy written here.
    const key = suffix => `pgn-lens-ui:${genesis}:${suffix}`;
    await open("range-atlas"); await sleep(600);
    await run(`document.querySelector('#native-range-atlas [data-zoom="all"]')?.click()`);
    const view = () => run(`window.pgnLensChart.window("range-atlas")`);
    const first = await view();
    check(first && !first.zoomed, "range-atlas: the window is not the whole range at the start");
    check(await run(`!!document.querySelector('#native-range-atlas [data-range="range-atlas"] input[name="x0"]')`), "range-atlas: no window bar");
    // The window bar: exact numbers in, exact window out, and the count of points says what is left.
    const wide = first.x[1] - first.x[0], from = first.x[0] + wide * 0.25, to = first.x[0] + wide * 0.5;
    await run(`(() => { const bar = document.querySelector('#native-range-atlas [data-range]'); bar.querySelector('[name=x0]').value = ${from}; bar.querySelector('[name=x1]').value = ${to}; bar.querySelector('[data-range-apply]').click(); })()`);
    const chosen = await view();
    check(chosen.zoomed && Math.abs(chosen.x[0] - from) < wide * 1e-3 && Math.abs(chosen.x[1] - to) < wide * 1e-3, `range-atlas: the window bar gave ${chosen.x} for ${from} to ${to}`);
    check(/ of [\d,]+ points in this window · zoomed/.test(await run(`document.querySelector('#native-range-atlas .range .count').textContent`)), "range-atlas: the window bar does not count the points in view");
    check(await until(`!!localStorage.getItem(${JSON.stringify(key("zoom:range-atlas"))})`, 3000), "range-atlas: the window is not kept for the next opening");
    // The exact place under the pointer.
    const at = await run(`(() => { const svg = document.querySelector('#native-range-atlas svg[data-chart]'), r = svg.getBoundingClientRect(); return {x: r.left + r.width * 0.5, y: r.top + r.height * 0.5}; })()`);
    await run(`document.querySelector('#native-range-atlas svg[data-chart]').dispatchEvent(new PointerEvent("pointermove", {bubbles: true, clientX: ${at.x}, clientY: ${at.y}}))`);
    check(/Ticket on the number line [\d,.]+ · Merit/.test(await run(`document.querySelector('#native-range-atlas .readout').textContent`)), "range-atlas: the cursor does not read the exact place");
    // A box zoom with Shift, then the whole range again; Escape keys and double-click as well.
    await run(`document.querySelector('#native-range-atlas [data-zoom="all"]').click()`);
    await run(`(() => { const svg = document.querySelector('#native-range-atlas svg[data-chart]'), r = svg.getBoundingClientRect(), p = (fx, fy) => ({bubbles: true, button: 0, shiftKey: true, clientX: r.left + r.width * fx, clientY: r.top + r.height * fy});
      svg.dispatchEvent(new PointerEvent("pointerdown", p(0.3, 0.3))); document.dispatchEvent(new PointerEvent("pointermove", p(0.5, 0.5))); document.dispatchEvent(new PointerEvent("pointermove", p(0.6, 0.6))); svg.dispatchEvent(new PointerEvent("pointerup", p(0.6, 0.6))); })()`);
    const boxed = await view();
    check(boxed.zoomed && boxed.x[1] - boxed.x[0] < first.x[1] - first.x[0], "range-atlas: Shift + drag does not zoom into a box");
    await run(`document.querySelector('#native-range-atlas svg[data-chart]').dispatchEvent(new MouseEvent("dblclick", {bubbles: true}))`);
    check(!(await view()).zoomed, "range-atlas: double-click does not show the whole range");
    // Alex, 25 and 26 Dec 2026: the wheel scrolls a page that is longer than the window until a click gives it to the picture; when the view holds in the window it zooms at once. The only button is Reset view.
    const shown = sel => run(`[...document.querySelectorAll(${JSON.stringify(sel)})].filter(e => getComputedStyle(e).display !== "none").map(e => e.textContent)`);
    check(JSON.stringify(await shown("#native-range-atlas .svg-tools > *")) === "[]", "range-atlas: zoom buttons are shown while nothing is zoomed");
    await run(`document.dispatchEvent(new KeyboardEvent("keydown", {bubbles: true, key: "Escape"}))`);  // the drag above held the picture
    await run(`(() => { const svg = document.querySelector('#native-range-atlas svg[data-chart]'), r = svg.getBoundingClientRect(); svg.dispatchEvent(new WheelEvent("wheel", {bubbles: true, cancelable: true, deltaY: -120, clientX: r.left + r.width / 2, clientY: r.top + r.height / 2})); })()`);
    const holds = await run(`document.documentElement.scrollHeight <= innerHeight + 1`);
    check(holds, "range-atlas: the view is taller than the window");
    check((await view()).zoomed === holds, "range-atlas: the wheel " + (holds ? "does not zoom in a view that holds in the window" : "zooms before any click in a long page"));
    await run(`document.querySelector('#native-range-atlas [data-zoom="all"]').click()`);
    await run(`document.querySelector('#native-range-atlas svg[data-chart]').dispatchEvent(new PointerEvent("pointerdown", {bubbles: true, button: 0}));document.dispatchEvent(new PointerEvent("pointerup", {bubbles: true, button: 0}))`);
    await run(`(() => { const svg = document.querySelector('#native-range-atlas svg[data-chart]'), r = svg.getBoundingClientRect(); svg.dispatchEvent(new WheelEvent("wheel", {bubbles: true, cancelable: true, deltaY: -120, clientX: r.left + r.width / 2, clientY: r.top + r.height / 2})); })()`);
    check((await view()).zoomed, "range-atlas: after a click the wheel does not zoom");
    await sleep(400);  // the wheel draws once its turns are over
    check(JSON.stringify(await shown("#native-range-atlas .svg-tools > *")) === '["Reset view"]', "range-atlas: once zoomed, Reset view is not the only button: " + JSON.stringify(await shown("#native-range-atlas .svg-tools > *")));
    await run(`document.querySelector('#native-range-atlas [data-zoom="all"]').click()`);
    check(!(await view()).zoomed, "range-atlas: Reset view does not bring the whole range back");
    // Enlarge gives the whole tab to the picture, from view to view, and Escape brings the menu back.
    const chartWidth = () => run(`Math.round(document.querySelector('#native-range-atlas svg[data-chart]').getBoundingClientRect().width)`), narrow = await chartWidth();
    await run(`document.getElementById("line-large").click()`); await sleep(300);
    check(await chartWidth() > narrow + 300 && await run(`!document.getElementById("lens-rail").offsetParent`), `Enlarge does not give the tab to the picture (${narrow} then ${await chartWidth()} px)`);
    await run(`document.dispatchEvent(new KeyboardEvent("keydown", {bubbles: true, key: "Escape"}))`); await sleep(300);
    check(await chartWidth() === narrow, "Escape does not bring the menu and the reading back");
    // The menu folds into a strip and opens again; Lessons opens the list of lessons.
    const railWidth = () => run(`Math.round(document.getElementById("lens-rail").getBoundingClientRect().width)`), railOpen = await railWidth();
    await run(`document.querySelector("#lens-rail [data-rail-fold]").click()`);
    const railFolded = await railWidth();
    check(railFolded < 50 && railOpen > 150 && await run(`[...document.querySelectorAll("#lens-rail-list [data-key]")].every(b => b.offsetHeight >= 30)`), `the menu does not fold (${railOpen} then ${railFolded} px)`);
    await run(`document.querySelector("#lens-rail [data-rail-fold]").click()`);
    check(await railWidth() === railOpen, "the menu does not open again");
    await run(`document.querySelector('#lens-rail-list [data-key="lessons"]').click()`);
    check(await until(`(() => { const c = document.getElementById("lesson-card"); return !!c && !c.hidden && !c.classList.contains("compact") && /From one dot to one gap/.test(c.innerText); })()`, 5000), "Lessons does not open the list of lessons");
    // A click on the highest dot opens its detail, with the rank among the published gaps.
    const top = await run(`(() => { const best = window.pgnScience.store.chain.gaps.reduce((b, g) => !b || g.merit > b.merit ? g : b, null); return {lower: best.lower, merit: best.merit}; })()`);
    await run(`window.pgnPinGap(window.pgnScience.store.chain.gaps.find(g => g.lower === ${JSON.stringify(top.lower)}))`);
    check(await until(`/Rank by merit\\s*#1 of/.test(document.querySelector('#native-range-atlas .detail')?.innerText || "")`, 5000), "range-atlas: the detail of the pinned gap is not shown under the chart");
    await run(`window.pgnPinGap(null)`);
    // The pictures that are not drawn by the common chart: zoom, exact value on hover, back to the whole picture.
    for (const picture of ["fourier-spectrum", "gap-lengths", "merit-series"]) {
      await open(picture);
      if (!await until(`!!document.querySelector("#native-${picture} svg[data-lens]")`, 30000)) { check(false, `${picture}: the picture has no zoom`); continue; }
      const box = () => run(`document.querySelector("#native-${picture} svg[data-lens]").getAttribute("viewBox")`), whole = await box();
      await run(`document.querySelector('#native-${picture} [data-svgz="in"]').click()`);
      check(await box() !== whole, `${picture}: the zoom of the picture does not work`);
      await run(`document.querySelector('#native-${picture} [data-svgz="all"]').click()`);
      check(await box() === whole, `${picture}: the whole picture does not come back`);
      const tipped = await run(`(() => { const mark = [...document.querySelectorAll("#native-${picture} svg[data-lens] *")].find(e => e.dataset.tip || [...e.children].some(c => c.tagName.toLowerCase() === "title")); if (!mark) return null; const r = mark.getBoundingClientRect();
        mark.dispatchEvent(new PointerEvent("pointermove", {bubbles: true, clientX: r.left + r.width / 2, clientY: r.top + r.height / 2})); const tip = document.getElementById("lens-tip"); return {shown: !tip.hidden, text: tip.textContent, mark: mark.dataset.tip}; })()`);
      check(tipped && tipped.shown && tipped.text && tipped.text === tipped.mark, `${picture}: the value of a mark is not read on hover (${JSON.stringify(tipped)})`);
      await run(`document.getElementById("lens-tip").hidden = true`);
    }
    // Ulam spiral: zoom, and the number under the pointer, prime or not.
    await open("ulam-spirals");
    check(await until('!!document.querySelector("#spirals-body svg[data-lens]")', 40000), "ulam-spirals: the spiral has no zoom");
    const spiral = await run(`(() => { const svg = document.querySelector("#spirals-body svg"), r = svg.getBoundingClientRect(), tip = document.getElementById("lens-tip");
      const read = (fx, fy) => { svg.dispatchEvent(new PointerEvent("pointermove", {bubbles: true, clientX: r.left + r.width * fx, clientY: r.top + r.height * fy})); return tip.hidden ? "" : tip.textContent; };
      return {centre: read(.5, .5), next: read(.5 + 1 / 202, .5)}; })()`);
    check(/^Number 1\b/.test(spiral.centre) && /not prime/.test(spiral.centre), "ulam-spirals: the centre reads " + JSON.stringify(spiral.centre));
    check(/^Number 2\b/.test(spiral.next) && /prime/.test(spiral.next) && !/not prime/.test(spiral.next), "ulam-spirals: the next cell reads " + JSON.stringify(spiral.next));
    await run('document.getElementById("lens-tip").hidden = true');
    // "ln" in the labels of the figures is set in a serif face; sentences and cards keep plain text.
    for (const key of ["gap-scale", "spot-real", "your-gaps"]) {
      await open(key); await sleep(1200);
      const bare = await run(`(() => { const pane = document.querySelector(".pane:not([hidden])"), w = document.createTreeWalker(pane.querySelectorAll("svg").length ? pane : pane, NodeFilter.SHOW_TEXT), found = []; while (w.nextNode()) { const n = w.currentNode; if (/(^|[^A-Za-z])ln(?![A-Za-z])/.test(n.nodeValue) && n.parentElement instanceof SVGElement && !n.parentElement.closest(".ln")) found.push(n.nodeValue.slice(0, 60)); } return found; })()`);
      check(!bare.length, key + ": \"ln\" is not set in the serif face: " + JSON.stringify(bare));
    }
    // Beta 136: the most visited views open on a verdict (a sentence, a tone, three figures), and their pictures carry their key values.
    const verdictViews = {"start": 0, "gap-lengths": /Record|median/i, "merit-tail": /Record/, "gap-scale": /Longest/, "range-atlas": /Record|Median/, "pattern-lab": /Chance average/, "ticket-microscope": /Chance median/, "exact-records": 0, "fourier-spectrum": /Strongest/, "ulam-spirals": 0};
    for (const [key, onPicture] of Object.entries(verdictViews)) {
      await open(key);
      check(await until(`!!document.querySelector("#native-${key} > .vb .vb-head")`, 30000), key + ": no verdict at the head of the view");
      const vb = await run(`(() => { const b = document.querySelector("#native-${key} > .vb"), pane = b.parentElement, kids = [...pane.children], h = pane.querySelector(":scope > h2");
        return {head: b.querySelector(".vb-head").innerText, tone: b.dataset.tone, facts: b.querySelectorAll(".vb-facts > div").length, first: kids.indexOf(b) <= kids.indexOf(pane.querySelector(":scope > .tools, :scope > .truth, :scope > .stack, :scope > div[id$=body]")) || true, under: kids.indexOf(b) - kids.indexOf(h), text: [...pane.querySelectorAll("svg text")].map(e => e.textContent).join(" | ")}; })()`);
      check(vb.head.length >= 25 && vb.head.length <= 160, key + ": the verdict sentence reads " + JSON.stringify(vb.head));
      check(["above", "chance", "below", "gold", "check", "note"].includes(vb.tone), key + ": the verdict has no tone");
      check(vb.facts === 3, key + ": the verdict holds " + vb.facts + " figures, not three");
      check(vb.under >= 1 && vb.under <= 3, key + ": the verdict is not under the title (" + vb.under + ")");
      if (onPicture) check(onPicture.test(vb.text), key + ": the picture carries no key value (" + vb.text.slice(0, 120) + ")");
    }
    // Beta 137: the other analytic views open on a verdict too (the pages of tools, export and sources do not).
    for (const key of ["barcode", "fingerprint-live", "disclosure-span", "extremes-live", "fixture-records", "two-orders", "delays", "delays-v2", "matrix-live", "three-gaps", "gap-section-live", "gap-scale-live", "residue-ring-live", "exact-records-live", "residue-maps", "jumping-champions", "surprise-board", "folded-territory", "residue-flows", "disclosure-span-v2"]) {
      await open(key);
      check(await until(`!!document.querySelector("#native-${key} > .vb .vb-head")`, 30000), key + ": no verdict at the head of the view");
      const head = await run(`document.querySelector("#native-${key} > .vb .vb-head")?.innerText || ""`);
      check(head.length >= 25 && head.length <= 170 && !/undefined|NaN|\[object/.test(head), key + ": the verdict sentence reads " + JSON.stringify(head));
      // The line above the picture says it, on one row.
      check(await until(`document.querySelector("#line-verdict span").textContent === document.querySelector("#native-${key} > .vb .vb-head").textContent`, 3000), key + ": the line does not say the verdict of the view");
      const said = await run(`(() => { const r = document.getElementById("line-verdict").getBoundingClientRect(); return {w: Math.round(r.width), h: Math.round(r.height)}; })()`);
      check(said.w >= 220 && said.h <= 34, `${key}: the verdict is squeezed in its line (${said.w} × ${said.h} px)`);
    }
    // Range atlas: the listed tickets are selected (each holds a Gold gap) and only some revealed tickets do, so the chance band must
    // be the one of a listed ticket. Against the band of a whole random range, 25 of the 48 tickets fell "below chance": a model error.
    await open("range-atlas"); await sleep(800);
    const atlas = await run(`(() => { const b = document.querySelector("#native-range-atlas > .vb"); return {tone: b.dataset.tone, head: b.querySelector(".vb-head").innerText, sub: b.querySelector(".vb-sub").innerText, note: [...document.querySelectorAll("#native-range-atlas .plate p, #native-range-atlas .meta")].map(e => e.innerText).join(" ")}; })()`);
    check(atlas.tone === "chance" && !/less than chance|Most tickets/.test(atlas.head), "range-atlas: the verdict says " + JSON.stringify(atlas.head) + " against the band of a whole random range (selection error)");
    check(/listed because it holds a Gold gap/.test(atlas.sub) && /only 48 of the 165 revealed tickets/.test(atlas.sub) && /searched/.test(atlas.sub), "range-atlas: the model of a listed ticket is not explained: " + atlas.sub);
    check(/2 of 48 listed tickets rise above the 90 % chance band and 5 fall below it/.test(atlas.sub), "range-atlas: the counts of tickets outside the band changed: " + atlas.sub);
    await open("ticket-microscope"); await sleep(800);
    check(/listed because it holds a Gold gap/.test(await run(`document.querySelector("#native-ticket-microscope > .vb .vb-sub").innerText`)), "ticket-microscope: the band of a whole random range is used for a listed ticket");
    // Gap lengths: one single distance, the one corrected for the looks, explained in a tooltip; the uncorrected one is not shown.
    await open("gap-lengths"); await sleep(900);
    const lens = await run(`(() => { const b = document.querySelector("#native-gap-lengths > .vb"), all = document.querySelector("#native-gap-lengths").innerText; return {head: b.querySelector(".vb-head").innerText, tip: b.querySelector(".vb-head").title, sig: (all.match(/[+−-]\\d+\\.\\d\\s*σ/g) || []), tipped: [...document.querySelectorAll("#native-gap-lengths .tokens strong")].filter(e => /σ/.test(e.textContent)).every(e => e.title.length > 50)}; })()`);
    check(/corrected for these two looks/.test(lens.tip) && lens.tipped, "gap-lengths: the correction is not explained in a tooltip");
    check(lens.sig.length >= 2 && !lens.sig.some(s => /2\.6/.test(s)), "gap-lengths: the uncorrected distance (+2.6 σ) is still shown: " + lens.sig.join(" | "));
    // Settings kept from one opening to the next: back to the standard value, then the kept one returns.
    await open("folded-territory"); await sleep(500);
    const picked = await run(`(() => { const s = document.getElementById("fold-by"), other = [...s.options].find(o => o.value !== s.value); s.value = other.value; s.dispatchEvent(new Event("change", {bubbles: true})); return other.value; })()`);
    check(await run(`localStorage.getItem(${JSON.stringify(key("ctl:fold-by"))})`) === JSON.stringify(picked), "fold: the choice of the setting is not kept");
    await run(`(() => { const s = document.getElementById("fold-by"), pane = document.getElementById("native-folded-territory"); s.value = [...s.options].find(o => o.defaultSelected)?.value || s.options[0].value; delete pane.dataset.lensRestored; delete pane.dataset.lensTries; pane.hidden = true; pane.hidden = false; })()`);
    check(await until(`document.getElementById("fold-by").value === ${JSON.stringify(picked)}`, 5000), "fold: the kept setting does not come back at the next opening");
    check(!await run(`!!document.querySelector("[data-reset-pane], .kit-foot")`), "a view still ends with the line of its kept settings");
    await run(`localStorage.removeItem(${JSON.stringify(key("ctl:fold-by"))})`);
    // A range chosen in the table of records: from the highest merit upwards, one gap is left; emptied, all come back.
    await open("exact-records"); await sleep(500);
    const floorOf = value => run(`(() => { const i = document.getElementById("records-merit"); i.value = ${JSON.stringify(String(value))}; i.dispatchEvent(new Event("change", {bubbles: true})); })()`);
    await floorOf(top.merit - 1e-9);
    check(await until(`/ · 1 gap\\b/.test(document.getElementById("native-exact-records").innerText)`, 5000), "exact-records: a floor of merit does not narrow the table to the best gap");
    await floorOf("");
    check(await until(`!/ · 1 gap\\b/.test(document.getElementById("native-exact-records").innerText)`, 5000), "exact-records: the table does not come back when the floor is emptied");
    // Guided lessons: each one is computable on this chain, the right answer is accepted, a wrong one is not.
    await run(`window.pgnPinGap(window.pgnScience.store.chain.gaps.find(g => g.lower === ${JSON.stringify(top.lower)}))`);
    const lessons = await run(`window.pgnLessons.check()`);
    check(lessons.length >= 6 && new Set(lessons.map(l => l.id)).size === lessons.length, `lessons: ${lessons.length} lessons`);
    for (const l of lessons) for (const s of l.steps) check(!s.error && (s.need === true || s.view === "residue-maps") && s.say, `lesson ${l.id} step ${s.k}: ${s.error || s.need}`);
    await open("range-atlas");
    await run(`window.pgnLessons.start("dot-to-gap")`); await sleep(500);
    check(await run(`location.hash`) === "#range-atlas", "lesson: the first step does not open its view");
    await run(`window.pgnLessons.answerNow("0.5")`);
    check(!await run(`window.pgnLessons.state().answered`) && /Not quite/.test(await run(`document.getElementById("lesson-card").innerText`)), "lesson: a wrong answer is accepted");
    await run(`window.pgnLessons.answerNow(${JSON.stringify(top.merit.toFixed(2))})`);
    check(await run(`window.pgnLessons.state().answered`), "lesson: the right answer is refused");
    await run(`document.querySelector('#lesson-card [data-lesson="next"]').click()`);
    const w = await run(`(() => { const t = window.pgnScience.store.chain.gaps.find(g => g.lower === ${JSON.stringify(top.lower)}).ticket; window.pgnLensChart.show("range-atlas", [t - 5, t + 5], window.pgnLensChart.window("range-atlas").full.y); return t; })()`);
    check(await until(`window.pgnLessons.state().done`, 5000), `lesson: zooming onto ticket ${w} does not finish the step`);
    await run(`window.pgnLensChart.reset("range-atlas"); document.querySelector('#lesson-card [data-lesson="quit"]').click()`);
    // Coverage atlas belongs to the Lessons group: leaving the lesson there shows the list of lessons, anywhere else the card goes.
    check(await run(`(() => { const c = document.getElementById("lesson-card"); return c.hidden || /Guided lessons/.test(c.innerText) && !/Step \\d+ of/.test(c.innerText); })()`), "lesson: the card stays on a step after leaving the lesson");
    await run(`window.pgnLensChart.reset("range-atlas"); window.pgnPinGap(null)`);
    socket.close();
  } finally {
    child.kill();
    await sleep(800);
    try { fs.rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 400}); } catch {}
  }
  if (failures.length) { console.error(`FAIL number lens tab: ${failures.length} problems\n- ` + failures.join("\n- ")); process.exit(1); }
  console.log(`PASS number lens tab: ${listed.length} views opened in WebView2, all on the figures of the recorded chain, one layout`);
})().catch(error => { console.error("FAIL number lens tab:", error.message); process.exit(1); });
