// Opens every view of the Number Lens (tab 03) in a real WebView2, on a recorded read of the real testnet, and judges what
// the page shows: figures of that chain and nothing else, no view empty, no script error, one layout for every view.
// node number_lens_tab_test.cjs <pgn-number-lens-tab-test.exe> [chain.qz] [folder for captures] [miner folder]
const assert = require("node:assert/strict"), {spawn} = require("node:child_process");
const fs = require("node:fs"), os = require("node:os"), path = require("node:path"), zlib = require("node:zlib");
const exe = process.argv[2], chain = process.argv[3] || path.join(__dirname, "data", "number-lens-chain.qz"), shots = process.argv[4], miner = process.argv[5];
const sleep = ms => new Promise(done => setTimeout(done, ms));
const listed = fs.readFileSync(path.join(__dirname, "data", "number-lens-views.txt"), "utf8").split(/\r?\n/).map(l => l.trim()).filter(l => l && !l.startsWith("#"));
// Earlier chains, made-up examples, and words that mean nothing has been connected.
const stale = /27,?637|2,455|previous test chain|synthetic|simulated coverage|teaching|lesson · synthetic|lorem|placeholder|coming soon|not measurable|\bundefined\b|\bNaN\b|\[object/i;

(async () => {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), "pgn-lens-tab-")), port = 9300 + Math.floor(Math.random() * 600);
  // This computer has no report on the recorded chain; it keeps one of an earlier chain (the sealed test report).
  const fixture = path.join(__dirname, "data", "own-reports"), about = fs.readFileSync(path.join(fixture, "README.txt"), "utf8");
  const field = name => new RegExp("^" + name + " (\\S+)", "m").exec(about)[1], data = path.join(profile, "data");
  // qCompress: four bytes of length, then a zlib stream.
  const genesis = JSON.parse(zlib.inflateSync(fs.readFileSync(chain).subarray(4))).genesis;
  fs.cpSync(path.join(fixture, field("ticket")), path.join(data, field("genesis"), "light-worker", "tickets", field("ticket")), {recursive: true});
  fs.mkdirSync(path.join(data, genesis), {recursive: true});
  const child = spawn(exe, [chain, profile, miner || path.join(data, genesis, "light-worker")], {stdio: "inherit",
    env: {...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port} --remote-allow-origins=*`}});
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
    for (const [id, want] of [["band-block", "59"], ["band-tickets", "165"], ["band-gaps", "547"], ["band-merit", "31.90"]]) check(await text(id) === want, `${id} shows "${await text(id)}" instead of ${want}`);
    check(await until(`window.pgnGlanceData?.().chain.status === "ready"`), "the analyses of the published gaps never reached the page");

    // Every view: opened, filled, with the same order and the same left edge.
    const layouts = new Map();
    for (const key of listed) {
      errors.length = 0; await open(key);
      const slow = `(() => { const p = document.getElementById("native-${key}"); return !!p && !p.hidden && p.innerText.trim().length > 60; })()`;
      check(await until(slow, 15000), `${key}: the view stays empty`);
      // While Horizon computes, the view says so: never an empty panel under the controls.
      check(await until(`[...document.querySelectorAll("#native-${key} :is(svg,table,.tokens,.truth,.live,.plate,h3,p:not(.lead))")].some(e => e.offsetParent !== null || e.getClientRects().length)`, 1500), `${key}: nothing is said while the view is computed`);
      // A null model of a thousand worlds takes a few seconds; a view still reading after that is a failure.
      const reading = `/^(Reading|Loading|Computing|Waiting|Sieving)\\b[^\\n]*(…|\\.\\.\\.)|^Comparing with chance: Horizon is.*/m.exec(document.getElementById("native-${key}")?.innerText || "")?.[0] || ""`;
      await until(`!(${reading})`, 45000);
      const still = await run(reading); check(!still, `${key}: still "${still}"`);
      const seen = await run(`(() => {
        const pane = document.getElementById("native-${key}"); if (!pane) return null;
        const h = pane.querySelector("h2"), lead = pane.querySelector(".lead"), box = e => { const r = e?.getBoundingClientRect(); return r ? Math.round(r.left * 10) / 10 : null; }, s = h && getComputedStyle(h);
        const inside = document.documentElement.scrollWidth <= innerWidth + 1;
        return {frames: pane.querySelectorAll("iframe").length, images: pane.querySelectorAll("img").length, text: pane.innerText, title: h?.innerText, left: [box(h), box(lead)], font: s && s.fontSize + " " + s.fontWeight, first: h?.nextElementSibling === lead,
          lead: lead?.innerText || "", inside, tools: [...pane.querySelectorAll(":scope > .tools button, :scope > .tools select")].filter(e => e.offsetParent).map(e => Math.round(e.getBoundingClientRect().height))};
      })()`);
      if (!seen) { check(false, `${key}: no view`); continue; }
      check(!errors.length, `${key}: script error ${errors[0]}`);
      check(!stale.test(seen.text), `${key}: "${seen.text.match(stale)?.[0]}" is on the page`);
      check(!seen.frames && !seen.images, `${key}: a frozen picture or document is shown`);
      check(seen.first && /\.$/.test(seen.lead) && seen.lead.length <= 130, `${key}: the sentence under the title is missing or too long: ${seen.lead}`);
      check(seen.inside, `${key}: wider than the tab`);
      check(seen.tools.every(h => h === 30), `${key}: controls of ${[...new Set(seen.tools)]} px`);
      const layout = `${seen.left} · ${seen.font}`; layouts.set(layout, [...(layouts.get(layout) || []), key]);
      if (shots) {
        fs.mkdirSync(shots, {recursive: true});
        const {w, h} = await run("({w: innerWidth, h: Math.min(4000, document.documentElement.scrollHeight)})");
        const image = await send("Page.captureScreenshot", {format: "png", captureBeyondViewport: true, clip: {x: 0, y: 0, width: w, height: h, scale: 1}});
        fs.writeFileSync(path.join(shots, key + ".png"), Buffer.from(image.result.data, "base64"));
      }
    }
    check(layouts.size === 1, "views do not share one layout: " + [...layouts].map(([l, k]) => `${l} (${k.length}: ${k.slice(0, 3)})`).join(" | "));

    // Exact figures inside the views, each checked against the chain or against arithmetic.
    const shows = async (key, ...wants) => { await open(key); await sleep(600); const t = (await text("native-" + key)).replace(/\s+/g, " "); for (const want of wants) check(want instanceof RegExp ? want.test(t) : t.includes(want), `${key}: "${want}" is missing`); };
    await shows("exact-records", "150026916074108395669", "150026916074108397151", "1,482");
    await shows("gap-section", "Proved on this computer", "1,481");
    await shows("method", "Every check passes on the 547 gaps.");
    await shows("provenance", "488", "150027151465673676881");
    await shows("fixture-records", "31.90");
    await shows("merit-tail", "59 for", "Near misses average");
    // Retained-list ceiling: what the report declares against what its list keeps, and whose chain it is.
    if (!miner) await shows("cap", Number(field("count_total")).toLocaleString("en-US") + " declared gaps are kept", "earlier test chain", field("genesis").slice(0, 8));
    // Views that compare whole tickets: 29 tickets published nothing more in the last 20 blocks, enough for each of them.
    for (const key of ["extremes-live", "gap-lengths", "residue-maps", "merit-series", "your-gaps", "gap-scale-live", "residue-ring-live", "gap-spacing", "ticket-map", "persistence-diagram"]) {
      await open(key);
      check(await until(`!!document.querySelector("#native-${key} svg[role=img]")`, 30000), `${key}: nothing is drawn from the gaps of the chain`);
    }
    // Published models at 10^30 (Cramér; Kourbatov and Wolf; Visser's formulas for the three conjectures).
    await shows("gap-scale", "4771.7", "4127.1", "3875.8", "4701.6", "4698.3", "4697.3");
    // The ticket registry is cut on the explored range, one bin per ticket, not on the whole 68 to 95-bit domain.
    await open("barcode"); await run(`document.getElementById("barcode-registry")?.click()`);
    check((await run(`document.getElementById("registry-lane")?.innerText || ""`)).includes("150059000000000000000"), "barcode: the registry does not show the explored range");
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
    socket.close();
  } finally {
    child.kill();
    await sleep(800);
    try { fs.rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 400}); } catch {}
  }
  if (failures.length) { console.error(`FAIL number lens tab: ${failures.length} problems\n- ` + failures.join("\n- ")); process.exit(1); }
  console.log(`PASS number lens tab: ${listed.length} views opened in WebView2, all on the figures of the recorded chain, one layout`);
})().catch(error => { console.error("FAIL number lens tab:", error.message); process.exit(1); });
