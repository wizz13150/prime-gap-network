// The movements of the Number Lens in a real browser without a window: the bars that rise after a second reading, the line
// that follows the reading, and a better gap that climbs past the record. The gaps are made up, for the shape only.
// node number_lens_motion_test.cjs <browser> [folder for the pictures]
"use strict";
const {spawn} = require("node:child_process"), fs = require("node:fs"), os = require("node:os"), path = require("node:path"), {pathToFileURL} = require("node:url");
const browser = process.argv[2], shots = process.argv[3], sleep = ms => new Promise(done => setTimeout(done, ms));
const failures = [], check = (ok, text) => { if (!ok) failures.push(text); };
const feed = `(() => {
  let seed = 7; const random = () => (seed = seed * 48271 % 2147483647) / 2147483647, rows = [];
  for (let i = 0; i < 1300; i++) rows.push([1 + Math.floor(i / 5), i % 5 ? "near" : "gold", "ab".repeat(32), String(150000000000000000000n + BigInt(Math.floor(random() * 9e14)) * 2n + 1n), 2 * Math.round((22.4 + 4.6 * random() ** 1.7) * 46.45 / 2)]);
  let generation = 0;
  window.testRead = extra => window.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: ++generation, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: 260}, rows: rows.concat(extra)});
  // The histogram of the lengths: \`k\` makes another reading of the same bins.
  window.testLengths = k => window.pgnLensChannel({channel: "lengths", source: "chain", status: "ready", schema: "PGN_NUMBER_LENS_LENGTHS_V1", gaps: 1300, ln_x: 46.46, worlds: 400, counts: {published_gaps: 1300},
    bins: Array.from({length: 34}, (_, i) => { const g = 120 * Math.exp(-i / 9); return {from: 1040 + 6 * i, to: 1046 + 6 * i, observed: Math.round(g * (1 + .3 * Math.sin(i * 2.1 + k)) * (1 + .1 * k)), granville: g, cramer: g * .94, low: g * .8, high: g * 1.2}; }),
    residues: [0, 1, 2, 3, 4, 5].map(r => ({residue: r, observed: r % 2 ? 0 : [.44, 0, .28 + .02 * k, 0, .28 - .02 * k][r], granville: r % 2 ? 0 : .33, cramer: .166})), six: {}, excess: {}});
  window.testMoves = () => document.getAnimations().filter(a => a.playState === "running" && !(a instanceof CSSAnimation) && !(a instanceof CSSTransition)).length;
})()`;
(async () => {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), "pgn-lens-motion-")), port = 9300 + Math.floor(Math.random() * 600);
  const child = spawn(browser, ["--headless=new", "--disable-gpu", "--no-first-run", "--no-default-browser-check", "--disable-extensions", `--remote-debugging-port=${port}`, "--remote-allow-origins=*", `--user-data-dir=${profile}`, "--window-size=1280,900", "about:blank"], {stdio: "ignore"});
  let socket;
  try {
    let target;
    for (let i = 0; i < 60 && !target; i++) { await sleep(250); try { target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(t => t.type === "page"); } catch {} }
    if (!target) throw Error("the browser did not start");
    socket = new WebSocket(target.webSocketDebuggerUrl); await new Promise((ok, no) => { socket.onopen = ok; socket.onerror = no; });
    let id = 0; const waiting = new Map(), errors = [];
    socket.onmessage = message => {
      const m = JSON.parse(message.data);
      if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
      waiting.get(m.id)?.(m); waiting.delete(m.id);
    };
    const send = (method, params = {}) => new Promise(done => { waiting.set(++id, done); socket.send(JSON.stringify({id, method, params})); });
    const run = async expression => { const {result} = await send("Runtime.evaluate", {expression, returnByValue: true, awaitPromise: true}); if (result.exceptionDetails) throw Error(JSON.stringify(result.exceptionDetails)); return result.result.value; };
    const picture = async (name, clip) => { const {result} = await send("Page.captureScreenshot", {format: "png", ...(clip ? {clip} : {})}); if (shots && name) { fs.mkdirSync(shots, {recursive: true}); fs.writeFileSync(path.join(shots, name + ".png"), Buffer.from(result.data, "base64")); } return result.data; };
    // Every movement stopped at one instant, to look at it.
    const hold = ms => run(`document.getAnimations().forEach(a => { a.pause(); a.currentTime = ${ms}; })`), let_go = () => run("document.getAnimations().forEach(a => a.finish())");
    const calm = on => send("Emulation.setEmulatedMedia", {features: [{name: "prefers-reduced-motion", value: on ? "reduce" : "no-preference"}]});
    const open = async hash => {
      await calm(false);
      await send("Page.navigate", {url: pathToFileURL(path.join(__dirname, "..", "assets", "number-lens.html")).href + "#" + hash});
      await sleep(400);
      for (let i = 0; i < 60 && !await run("document.readyState === 'complete' && typeof pgnLively === 'function'"); i++) await sleep(100);
      await run(feed); await run("scrollTo(0, 0)");
    };
    // What the page works while `ms` go by, and for how many images.
    const work = async ms => {
      const read = async () => Object.fromEntries((await send("Performance.getMetrics")).result.metrics.map(m => [m.name, m.value])), a = await read();
      const images = await run(`new Promise(done => { let n = 0; const end = performance.now() + ${ms}; (function next() { n++; performance.now() < end ? requestAnimationFrame(next) : done(n); })(); })`), b = await read();
      return {images, each: (1000 * (b.TaskDuration - a.TaskDuration) / images).toFixed(2)};
    };
    await send("Runtime.enable"); await send("Page.enable"); await send("Performance.enable");
    const best = ["gold", "cd".repeat(32), "150438268368908818019"];

    // ---- A better gap climbs past the record.
    await open("start");
    await run("testRead([[261, 'near', 'ab'.repeat(32), '150338268368908818019', 1292]])"); await sleep(120);
    check(await run("testMoves()") === 0 && await run("!!document.getElementById('start-race')"), "27A: the first reading moves, or draws nothing");
    await run("testRead([[261, 'near', 'ab'.repeat(32), '150338268368908818019', 1292]])"); await sleep(120);
    check(await run("testMoves()") === 0, "27A: the same gaps read again move");
    await run(`testRead([[261, 'near', 'ab'.repeat(32), '150338268368908818019', 1292], [262, ...${JSON.stringify(best)}, 1328]])`); await sleep(60);
    check(await run("testMoves()") >= 5, "27A: a better gap does not climb");
    check(/1,328/.test(await run("document.getElementById('start-gap').innerText")) && await run("document.querySelector('#start-race .now').textContent") === (1328 / Math.log(1.50438268368908818e20)).toFixed(2), "27A: the numbers are not exact at once");
    await run("document.getElementById('start-race').scrollIntoView({block: 'center'})");
    for (const ms of [240, 780]) { await hold(ms); await picture("27A-" + ms); }
    await let_go(); await sleep(60);
    await picture("27A-end");
    const card = JSON.parse(await run("(({x, y, width, height}) => JSON.stringify({x: x + scrollX, y: y + scrollY, width, height, scale: 1}))(document.getElementById('start-gap').getBoundingClientRect())")), end = await picture("", card);
    await calm(true);
    await run(`testRead([[261, 'near', 'ab'.repeat(32), '150338268368908818019', 1292]])`); await sleep(60);
    await run(`testRead([[261, 'near', 'ab'.repeat(32), '150338268368908818019', 1292], [262, ...${JSON.stringify(best)}, 1328]])`); await sleep(120);
    check(await run("testMoves()") === 0, "27A: moves although fewer animations are asked for");
    check(await picture("", card) === end, "27A: the last image is not the same without the movement");

    // ---- The bars go from their old height to the new one, and a line follows the reading.
    for (const view of ["gap-lengths"]) {
      await open(view);
      await run("testLengths(0)"); await sleep(200);
      check(await run("testMoves()") === 0, "26A: the first reading moves in " + view);
      await run("pgnLensChannel({channel: 'reading', what: 'gaps', busy: true, read: 812, total: 1904})"); await sleep(400);
      check(await run("getComputedStyle(document.querySelector('.pane:not([hidden]) .plate:has(svg[role=\"img\"])')).backgroundSize").then(s => /^42\.6/.test(s)), "26A: the line is not at what was read");
      await run("[...document.querySelectorAll('.pane:not([hidden]) .plate')].find(p => p.querySelector('svg[role=\"img\"]')).scrollIntoView({block: 'start'}); scrollBy(0, -20)");
      await picture("26A-reading-" + view);
      await run("pgnLensChannel({channel: 'reading', what: 'gaps', busy: false})");
      await run("testLengths(1)");
      await sleep(40);
      const moves = await run("testMoves()");
      console.log(view + ": " + moves + " bars move");
      const during = await work(900), rest = (await sleep(1200), await work(900));
      console.log("26A: " + during.images + " images, " + during.each + " ms each; at rest " + rest.each + " ms");
      await run("testLengths(0)"); await sleep(1500); await run("testLengths(1)"); await sleep(40);
      check(moves > 2, "26A: no bar goes from its old height in " + view);
      await hold(420); await picture("26A-rising-" + view);
      await let_go(); await sleep(700);
      check(await run("!document.documentElement.classList.contains('lens-reading') && testMoves() === 0"), "26A: something is left after the movement");
      await picture("26A-end-" + view);
      await run("document.dispatchEvent(new Event('pgn-pin'))"); await sleep(120);
      check(await run("testMoves()") === 0, "26A: a drawing without a new reading moves");
      await calm(true); await run("testLengths(0)"); await sleep(60);
      check(await run("testMoves()") === 0, "26A: moves although fewer animations are asked for");
    }
    check(!errors.length, "script errors: " + errors.slice(0, 3).join(" | "));
  } catch (error) { failures.push(String(error.stack || error)); }
  finally {
    try { socket?.send(JSON.stringify({id: 9999, method: "Browser.close"})); } catch {}
    await sleep(600); if (child.exitCode === null) child.kill();
    await sleep(300); try { fs.rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 200}); } catch {}
  }
  console.log(failures.length ? "FAIL\n" + failures.join("\n") : "PASS number lens motion");
  process.exit(failures.length ? 1 : 0);
})();
