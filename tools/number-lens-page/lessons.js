// Lecons guidees : courtes, pas a pas, sur les donnees reelles de cette chaine. Chaque reponse attendue est calculee ici
// a partir des gaps publies (window.pgnScience.store.chain) ; rien n'est ecrit d'avance, rien n'est invente.
(() => {
  "use strict";
  const sci = window.pgnScience;
  if (!sci) return;
  const E = s => String(s).replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));
  const n0 = v => Number(v).toLocaleString("en-US"), f2 = (v, d = 2) => Number(v).toFixed(d);
  const S = () => sci.store.chain;
  const gaps = () => S().gaps;
  const best = () => gaps().reduce((b, g) => !b || g.merit > b.merit ? g : b, null);
  const pin = () => window.pgnLensPin;
  const pinned = () => pin() && gaps().find(g => g.lower === pin().lower) || null;
  const hashIs = key => location.hash.slice(1) === key;
  const win = id => window.pgnLensChart?.window(id) || null;
  const chosen = id => document.getElementById(id)?.value;
  const sci3 = x => x < 1e6 ? n0(Math.round(x)) : x.toExponential(2).replace("e+", " × 10^");
  const quote = sel => { const t = document.querySelector(sel)?.textContent.trim(); return t ? '<blockquote>' + E(t) + '</blockquote>' : ""; };
  const chain = id => chosen(id + "-source") === undefined || chosen(id + "-source") === "chain" ? true : "Choose “Published on the chain” as the source of this view.";
  const ready = () => S().status === "ready" && gaps().length ? true : S().status === "unavailable" ? "The published gaps are unavailable: " + (S().error || "no answer") + "." : "Reading the published gaps of this chain…";
  const grid = () => ready() === true ? (best().ticket !== null ? true : "Reading the ticket grid of the chain…") : ready();
  // How many published gaps reach each merit, and what the exponential (Cramér) law expects there.
  const reach = m => gaps().filter(g => g.merit >= m).length;
  const law = m => { const e = sci.excess(S()); return e.total * Math.exp(-(m - e.low)); };
  const phi = n => { let r = n; for (let p = 2; p * p <= n; p++) if (n % p === 0) { while (n % p === 0) n /= p; r -= r / p; } if (n > 1) r -= r / n; return r; };
  const level = () => { for (let m = Math.floor(best().merit); m > 0; m--) if (reach(m) >= 8) return m; return 1; };

  // ---- The lessons. A step opens a view, says what to do, watches what the reader does, and may ask one question.
  // check(): true when done, else the sentence that says what is still missing. ask: a typed number (expect, tol) or a choice.
  const lessons = [
    {id: "dot-to-gap", family: "Inspect", title: "From one dot to one gap", minutes: 5, intro: "Find the highest-merit gap of this chain, zoom onto it, open it, and read what chance says about it.",
      steps: [
        {view: "range-atlas", need: grid, check: () => chain("range-atlas"),
          say: () => "Every dot of <b>Gaps by place and merit</b> is a gap published on this chain: its lower prime lies in the ticket on the horizontal axis, and its merit g / ln p is on the vertical axis. Hover the dots, the exact values appear under the chart. <b>What is the highest merit published?</b>",
          ask: {label: "Highest merit (2 decimals)", expect: () => best().merit, tol: 0.01, hint: "Read the highest dot, or the figure “Highest merit” above the chart."},
          after: () => "Merit " + f2(best().merit) + ": a gap of " + n0(best().gap) + " after a prime of " + best().lower.length + " digits. Under the Cramér model a given prime starts a gap that long with probability e<sup>−merit</sup>, about 1 in " + sci3(Math.exp(best().merit)) + "."},
        {view: "range-atlas", need: grid,
          check: () => { const w = win("range-atlas"), t = best().at; if (!w) return "The chart is not on screen yet."; return w.x[0] <= t && t <= w.x[1] && w.x[1] - w.x[0] <= 40 ? true : "The window now runs from ticket " + f2(w.x[0], 1) + " to " + f2(w.x[1], 1) + ". It must contain ticket " + n0(best().ticket) + " and be at most 40 tickets wide."; },
          say: () => "Zoom onto that dot: in the range bar under the chart type ticket <b>" + n0(Math.max(1, best().ticket - 5)) + "</b> to <b>" + n0(best().ticket + 5) + "</b> and press Enter, or hold Shift and drag a box around the dot. Ctrl + wheel also zooms.",
          after: () => "The axes keep their scale: the numbers under the chart are those of the window. “Whole range” brings everything back, and the window you leave is kept for your next visit."},
        {view: "range-atlas", need: grid, check: () => pinned()?.lower === best().lower ? true : "Click the highest dot.",
          say: () => "Click the highest dot. Its detail opens under the chart, and the gap is pinned: every view of the Lens now knows it.",
          after: () => "Rank #1 of " + n0(gaps().length) + " published gaps; p = <code>" + E(best().lower) + "</code>."},
        {view: "ticket-microscope", need: grid, check: () => chain("ticket-microscope"),
          say: () => "The <b>Ticket microscope</b> opens one ticket and every published gap inside it, at its exact place. Take the ticket of your gap, number " + n0(best().ticket) + ". <b>How many gaps does it hold?</b>",
          ask: {label: "Published gaps in this ticket", expect: () => (S().byTicket.get(best().ticket) || []).length, tol: 0, hint: "The figure “Published gaps” above the chart gives it."},
          after: () => "Ticket " + n0(best().ticket) + " holds " + n0((S().byTicket.get(best().ticket) || []).length) + " published gaps. Zoom into the ticket to separate the ones that sit close together."},
      ]},
    {id: "tail-vs-chance", family: "Models & records", title: "Is the tail what chance predicts?", minutes: 6, intro: "Count the gaps above a merit, compare with the exponential law, and read the distance in standard deviations.",
      steps: [
        {view: "merit-tail", need: ready, check: () => gaps().filter(g => !g.gold).length >= 20 ? chain("merit-tail") : "This view needs 20 near misses; the chain has " + n0(gaps().filter(g => !g.gold).length) + " so far.",
          say: () => "<b>Gaps at or above each merit</b> counts the published gaps whose merit reaches each value. For random primes the number above merit m falls like <i>N e<sup>−(m−m₀)</sup></i> (Cramér): the pink line, with a ±2σ band. <b>How many published gaps have a merit of at least " + level() + "?</b>",
          ask: {label: "Gaps with merit ≥ " + "M", expect: () => reach(level()), tol: 0, hint: "Hover the staircase at that merit: the tooltip gives the count."},
          after: () => n0(reach(level())) + " published gaps reach a merit of " + level() + "."},
        {view: "merit-tail", need: ready,
          say: () => "Now the same count according to the exponential law. <b>About how many gaps does it expect at a merit of " + level() + "?</b> Hover the pink line, or compute it from the figures of the view.",
          ask: {label: "Expected number (nearest integer)", expect: () => Math.round(law(level())), tol: 1, hint: "The tooltip of the staircase gives the expected number next to the observed one."},
          after: () => "The law expects " + f2(law(level()), 1) + " there; the chain has " + n0(reach(level())) + "."},
        {view: "merit-tail", need: ready,
          say: () => "The view sums up the distance between the chain and the law in standard deviations. <b>How does it classify it?</b>",
          ask: {choices: ["ordinary", "worth a look", "rare", "check twice"], expect: () => sci.zone(sci.excess(S()).z)},
          after: () => "The view reads: " + quote("#native-merit-tail p.live") + "A distance under 2σ is ordinary; between 2σ and 3σ it deserves a look; beyond 3σ it is rare."},
        {view: "merit-tail", need: ready,
          check: () => { const w = win("merit-tail"); if (!w) return "The chart is not on screen yet."; return w.zoomed && w.x[0] >= level() - 1 ? true : "Show only the merits from " + (level() - 1) + " upwards with the range bar (from " + (level() - 1) + "), and see how few gaps are left."; },
          say: () => "Zoom onto the tail: in the range bar, set the merit to start at <b>" + (level() - 1) + "</b>. The far tail is where a record would show.",
          after: () => "On a logarithmic count each step down in the staircase is one gap; the band is wide where the expected count is small."},
      ]},
    {id: "record-vs-cramer", family: "Models & records", title: "Is the largest gap too large?", minutes: 5, intro: "Place the best gap of the chain against the scales of Cramér and Granville.",
      steps: [
        {view: "gap-scale", need: ready,
          say: () => "Each gold dot is a gap published on the chain, placed by the size of its lower prime (horizontal, in powers of ten) and its length. The dashed curves are the models: the mean gap ln x, Cramér's scale (ln x)², and the refinements. <b>What is g / (ln p)² for the highest-merit gap?</b> Its length is " + n0(best().gap) + " and p has " + best().lower.length + " digits.",
          ask: {label: "g / (ln p)² (4 decimals)", expect: () => best().gap / best().ln ** 2, tol: 0.003, hint: "ln p = ln of the lower prime; ln p is about " + "2.3026 × its number of digits (plus the log of the leading digits)."},
          after: () => "g / (ln p)² = " + f2(best().gap / best().ln ** 2, 4) + ". Cramér's conjecture says it stays below 1 in the limit; the heuristic of Granville gives 2e<sup>−γ</sup> ≈ 1.1229 as the limit superior. Neither is proved, and a handful of digits is far from the limit."},
        {view: "gap-scale", need: ready,
          check: () => { const ids = (window.pgnLensChart?.ids() || []).filter(id => id.startsWith("scale-")), w = ids.length ? win(ids[0]) : null; return w?.zoomed ? true : "Hold Shift and drag a box around the gold dots, or use the range bar."; },
          say: () => "Zoom onto the gold dots: hold Shift and drag a box around them. The dashed curves keep their meaning: only the window changes.",
          after: () => "Hover a gold dot to read its exact gap and merit; click it to pin it."},
      ]},
    {id: "anatomy-of-a-record", family: "Inspect", title: "Anatomy of a record", minutes: 4, intro: "Pick a published gap from the table of records and read its two primes.",
      steps: [
        {view: "exact-records", need: ready, check: () => chain("exact-records") === true ? (pinned() ? true : "Click a row of the table to pin that gap.") : chain("exact-records"),
          say: () => "<b>Exact records</b> lists the published gaps with both primes in full. Sort by merit with the column header, then click the row of the gap you want to study.",
          after: () => "Pinned: gap " + n0(pinned().gap) + ", merit " + f2(pinned().merit) + "."},
        {view: "gap-section-live", need: () => pinned() ? true : "Pin a gap first.",
          say: () => "<b>Anatomy of a gap</b> draws your pinned gap to scale between the two primes that bound it. <b>How many digits has its lower prime p?</b>",
          ask: {label: "Digits of p", expect: () => pinned().lower.length, tol: 0, hint: "Count the digits of the lower prime shown in the view."},
          after: () => "p has " + pinned().lower.length + " digits; q = p + " + n0(pinned().gap) + " has " + String(pinned().q).length + "."},
        {view: "gap-section-live", need: () => pinned() ? true : "Pin a gap first.",
          say: () => "<b>What is ln p, to two decimals?</b> It is the average distance between primes near p, and the unit in which the merit is measured.",
          ask: {label: "ln p (2 decimals)", expect: () => pinned().ln, tol: 0.01, hint: "ln p = d·ln 10 + ln(leading digits), where d counts the digits after the first."},
          after: () => "ln p = " + f2(pinned().ln) + "; merit = " + n0(pinned().gap) + " / " + f2(pinned().ln) + " = " + f2(pinned().merit) + "."},
      ]},
    {id: "back-to-the-block", family: "Source + Export", title: "From a number back to its block", minutes: 4, intro: "Follow a gap from its merit to the block and the coinbase that published it.",
      steps: [
        {view: "provenance", need: ready,
          say: () => "<b>Volume II methodology</b> lists every block Horizon has read, with the Gold gap and the near misses it published. <b>In which block was the highest-merit gap published?</b>",
          ask: {label: "Block height", expect: () => best().height, tol: 0, hint: "The detail of the highest dot in “Gaps by place and merit” gives its block."},
          after: () => "Block " + n0(best().height) + (best().gold ? ", as its Gold gap." : ", as a near miss.")},
        {view: "provenance", need: ready,
          say: () => "<b>How many near misses did that block publish?</b> Count the gaps of block " + n0(best().height) + " that are not Gold.",
          ask: {label: "Near misses of that block", expect: () => gaps().filter(g => g.height === best().height && !g.gold).length, tol: 0, hint: "The table of the view gives one row per block."},
          after: () => n0(gaps().filter(g => g.height === best().height && !g.gold).length) + " near misses, found by the miner of that block and published in its coinbase."},
      ]},
    {id: "two-orders", family: "Compare", title: "Numerical order and chain order", minutes: 3, intro: "Read how the order of the numbers differs from the order in which the chain revealed them.",
      steps: [
        {view: "two-orders-v2", need: () => sci.ticketRows().length ? true : "Waiting for revealed reports…",
          say: () => "<b>Two ranks of each ticket</b> plots, for every revealed report, its rank on the number line against its rank in the chain. <b>If tickets were revealed in numerical order, where would the points lie?</b>",
          ask: {choices: ["on the diagonal", "on a horizontal line", "on a parabola"], expect: () => "on the diagonal"},
          after: () => "Every departure from the diagonal is a ticket revealed out of numerical order. The view says: " + quote("#native-two-orders-v2 p.live")},
      ]},
    {id: "gaps-against-chance", family: "Models & records", title: "Gap lengths against chance", minutes: 3, intro: "Read a histogram of gap lengths against the law that random primes would follow.",
      steps: [
        {view: "gap-lengths",
          say: () => "The <b>Gap length histogram</b> counts how long the largest gaps of each ticket are. Under Cramér's model the gap after a prime p, measured in units of ln p, behaves like a waiting time between random events. <b>Which law does it follow?</b>",
          ask: {choices: ["exponential", "uniform", "normal"], expect: () => "exponential"},
          after: () => "The probability that a gap exceeds m·ln p is about e<sup>−m</sup>: this is why the merit g / ln p is the natural unit, and why the tail of the merits is a straight line on a logarithmic count. The view says: " + quote("#native-gap-lengths p.live")},
        {view: "gap-lengths",
          say: () => "Hover the bars: each one tells its exact count. <b>If a bar stands well above the curve of chance, what does it say?</b>",
          ask: {choices: ["that length is more frequent than chance gives", "that length is impossible", "the sieve made a mistake"], expect: () => "that length is more frequent than chance gives"},
          after: () => "Only a distance of several standard deviations, corrected for the number of lengths looked at, is worth a claim. The Surprise board gathers every verdict of the session under one rule."},
      ]},
    {id: "allowed-residues", family: "Models & records", title: "Which residues can a prime have?", minutes: 3, intro: "Count the classes modulo q in which a large prime can lie, and see how gaps start and end in them.",
      steps: [
        {view: "residue-maps", need: () => chosen("residues-q") ? true : "Waiting for the view…",
          say: () => "A prime larger than q lies in a residue class coprime to q. Pick the modulus you like in the list of the view, then answer for it. <b>How many classes modulo q are allowed?</b> (q is now " + chosen("residues-q") + ".)",
          ask: {label: "Allowed classes", expect: () => phi(Number(chosen("residues-q"))), tol: 0, hint: "Euler's totient φ(q): the count of integers from 1 to q that share no factor with q."},
          after: () => "φ(" + chosen("residues-q") + ") = " + phi(Number(chosen("residues-q"))) + ". An even spread puts 1/φ(q) of the gaps in each class; the map shows where the published gaps actually start and end. The view says: " + quote("#native-residue-maps p.live")},
      ]},
    {id: "hidden-rhythms", family: "Explore", title: "Hidden rhythms along a ticket", minutes: 3, intro: "Read a spectrum: which periods stand out of the noise?",
      steps: [
        {view: "fourier-spectrum",
          say: () => "The <b>Fourier spectrum</b> shows how strong each period is in the density of large gaps along a ticket. On the green line a value of 1 is what noise gives; the dashed line is the highest peak 95 % of shuffled copies reach. <b>Which is true of a peak below the dashed line?</b>",
          ask: {choices: ["it is within what noise gives", "it proves a hidden period", "it is an error"], expect: () => "it is within what noise gives"},
          after: () => "A peak is only worth attention above the dashed line, and only if it survives the correction for looking at many periods. The view says: " + quote("#native-fourier-spectrum p.live")},
      ]},
  ];

  // ---- State: the lesson in progress, and the lessons already finished (kept per chain).
  const kept = () => window.pgnLensKept;
  const st = {lesson: null, i: 0, answered: false, revealed: false, tries: 0, wrong: ""};
  const progress = () => kept()?.get("lessons") || {done: {}};
  const save = patch => { const p = progress(); kept()?.set("lessons", {...p, ...patch}); };
  const card = (() => {
    const a = document.createElement("aside");
    a.id = "lesson-card"; a.className = "lesson"; a.hidden = true; a.setAttribute("aria-label", "Guided lesson");
    (document.getElementById("view-panel") || document.body).before(a);
    return a;
  })();
  const step = () => st.lesson?.steps[st.i];
  const stepState = () => {
    const s = step(), need = s.need ? s.need() : true;
    if (need !== true) return {wait: need, done: false};
    const hint = s.check ? s.check() : true;
    const done = st.revealed || ((hint === true) && (!s.ask || st.answered));
    return {wait: "", hint: hint === true ? "" : hint, done};
  };
  let lastSignature = "";
  function render() {
    const inLessons = document.getElementById("tab-lessons")?.getAttribute("aria-selected") === "true";
    if (!st.lesson) {
      card.hidden = !inLessons;
      if (!inLessons) return;
      const p = progress(), open = p.hubOpen === true, sig = "hub" + JSON.stringify(p.done) + (ready() === true) + open;
      if (sig === lastSignature) return;
      lastSignature = sig;
      const finished = lessons.filter(l => p.done[l.id]).length;
      card.classList.toggle("compact", !open);
      card.innerHTML = '<header><b>Guided lessons</b><span class="steps">' + lessons.length + ' short lessons on the real data of this chain' + (finished ? " · " + finished + " done" : "") + '</span><button type="button" data-lesson="' + (open ? "hub-close" : "hub-open") + '">' + (open ? "Hide the list" : "Show the lessons") + '</button></header>' + (open ? '<ul class="lesson-list">' : '<ul hidden>') + lessons.map(l => '<li><div><b>' + E(l.title) + '</b><span class="tag">' + E(l.family) + ' · ' + l.minutes + ' min</span><p>' + E(l.intro) + '</p></div><button type="button" data-lesson="start" data-id="' + l.id + '">' + (p.done[l.id] ? "Do it again ✓" : "Start") + '</button></li>').join("") + '</ul>';
      return;
    }
    card.hidden = false;
    const s = step(), state = stepState(), onView = hashIs(s.view);
    const sig = JSON.stringify([st.lesson.id, st.i, st.answered, st.revealed, st.wrong, state, onView]);
    if (sig === lastSignature) return;
    lastSignature = sig;
    const typedValue = card.querySelector(".ask input")?.value ?? "", hadFocus = card.querySelector(".ask input") === document.activeElement;
    const ask = s.ask && !state.wait ? (st.answered || st.revealed ? '<p class="ok">✓ ' + (s.ask.choices ? E(s.ask.expect()) : "Answer: " + E(f2(s.ask.expect(), Number.isInteger(s.ask.expect()) ? 0 : 4))) + "</p>" :
      s.ask.choices ? '<div class="choices" role="group" aria-label="Answer">' + s.ask.choices.map(c => '<button type="button" data-lesson="choose" data-value="' + E(c) + '">' + E(c) + "</button>").join("") + "</div>" :
      '<form class="ask"><label>' + E(s.ask.label.replace(/\bM\b/, String(level()))) + ' <input name="a" inputmode="decimal" autocomplete="off" spellcheck="false"></label><button type="submit">Check</button></form>') : "";
    card.innerHTML = '<header><b>Lesson · ' + E(st.lesson.title) + '</b><span class="steps">Step ' + (st.i + 1) + " of " + st.lesson.steps.length + '</span><button type="button" data-lesson="quit">Leave the lesson</button></header>' +
      '<div class="dots" aria-hidden="true">' + st.lesson.steps.map((_, k) => '<i class="' + (k < st.i ? "done" : k === st.i ? "now" : "") + '"></i>').join("") + "</div>" +
      (onView ? "" : '<p class="away">This step uses another view. <button type="button" data-lesson="goto">Go to it</button></p>') +
      '<div class="say">' + (state.wait ? "<p>" + E(state.wait) + "</p>" : s.say()) + "</div>" + ask +
      (st.wrong ? '<p class="wrong" role="status">' + E(st.wrong) + "</p>" : "") +
      (state.hint && !state.wait ? '<p class="hint" role="status">' + E(state.hint) + "</p>" : "") +
      (state.done && s.after ? '<div class="after">' + s.after() + "</div>" : "") +
      '<footer>' + (s.ask || s.check ? '<button type="button" data-lesson="show"' + (state.done || state.wait ? " disabled" : "") + ">Show me</button>" : "") + '<button type="button" data-lesson="next" class="primary"' + (state.done ? "" : " disabled") + ">" + (st.i + 1 === st.lesson.steps.length ? "Finish" : "Next step →") + "</button></footer>";
    const input = card.querySelector(".ask input");
    if (input) { input.value = typedValue; if (hadFocus) input.focus(); }
  }
  function begin(id) {
    st.lesson = lessons.find(l => l.id === id) || null; st.i = 0; st.answered = st.revealed = false; st.tries = 0; st.wrong = ""; lastSignature = "";
    if (st.lesson) { save({at: {id, i: 0}}); open(); }
    render();
  }
  function open() { const s = step(); if (s && !hashIs(s.view)) location.hash = "#" + s.view; }
  function leave() { st.lesson = null; lastSignature = ""; save({at: null}); render(); }
  function advance() {
    if (st.i + 1 >= st.lesson.steps.length) { const p = progress(); save({done: {...p.done, [st.lesson.id]: true}}); leave(); return; }
    st.i++; st.answered = st.revealed = false; st.tries = 0; st.wrong = ""; lastSignature = ""; save({at: {id: st.lesson.id, i: st.i}}); open(); render();
  }
  const accepted = (a, text) => {
    const want = a.expect();
    if (a.choices) return text === want;
    const v = Number(String(text).replace(/[,\s  ]/g, ""));
    return text.trim() !== "" && Number.isFinite(v) && Math.abs(v - want) <= (a.tol ?? 0) + 1e-9;
  };
  const answer = text => {
    const a = step().ask;
    if (accepted(a, text)) { st.answered = true; st.wrong = ""; }
    else { st.tries++; st.wrong = "Not quite" + (a.choices ? "" : " (you typed " + text.trim() + ")") + ". " + (a.hint || "") + (st.tries >= 2 ? " “Show me” gives the answer." : ""); }
    lastSignature = ""; render();
  };
  card.addEventListener("click", ev => {
    const b = ev.target.closest("[data-lesson]");
    if (!b) return;
    const what = b.dataset.lesson;
    if (what === "start") begin(b.dataset.id);
    else if (what === "quit") leave();
    else if (what === "hub-open" || what === "hub-close") { save({hubOpen: what === "hub-open"}); lastSignature = ""; render(); }
    else if (what === "next") advance();
    else if (what === "goto") open();
    else if (what === "show") { st.revealed = true; if (step().ask) st.answered = true; lastSignature = ""; render(); }
    else if (what === "choose") answer(b.dataset.value);
  });
  document.addEventListener("click", ev => { if (ev.target.closest?.("[data-open-lessons]")) { save({hubOpen: true}); lastSignature = ""; document.getElementById("tab-lessons")?.click(); } });
  card.addEventListener("submit", ev => { ev.preventDefault(); answer(new FormData(ev.target).get("a") || ""); });
  // What the reader does is watched: a move, a click, a setting, a new packet.
  const watch = () => { try { render(); } catch (e) { console.warn("lesson", e); } };
  for (const type of ["pointerup", "keyup", "change", "pgn-pin", "hashchange"]) document.addEventListener(type, () => setTimeout(watch, 0), true);
  window.addEventListener("hashchange", () => setTimeout(watch, 0));
  setInterval(() => { if (st.lesson || !card.hidden) watch(); }, 700);
  // A lesson left open at the last visit resumes where it stopped.
  setTimeout(() => { const at = progress().at; if (at && !st.lesson) { st.lesson = lessons.find(l => l.id === at.id) || null; st.i = st.lesson ? Math.min(at.i, st.lesson.steps.length - 1) : 0; } watch(); }, 1500);
  // For the tab test: every expected answer and every closing text must be computable on the data of this chain.
  window.pgnLessons = {
    list: () => lessons.map(l => ({id: l.id, family: l.family, title: l.title, steps: l.steps.length})),
    start: begin, answerNow: text => answer(text), state: () => ({lesson: st.lesson?.id || null, i: st.i, answered: st.answered, done: st.lesson ? stepState().done : false}),
    check: () => lessons.map(l => ({id: l.id, steps: l.steps.map((s, k) => { try { return {k, view: s.view, need: s.need ? s.need() : true, say: !!s.say(), expect: s.ask ? s.ask.expect() : null, after: s.after ? !!s.after() : null}; } catch (e) { return {k, error: String(e.message || e)}; } })})),
  };
})();
