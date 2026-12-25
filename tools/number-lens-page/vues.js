"use strict";
// Views drawn from the gaps published in the blocks of the current chain (channel "published", science/published_gaps.h),
// the revealed reports (window.pgnLive) and the ticket atlas. Every number below comes from one of these packets or is
// recomputed here from them; a view without its data says which source is missing.
(() => {
  const C = {mine: "#5ff0ff", data: "#69efc5", gold: "#ffd479", warm: "#ffad4a", blue: "#7fb8ff", pink: "#ff8fc7", bad: "#ff7b8a", line: "#6c8e8d", grid: "#17343a", plate: "#081b20", quiet: "#163236"};
  const live = window.pgnLive, big = /^(0|[1-9]\d{0,159})$/;
  const store = {chain: {source: "chain", status: "waiting", gaps: []}, own: {source: "own", status: "waiting", gaps: []}};
  const ui = {src: "chain", chosen: false};
  let atlas = null;
  window.pgnScience = {store, ui, ticketRows: () => tickets(), excess: s => excess(s), zone: z => zone(z)};
  const num = v => typeof v === "number" && Number.isFinite(v);
  const n0 = v => fmt.format(v), f2 = v => v.toFixed(2), pct = v => (100 * v).toFixed(1) + " %";
  const plural = (n, one, many = one + "s") => n0(n) + " " + (n === 1 ? one : many);
  const signed = s => (s > 0 ? "+" : s < 0 ? "−" : "") + Math.abs(s).toFixed(1) + " σ";
  const zone = s => Math.abs(s) < 2 ? "ordinary" : Math.abs(s) < 3 ? "worth a look" : Math.abs(s) < 5 ? "rare" : "check twice";
  const lnBig = p => { const s = String(p), k = Math.min(15, s.length); return Math.log(Number(s.slice(0, k))) + (s.length - k) * Math.LN10; };
  const sum = list => list.reduce((s, v) => s + v, 0), mean = list => list.length ? sum(list) / list.length : 0;
  const tokens = items => '<div class="tokens">' + items.map(([v, l]) => "<div><strong>" + esc(v) + "</strong><span>" + esc(l) + "</span></div>").join("") + "</div>";
  const meta = text => '<p class="meta">' + text + "</p>";
  const verdict = text => '<p class="live">' + esc(text) + "</p>";
  const code = p => "<code>" + p + "</code>", spot = p => window.pgnPlaceCode(p);
  // The verdict at the head of a view: one sentence, a tone, three figures. Same cards as the rest of the page.
  const MARK = {above: "▲", chance: "≈", below: "▼", gold: "★", check: "!", note: "●"};
  const WHY = {above: "Above chance", chance: "Like chance", below: "Below chance", gold: "Gold", check: "Look closer", note: "Reading"};
  function banner(id, v) {
    const pane = document.getElementById("native-" + id); if (!pane) return;
    let box = pane.querySelector(":scope > .vb");
    if (!v) { box?.remove(); return; }
    if (!box) { box = document.createElement("section"); box.className = "vb"; box.setAttribute("role", "status"); (pane.querySelector(":scope > .lead") || pane.querySelector("h2")).after(box); }
    box.dataset.tone = v.tone;
    box.innerHTML = '<span class="vb-mark" aria-hidden="true">' + MARK[v.tone] + '</span><div class="vb-text"><p class="vb-kind">' + WHY[v.tone] + '</p><p class="vb-head"' + (v.tip ? ' title="' + esc(v.tip) + '"' : "") + ">" + esc(v.text).replace(/ σ/g, "\u00a0σ") + "</p>" + (v.sub ? '<p class="vb-sub">' + esc(v.sub) + "</p>" : "") + "</div>" +
      (v.facts?.length ? '<div class="vb-facts">' + v.facts.map(([a, b]) => { const first = String(b).split(" · ")[0], label = String(b).length > 44 ? (first.length <= 44 ? first : first.slice(0, 42) + "…") : b; return "<div" + (label !== b ? ' title="' + esc(b) + '"' : "") + "><strong>" + esc(a) + "</strong><span>" + esc(label) + "</span></div>"; }).join("") + "</div>" : "");
  }
  window.pgnVerdict = banner;
  // The views of the Beta 130 scripts: the packets they receive carry their tests (sigmas, corrected zone); the most distant one speaks.
  const STAT = {
    "merit-series": ["merits", {run: "the longest run above the median", window: "the luckiest stretch", lag1: "memory from one range to the next", slope: "drift"}],
    "gap-after-gap": ["consecutive", {forbidden_pairs: "forbidden pairs of gaps", forbidden_triples: "forbidden triplets of gaps", lag1: "memory from one gap to the next", same_gap: "the same gap twice in a row"}],
    "autocorrelation": ["rhythms", {acf: "autocorrelation"}], "recurrence-plot": ["rhythms", {determinism: "recurrence lines against shuffles", determinism_phase: "recurrence lines against the same spectrum"}],
    "ticket-map": ["shapes", {clumpiness: "groups on the map", isolation: "the most isolated range", groups: "the longest-lived group", loops: "the longest-lived loop"}],
    "persistence-diagram": ["shapes", {clumpiness: "groups on the map", isolation: "the most isolated range", groups: "the longest-lived group", loops: "the longest-lived loop"}],
    "gap-spacing": ["spacing", {cv: "the spread of the spacings", short: "short spacings"}]};
  const latest = {}, shownStat = {};
  const earlier = window.pgnLensChannel;
  window.pgnLensChannel = packet => { if (packet?.channel && packet.status === "ready" && packet.stats) latest[packet.channel + "|" + packet.source] = packet; return earlier ? earlier(packet) : false; };
  const dist = c => !Number.isFinite(c?.sigmas) ? "—" : c.at_floor ? "beyond all " + n0(c.worlds || 0) + " replicates" : signed(c.sigmas);
  // Views whose figures are cards in the page itself: the verdict is read off their own cards.
  const cards = pane => [...pane.querySelectorAll(".tokens > div")].map(c => [c.querySelector("strong")?.textContent.trim() || "", c.querySelector("span")?.textContent.trim() || ""]);
  const FROM_CARDS = {
    "your-gaps": pane => { const all = cards(pane), z = all.find(([a, b]) => /σ$/.test(a) && /unusual/i.test(b)); if (!z) return null;
      const zz = Number(z[0].replace("−", "-").replace(/[^-\d.]/g, "")), why = z[1].split(" · ")[1] || zone(zz), big = all.find(([, b]) => /Gap$/i.test(b)) || all[0];
      return {tone: toneOf(zz), text: "The most unusual range is " + z[0].replace(" ", "\u00a0") + " from chance: " + why, sub: z[1].split(" · ")[0] + ". A single range picked among many always looks rare; the figure is already judged as the best of them.", facts: [all.find(([, b]) => /^Tickets$/.test(b)) || all[0], big, z].map(([x, y]) => [x, y.length > 46 ? y.split(" · ")[0] : y])}; },
    "gap-after-gap": pane => { const first = cards(pane)[0]; if (!first || !/%$/.test(first[0])) return null;
      const seen = parseFloat(first[0]), chance = parseFloat((first[1].match(/chance ([\d.]+) %/) || [])[1]); if (!Number.isFinite(chance)) return null;
      return {tone: Math.abs(seen - chance) < 1 ? "chance" : seen < chance ? "below" : "above", text: "Consecutive primes remember each other: " + first[0] + " of them keep their last digit, where chance gives " + chance + " %", sub: "The shuffles of the same residues are far from this figure (see the cards below); this is the bias of consecutive primes known since Lemke Oliver and Soundararajan (2016).", facts: cards(pane).slice(0, 3).map(([x, y]) => [x, y.length > 46 ? y.split(" · ")[0].split(":")[0] : y])}; }};
  const allCards = pane => [...pane.querySelectorAll(".tokens > div")].map(c => [c.querySelector("strong")?.textContent.trim() || "", c.querySelector("span")?.textContent.trim() || ""]);
  const numOf = t => Number(String(t).replace(/,/g, "").replace("−", "-").replace(/[^-\d.]/g, ""));
  FROM_CARDS["residue-maps"] = pane => { const all = allCards(pane), z = all.find(([a]) => /σ$/.test(a)); if (!z) return null;
    const verdictCard = all.find(([a, b]) => /(ordinary|worth a look|rare|check twice)/.test(a) && /correcting/.test(b)), zz = numOf(z[0]), calm = !verdictCard || /ordinary/.test(verdictCard[0]), forbidden = all.find(([, b]) => /forbidden cell/.test(b));
    return {tone: calm ? "chance" : toneOf(zz), text: calm ? "Gaps start and end where the model allows, as chance expects (" + z[0] + ")" : "The gaps leave the model: " + z[0] + ", " + verdictCard[0], sub: (verdictCard ? verdictCard[0].charAt(0).toUpperCase() + verdictCard[0].slice(1) + " " + verdictCard[1] + ". " : "") + "No gap ever falls in a forbidden cell, since the arithmetic forbids it. The map below is drawn for the chosen modulus.", facts: [z, verdictCard || all[0], forbidden || all[1]].map(([x, y]) => [x, y.length > 48 ? y.split(" · ")[0].slice(0, 48) : y])}; };
  FROM_CARDS["jumping-champions"] = pane => { const all = allCards(pane), found = all.find(([, b]) => /^Gaps of 6 found/.test(b)), pred = all.find(([, b]) => /^Gaps of 6 that Hardy/.test(b)), top = all.find(([, b]) => /^Most common gap up to/.test(b)); if (!found || !pred || !top) return null;
    const r = numOf(found[0]) / numOf(pred[0]);
    return {tone: "chance", text: "The most common gap up to " + top[1].replace("Most common gap up to ", "") + " is " + top[0] + ", as Hardy–Littlewood predicts", sub: "The sieve finds " + found[0] + " gaps of 6, " + r.toFixed(2) + " times the " + pred[0] + " the first-order formula gives: the excess is a known lower-order term, not chance. Gap 30 is predicted to take over near 1e36.", facts: [top, found, pred].map(([x, y]) => [x, y.length > 48 ? y.slice(0, 46) + "…" : y])}; };
  FROM_CARDS["folded-territory"] = pane => { const all = allCards(pane), rev = all.find(([, b]) => /^Revealed tickets/.test(b)), last = all.find(([, b]) => /^Last ticket reached/.test(b)), share = all.find(([, b]) => /^Of the tickets up to there/.test(b)), top = all.find(([, b]) => /^Highest value/.test(b)); if (!rev || !last || !share) return null;
    return {tone: "note", text: share[0] + " of the tickets up to ticket " + last[0] + " are revealed: the map shows " + rev[0] + " of them", sub: "Folded at a chosen width, a rhythm along the ranges would appear as a column or a diagonal; dark squares are tickets not revealed yet, not empty ones. Choose a square to open its ticket in the microscope.", facts: [rev, last, top || share].map(([x, y]) => [x, y.length > 40 ? y.slice(0, 38) + "…" : y])}; };
  FROM_CARDS["surprise-board"] = pane => { const rows = [...pane.querySelectorAll("tbody tr")].map(r => [...r.children].map(c => c.textContent.trim())).filter(c => /σ/.test(c[3] || "")); if (!rows.length) return null;
    const zs = rows.map(c => ({z: numOf((c[3].match(/([\d.]+) σ/) || [])[1]), zone: (c[3].split("·")[1] || "").trim(), p: numOf(c[1])})), far = zs.reduce((x, y) => y.z > x.z ? y : x), loud = zs.filter(x => x.zone && x.zone !== "ordinary").length, small = Math.min(...zs.map(x => x.p));
    return {tone: loud ? "check" : "chance", text: loud ? n0(loud) + " of " + n0(zs.length) + " results of this session differ from chance after the correction" : "Nothing differs from chance: " + n0(zs.length) + " results, the largest difference is " + far.z.toFixed(1) + "\u00a0σ once corrected", sub: "Each result alone looks further away; corrected together for the number of looks (Holm), they agree with chance again. The more views you open, the more looks there are to correct.", facts: [[n0(zs.length), "Results compared"], [far.z.toFixed(1) + " σ", "Furthest, corrected"], ["p = " + small.toPrecision(2), "Smallest p, before the correction"]]}; };
  FROM_CARDS["disclosure-span-v2"] = pane => { const all = allCards(pane), t = all.find(([, b]) => b === "Tickets"), bl = all.find(([, b]) => b === "Blocks"), won = all.find(([, b]) => /^Tickets that won a block/.test(b)), per = all.find(([, b]) => /^Tickets per block/.test(b)); if (!t || !bl || !won || !per) return null;
    return {tone: "note", text: t[0] + " tickets were revealed over " + bl[0] + " blocks, " + per[0] + " per block; " + won[0] + " of them won a block", sub: "Each dot is a ticket: its place on the number line across, the block that revealed it upwards. A gold ring marks a ticket that won its block.", facts: [t, bl, won]}; };
  FROM_CARDS["residue-flows"] = pane => { const all = allCards(pane), gaps = all.find(([, b]) => b === "Published gaps"), paths = all.find(([, b]) => /^Different paths/.test(b)), classes = all.find(([, b]) => /^Classes a prime can take/.test(b)), common = all.find(([, b]) => /^Most common path/.test(b)); if (!gaps || !paths || !common) return null;
    const count = (common[1].match(/(\d+) gaps/) || [])[1];
    return {tone: "note", text: "The most common path is " + common[0] + ": " + count + " of " + gaps[0] + " gaps follow it", sub: "From the residue of the first prime, through the gap, to the residue of the next prime. " + paths[0] + " different paths are taken among the " + (classes ? classes[0] : "allowed") + " classes a prime can take; arithmetic forbids the others.", facts: [gaps, paths, common].map(([x, y]) => [x, y.length > 40 ? y.slice(0, 38) + "…" : y])}; };
  // Views of the base scripts whose figures are cards: the verdict is read off the cards (a card is found by its label).
  const card = (pane, re) => allCards(pane).find(([, b]) => re.test(b));
  const line0 = pane => (pane.innerText || "").replace(/\s+/g, " ").trim();
  const sigmaOf = t => { const m = /(at least |≤ |≥ )?([+−-]\d+(?:\.\d+)?)\s*σ/.exec(t || ""); return m ? {z: Number(m[2].replace("−", "-")), floor: !!m[1]} : null; };
  FROM_CARDS["barcode"] = pane => { const r = card(pane, /^Revealed reports/), c = card(pane, /^Of the span/), t = card(pane, /^Current chain tip/), u = card(pane, /^Listed, still under audit/); if (!r || !c) return null;
    return {tone: "note", text: r[0] + " revealed reports cover " + c[0].replace(/(\d)%/, "$1 %") + " of the span between the first and the last", sub: "A blank on the ribbon only means that no revealed report covers that stretch; it does not mean that nothing was searched there. Choose a report to read its audits.", facts: [r, c, t || u].filter(Boolean)}; };
  FROM_CARDS["fingerprint-live"] = pane => { const s = card(pane, /^Strongest distance against chance/), n = card(pane, /^Distances beyond chance after/), r = card(pane, /^Revealed tickets shown/), p = card(pane, /^Overall share revealed/); if (!s || !n || !r) return null;
    const z = sigmaOf(s[0]), k = (/k = (\d+)/.exec(s[0]) || [])[1], looks = (/after (\d+) looks/.exec(n[1]) || [])[1], out = numOf(n[0]);
    return {tone: !out ? "chance" : "above", text: !out ? "Revealed tickets come back at every distance as often as chance allows" : "Revealed tickets are not spread evenly: " + n0(out) + " of " + looks + " distances are beyond chance (k = " + k + ", " + (z ? signed(z.z) : "") + ")", sub: "Each distance k is compared with chance after correcting for the " + looks + " distances looked at. It describes which tickets were revealed, not the gaps between primes.", facts: [[s[0], "Strongest distance against chance"], [n0(out), "Distances beyond chance after correction"], p || r]}; };
  FROM_CARDS["disclosure-span"] = pane => { const a = card(pane, /^Largest break against chance/), b = card(pane, /^Number of breaks against chance/), r = card(pane, /^Revealed reports/), v = card(pane, /^Of the span covered/); if (!a || !b) return null;
    const za = sigmaOf(a[0]), zb = sigmaOf(b[0]), far = Math.max(Math.abs(za?.z ?? 0), Math.abs(zb?.z ?? 0)), tone = far >= 2 ? "above" : "chance";
    const parts = [za && Math.abs(za.z) >= 2 ? (za.z > 0 ? "a larger" : "a smaller") + " largest break (" + signed(za.z) + ")" : "", zb && Math.abs(zb.z) >= 2 ? (zb.z > 0 ? "more" : "fewer") + " breaks (" + (zb.floor ? "≤ " : "") + signed(zb.z) + ")" : ""].filter(Boolean);
    return {tone, text: tone === "chance" ? "Revealed reports leave breaks as random placements would" : "Revealed reports leave " + parts.join(" and ") + " than random placements", sub: "Both distances are measured against random placements and corrected for the 2 checks. A blank only means that no revealed report covers that stretch.", facts: [a, b, r || v]}; };
  FROM_CARDS["extremes-live"] = pane => { const t = card(pane, /^Ranges used/), g = card(pane, /^Gaps used at r/), e = card(pane, /^Revealed tickets with/), line = line0(pane); if (!t || !g) return null;
    const few = /Fewer than 50 tickets/.test(line);
    return {tone: "note", text: few ? "Only " + t[0] + " tickets: too few to estimate the shape of the extreme-value law (50 are needed)" : t[0] + " tickets give " + g[0] + " largest gaps to compare with the Gumbel law", sub: "The largest gaps of each range are compared with the Gumbel law that random models predict." + (e ? " " + e[0] + " revealed tickets have no published gap yet and cannot be used." : ""), facts: [t, g, card(pane, /^Left out/) || card(pane, /^Published gaps/)].filter(Boolean)}; };
  FROM_CARDS["fixture-records"] = pane => { const m = card(pane, /^Record merit/), k = card(pane, /^Times the record was broken/), l = card(pane, /^Block of the last record/), p = card(pane, /^Gaps published/); if (!m || !k) return null;
    return {tone: "gold", text: "The record merit is " + m[0] + ": broken " + k[0] + " times" + (l ? ", last at block " + l[0] : ""), sub: "Records are read block after block from the gaps published on the chain. A record that falls often early and rarely later is what chance predicts for a growing sample.", facts: [m, k, l || p].filter(Boolean)}; };
  FROM_CARDS["two-orders"] = pane => { const r = card(pane, /^Rank correlation/), s = card(pane, /^Against chance/), w = card(pane, /^95% of random/), n = card(pane, /^Reports drawn/); if (!r || !s) return null;
    const z = sigmaOf(s[0]), rho = numOf(r[0]), tone = z && z.z >= 2 ? "above" : z && z.z <= -2 ? "below" : "chance";
    return {tone, text: tone === "chance" ? "Number-line order and chain order are as unrelated as chance gives (ρ = " + rho.toFixed(2) + ")" : "Reports were revealed " + (rho > 0 ? "closer to" : "further from") + " number-line order than chance would give (ρ = " + rho.toFixed(2) + ", " + (z.floor ? "at least " : "") + signed(z.z) + ")", sub: "Spearman rank correlation between the position of each report on the number line and its rank in the chain, against random replicates.", facts: [r, s, w || n].filter(Boolean)}; };
  FROM_CARDS["delays"] = pane => { const n = card(pane, /^Settled reports/), med = card(pane, /^Median delay/), long = card(pane, /^Longest delay/), tenth = card(pane, /^9 in 10/), u = card(pane, /^Still under audit/); if (!n || !long) return null;
    const zero = numOf(long[0]) === 0;
    return {tone: "note", text: zero ? "Every one of " + n[0] + " reports was settled in the block that registered it" : "Half of the reports settle within " + (med ? med[0] : "?") + " blocks; the longest waited " + long[0], sub: "The delay is the number of blocks between the registration of a report and the settlement of its two audits.", facts: [n, med || long, long].filter(Boolean)}; };
  FROM_CARDS["delays-v2"] = pane => { const n = card(pane, /^Tickets$/), long = card(pane, /^Longest audit/), most = card(pane, /^Most tickets under audit/), now = card(pane, /^Under audit now/); if (!n || !long) return null;
    const zero = numOf(long[0]) === 0 && (!now || numOf(now[0]) === 0);
    return {tone: "note", text: zero ? "No ticket waited for its audits: all " + n[0] + " settled in the block that registered them" : "The longest audit took " + long[0] + " blocks, and " + (most ? most[0] : "?") + " tickets were under audit at once", sub: "One bar per ticket, from the block of its registration to the block where its audits settled.", facts: [n, long, now || most].filter(Boolean)}; };
  FROM_CARDS["matrix-live"] = pane => { const n = card(pane, /^Revealed reports/), w = card(pane, /^Whole table against chance/), c = card(pane, /^Cells beyond chance/), b = card(pane, /^Bands/); if (!w || !c) return null;
    const z = sigmaOf(w[0]), looks = (/after (\d+) looks/.exec(c[1]) || [])[1], tone = z && z.z >= 2 ? "above" : z && z.z <= -2 ? "below" : "chance";
    return {tone, text: tone === "chance" ? "Where a report sits and when it was registered are unrelated, as chance gives" : tone === "below" ? "Reports are spread over place and time more evenly than chance gives (" + signed(z.z) + ")" : "Where a report sits on the number line and when it was registered are related beyond chance (" + (z.floor ? "at least " : "") + signed(z.z) + ")", sub: numOf(c[0]) + " of " + looks + " cells stay beyond chance after correcting for the " + looks + " looks. A relation between place and time says how tickets were registered, not a property of primes.", facts: [n, w, c].filter(Boolean)}; };
  FROM_CARDS["three-gaps"] = pane => { const t = card(pane, /^Triplets of gaps/), f = card(pane, /^Real triplets in a forbidden plane/), sh = /shuffled gaps: about ([\d,]+)/.exec(f?.[1] || ""), third = allCards(pane)[2]; if (!t || !f) return null;
    return {tone: "note", text: numOf(f[0]) === 0 ? "No triplet of gaps falls in a forbidden plane" + (sh ? ", where shuffled gaps would put about " + sh[1] : "") : f[0] + " triplets fall in a forbidden plane", sub: "Arithmetic forbids some cells of three consecutive gaps modulo 3; real primes keep out of them exactly, shuffled gaps do not. The bias inside the allowed cells is drawn below.", facts: [[t[0], "Triplets of gaps in this window"], [f[0], "In a forbidden plane"], third ? (/all (\d+)/.test(third[0]) ? ["all " + /all (\d+)/.exec(third[0])[1], "Shuffles beaten"] : third) : f]}; };
  FROM_CARDS["gap-section-live"] = pane => { const len = card(pane, /^Gap length/), mer = card(pane, /^Merit/), sv = card(pane, /^Survivors of the small sieve/), ex = card(pane, /^Expected on average/); if (!len || !sv || !ex) return null;
    return {tone: "note", text: "The gap of " + len[0] + " holds " + sv[0] + " survivors of the small sieve, where " + ex[0] + " are expected on average", sub: "Survivors are the integers of the gap that no small prime divides: the others are composite for an obvious reason. Blue marks them on the picture.", facts: [len, mer, sv].filter(Boolean)}; };
  FROM_CARDS["gap-scale-live"] = pane => { const r = card(pane, /^Largest gap \/ \(ln p\)/), m = card(pane, /^Largest merit/), t = card(pane, /^Tickets on the chain/); if (!r || !m) return null;
    return {tone: numOf(r[0]) < 1 ? "chance" : "above", text: numOf(r[0]) < 1 ? "The largest gap stays under the Cramér scale: " + Math.round(100 * numOf(r[0])) + " % of (ln p)²" : "The largest gap passes the Cramér scale: " + Math.round(100 * numOf(r[0])) + " % of (ln p)²", sub: "The largest gap of each range is drawn against the average gap, the Cramér scale (ln p)² and the Granville scale. The three lines are formulas; the points are exact gaps.", facts: [r, m, t].filter(Boolean)}; };
  FROM_CARDS["residue-ring-live"] = pane => { const n = card(pane, /^Large gaps counted/), e = card(pane, /^Residues where a gap ends/), p = card(pane, /^Different start/); if (!n || !e) return null;
    const q = Number((/modulo (\d+)/.exec(line0(pane)) || [])[1]), phi = q > 1 ? (() => { let c = 0; for (let k = 1; k <= q; k++) { let a = k, b = q; while (b) [a, b] = [b, a % b]; if (a === 1) c++; } return c; })() : 0, ends = Number((/^(\d+)/.exec(e[0].replace(/,/g, "")) || [])[1]);
    return {tone: "note", text: q && ends === phi ? "Gaps end in all " + phi + " residues allowed modulo " + q + " and in none of the " + (q - phi) + " others, as arithmetic requires" : n[0] + " large gaps end in " + e[0] + " residues modulo " + (q || "q"), sub: "Past the prime 5, a prime keeps to the residues that share no factor with " + (q || "the modulus") + ". The ring only places the exact counts.", facts: [n, e, p].filter(Boolean)}; };
  FROM_CARDS["exact-records-live"] = pane => { const m = card(pane, /^Best merit/), l = card(pane, /^Longest gap/), t = card(pane, /^Tickets on the chain/); if (!m || !l) return null;
    return {tone: "gold", text: "The best gap of the chain is " + l[0] + ", merit " + m[0].replace(/0$/, ""), sub: "The largest gap of each of the " + (t ? t[0] : "") + " tickets is ranked with both primes in full: q = p + Δ, exact.", facts: [m, l, t].filter(Boolean)}; };
  const seenCards = {};
  setInterval(() => {
    const here = location.hash.slice(1), paneHere = document.getElementById("native-" + here);
    if (FROM_CARDS[here] && paneHere && !paneHere.hidden) { const tiles = paneHere.querySelector(".tokens, tbody tr"), sig = tiles ? [...paneHere.querySelectorAll(".tokens, tbody")].map(t => t.innerText).join("|").slice(0, 600) : ""; if (sig && (seenCards[here] !== sig || !paneHere.querySelector(":scope > .vb"))) { seenCards[here] = sig; banner(here, FROM_CARDS[here](paneHere)); } return; }
    const id = here, spec = STAT[id], pane = paneHere;
    if (!spec || !pane || pane.hidden) return;
    const want = pane.querySelector(":scope > .tools select")?.value, list = Object.entries(latest).filter(([k]) => k.startsWith(spec[0] + "|")), pick = (want && latest[spec[0] + "|" + want]) || list.map(x => x[1]).at(-1);
    const sig = pick ? spec[0] + pick.source + (pick.tickets ?? pick.gaps ?? "") + Object.keys(pick.stats).join() : "";
    if (shownStat[id] === sig && pane.querySelector(":scope > .vb")) return; shownStat[id] = sig;
    if (!pick) { banner(id, null); return; }
    const found = Object.entries(spec[1]).map(([k, name]) => [name, pick.stats[k]]).filter(([, c]) => Number.isFinite(c?.sigmas)); if (!found.length) { banner(id, null); return; }
    const [name, far] = found.reduce((x, y) => Math.abs(y[1].sigmas) > Math.abs(x[1].sigmas) ? y : x), zoneOf = (far.adjusted_zone || far.zone || "ordinary"), calm = zoneOf === "ordinary", read = pick.tickets ?? pick.gaps ?? pick.count;
    banner(id, {tone: calm ? "chance" : "check", text: calm ? "Nothing here leaves chance: the furthest of " + found.length + " looks, " + name + ", is " + dist(far) : name.charAt(0).toUpperCase() + name.slice(1) + (zoneOf === "worth a look" ? ": worth a look, " : " stands out, ") + dist(far) + " from chance" + (zoneOf === "worth a look" ? "" : ", " + zoneOf),
      sub: "Each distance is measured against shuffled replicates and corrected for the " + found.length + " look" + (found.length > 1 ? "s" : "") + " of this view. Under 2 σ is ordinary; at 5 σ, look for a mistake first.",
      facts: [[dist(far), "Furthest from chance"], [zoneOf, "After correction"], ...(Number.isFinite(read) ? [[n0(read), "Read"]] : [])]});
  }, 120);
  const toneOf = z => !Number.isFinite(z) ? "note" : z >= 2 ? "above" : z <= -2 ? "below" : "chance";
  const ours = s => s.source === "own" ? "Your" : "Our";
  let wanted = null;   // a view may leave its verdict here while it draws
  const keys = list => '<div class="keys">' + list.map(([c, t]) => '<span><i style="--swatch:' + c + '"></i>' + esc(t) + "</span>").join("") + "</div>";
  // A fixed seed: the same data give the same shuffled worlds on every computer.
  const random = seed => () => { seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };
  const shuffle = (list, rnd) => { const a = [...list]; for (let i = a.length - 1; i > 0; i--) { const j = Math.floor(rnd() * (i + 1)); [a[i], a[j]] = [a[j], a[i]]; } return a; };
  const correlation = (x, y) => { const mx = mean(x), my = mean(y); let a = 0, b = 0, c = 0; for (let i = 0; i < x.length; i++) { a += (x[i] - mx) * (y[i] - my); b += (x[i] - mx) ** 2; c += (y[i] - my) ** 2; } return b && c ? a / Math.sqrt(b * c) : 0; };
  const lnFact = n => { let s = 0; for (let i = 2; i <= n; i++) s += Math.log(i); return s; };
  const poisson = (k, m) => m > 0 ? Math.exp(k * Math.log(m) - m - lnFact(k)) : k ? 0 : 1;

  // ---- Packets.
  function accept(packet) {
    const s = store[packet.source];
    if (!s || typeof packet.status !== "string") return false;
    if (packet.status !== "ready") {
      if (packet.status === "loading" && s.status === "ready") s.loading = true;
      else { s.status = packet.status; s.error = typeof packet.error === "string" ? packet.error.slice(0, 300) : ""; s.gaps = []; s.meta = null; }
      return true;
    }
    const {generation, page, pages, rows} = packet;
    if (!Number.isInteger(generation) || !Number.isInteger(page) || !Number.isInteger(pages) || pages < 1 || pages > 2000 || page < 0 || page >= pages || !Array.isArray(rows)) return false;
    if (s.pending?.generation !== generation) s.pending = {generation, pages, got: new Map()};
    s.pending.got.set(page, packet);
    if (s.pending.got.size !== s.pending.pages) return true;
    const gaps = [];
    for (let i = 0; i < pages; i++) for (const row of s.pending.got.get(i).rows) {
      const [height, kind, request, lower, gap] = row;
      if (!Number.isInteger(height) || typeof lower !== "string" || !big.test(lower) || !Number.isSafeInteger(gap) || gap < 1) continue;
      const p = BigInt(lower), ln = lnBig(lower);
      gaps.push({height, gold: kind === "gold", own: kind === "own", request: String(request), lower, p, q: p + BigInt(gap), gap, ln, merit: gap / ln});
    }
    Object.assign(s, {status: "ready", loading: false, error: "", gaps, meta: s.pending.got.get(0).meta || {}, pending: null});
    place(s);
    return true;
  }
  const grid = () => {
    const m = live.meta;
    return live.status === "ready" && m && big.test(m.range_origin || "") && /^[1-9]\d*$/.test(m.ticket_width || "") ? {o: BigInt(m.range_origin), w: BigInt(m.ticket_width)} : null;
  };
  // Ticket number and place inside the range, from the exact grid of the chain.
  function place(s) {
    const g = grid();
    for (const gap of s.gaps) {
      gap.ticket = g && gap.p >= g.o ? Number((gap.p - g.o) / g.w) + 1 : null;
      gap.at = gap.ticket === null ? null : gap.ticket + Number((gap.p - g.o) % g.w * 1000000n / g.w) / 1000000;
    }
    s.byTicket = new Map(); s.sample = null;
    for (const gap of s.gaps) if (gap.ticket !== null) { if (!s.byTicket.has(gap.ticket)) s.byTicket.set(gap.ticket, []); s.byTicket.get(gap.ticket).push(gap); }
  }
  // One row per ticket with a revealed report, joined to its published gaps.
  function tickets() {
    const g = grid();
    if (!g) return [];
    const s = store.chain;
    return live.rows.map(row => {
      const t = Number((row.a - g.o) / g.w) + 1, gaps = s.byTicket?.get(t) || [];
      return {t, row, gaps, gold: gaps.find(x => x.gold) || null, near: gaps.filter(x => !x.gold)};
    });
  }
  // Tickets whose full list of near misses is on chain: the only ones whose gap count is complete above the floor.
  const complete = s => s.source === "own" ? [...s.byTicket.entries()] : [...s.byTicket.entries()].filter(([, gaps]) => gaps.some(g => !g.gold));
  // What can be compared with chance. On the chain, a ticket enters the list because it won a block, so its Gold gaps are too
  // many by construction; its near misses are complete between the floor and the lowest Gold merit. A report of this
  // computer keeps its 100 largest gaps: it is complete above the smallest of them.
  function sample(s) {
    if (s.sample) return s.sample;
    const own = s.source === "own", near = own ? s.gaps : s.gaps.filter(g => !g.gold), golds = s.gaps.filter(g => g.gold);
    const low = own ? Math.max(0, ...[...s.byTicket.values()].map(l => l.length >= 100 ? Math.min(...l.map(g => g.merit)) : 0)) || Math.min(...s.gaps.map(g => g.merit)) : near.reduce((m, g) => Math.min(m, g.merit), Infinity);
    const high = own ? Infinity : golds.reduce((m, g) => Math.min(m, g.merit), Infinity), gaps = near.filter(g => g.merit >= low && g.merit < high), half = gaps.length ? 1 / mean(gaps.map(g => g.ln)) : 0;
    const by = new Map(complete(s).map(([t]) => [t, []])); for (const g of gaps) by.get(g.ticket)?.push(g);
    return s.sample = {gaps, low: low - half, high: high - half, golds, by: [...by.entries()].sort((a, b) => a[0] - b[0])};
  }
  // Mean excess over the floor, against the exponential law of random primes cut at the Gold threshold.
  function excess(s) {
    const {gaps, low, high} = sample(s), c = high - low, cutLaw = Number.isFinite(c), m = mean(gaps.map(g => g.merit)) - low, want = cutLaw ? 1 - c / Math.expm1(c) : 1, sd = cutLaw ? Math.sqrt(1 - c * c * Math.exp(c) / Math.expm1(c) ** 2) : 1;
    return {n: gaps.length, seen: m, want, z: (m - want) / sd * Math.sqrt(gaps.length), total: gaps.length / (cutLaw ? -Math.expm1(-c) : 1), low, high};
  }
  const floor = s => s.gaps.reduce((m, g) => Math.min(m, g.merit), Infinity);
  const best = s => s.gaps.reduce((b, g) => !b || g.merit > b.merit ? g : b, null);

  // ---- One chart for every view: the same axes, zoom, pan, tooltip and pin.
  const charts = {}, zooms = {};
  const L = 62, RIGHT = 18, TOP = 16, BOTTOM = 42, WIDE = 980;
  const sup = n => String(n).replace(/[-0-9]/g, c => "⁻⁰¹²³⁴⁵⁶⁷⁸⁹"["-0123456789".indexOf(c)]);
  // On a log axis less than about a decade wide, the marks fall on round numbers: 1.502e20, 1.504e20.
  const marks = (a, b, count, whole, log) => log && b - a < .8 ? steps(10 ** a, 10 ** b, count, false).map(v => Math.log10(v)) : steps(a, b, count, whole);
  function steps(a, b, count, whole) {
    const raw = (b - a) / count, power = 10 ** Math.floor(Math.log10(raw)), unit = [1, 2, 5, 10].find(m => m * power >= raw) * power;
    const step = whole ? Math.max(1, Math.round(unit)) : unit, out = [];
    for (let v = Math.ceil(a / step - 1e-9) * step; v <= b + step * 1e-9; v += step) out.push(Math.abs(v) < step * 1e-9 ? 0 : v);
    return out;
  }
  const label = (v, f) => f ? f(v) : Math.abs(v) >= 1000 || Number.isInteger(v) ? n0(Math.round(v * 1000) / 1000) : String(Number(v.toPrecision(4)));
  // Settings kept from one opening to the next, per chain; they never leave this computer.
  const chainId = () => (live.meta && live.meta.genesis) || window.pgnChainId || store.chain.meta?.genesis || "";
  const kept = {
    name: key => { const c = chainId(); return /^[0-9a-f]{64}$/.test(c) ? "pgn-lens-ui:" + c + ":" + key : ""; },
    get(key) { try { const n = kept.name(key); return n ? JSON.parse(localStorage.getItem(n)) : null; } catch { return null; } },
    set(key, value) { try { const n = kept.name(key); if (n) { if (value === null || value === undefined) localStorage.removeItem(n); else localStorage.setItem(n, JSON.stringify(value)); } } catch { /* the view still works for this opening */ } },
  };
  window.pgnLensKept = kept;
  const finite2 = r => Array.isArray(r) && r.length === 2 && num(r[0]) && num(r[1]) && r[1] > r[0];
  const keeping = {};
  const touched = id => { clearTimeout(keeping[id]); keeping[id] = setTimeout(() => { const z = zooms[id]; kept.set("zoom:" + id, z ? {x: z.x, y: z.y} : null); }, 250); };
  // The window of the last opening comes back when it still lies inside the data.
  function restoreZoom(id) {
    const o = charts[id], base = o.x + "|" + o.y;
    if (zooms[id]?.base === base) return;
    const s = kept.get("zoom:" + id);
    if (!finite2(s?.x) || !finite2(s?.y)) return;
    const fit = (want, full) => { const size = Math.min(full[1] - full[0], want[1] - want[0]), a = Math.max(full[0], Math.min(full[1] - size, want[0])); return [a, a + size]; };
    const x = fit(s.x, o.x), y = fit(s.y, o.y);
    if (x[1] - x[0] < (o.x[1] - o.x[0]) * 0.999 || y[1] - y[0] < (o.y[1] - o.y[0]) * 0.999) zooms[id] = {base, x, y};
  }
  // A chart may carry its chance model: o.chance = {draw(X, Y, d), note()}; the box stays ticked until the reader unticks it.
  const chanceOn = id => kept.get("chance:" + id) !== false;
  document.addEventListener("change", ev => { const b = ev.target.closest?.("[data-chance]"); if (b) { kept.set("chance:" + b.dataset.chance, b.checked); paint(b.dataset.chance); } });
  const field = (name, text) => '<label>' + text + '<input name="' + name + '" inputmode="decimal" autocomplete="off" spellcheck="false"></label>';
  function chart(id, o) {
    charts[id] = {h: 300, w: WIDE, pts: [], ...o}; charts[id].h = Math.round(charts[id].h * (o.w && o.w < WIDE ? 1.25 : 1.3));
    if (charts[id].pts.some(p => p.gap && mine(p.gap)) && o.keys) charts[id].keys = [...o.keys, [C.mine, "Found on this computer, ringed"]];
    restoreZoom(id);
    return '<section class="plate" data-plate="' + id + '"><div class="plate-head"><h3>' + esc(o.title) + '</h3>' + (o.chance ? '<label class="chance"><input type="checkbox" data-chance="' + id + '"' + (chanceOn(id) ? " checked" : "") + '> Compare with chance</label>' : "") + '<button type="button" data-enlarge aria-pressed="false">Enlarge</button></div><div class="svg-tools zoom" role="group" aria-label="Zoom the chart">' +
      '<button type="button" data-zoom="left" aria-label="Move left">←</button><button type="button" data-zoom="right" aria-label="Move right">→</button>' +
      '<button type="button" data-zoom="up" aria-label="Move up">↑</button><button type="button" data-zoom="down" aria-label="Move down">↓</button>' +
      '<button type="button" data-zoom="out" aria-label="Zoom out">−</button><button type="button" data-zoom="in" aria-label="Zoom in">+</button><button type="button" data-zoom="all">Show all</button>' +
      '<span class="state">Showing everything</span><span class="hint">Click, then the wheel zooms · drag moves · Shift + drag zooms into a box · double-click shows everything</span></div>' +
      '<div class="range" data-range="' + id + '" role="group" aria-label="Choose the window shown"><span class="axis-name">' + esc(o.xl) + '</span>' + field("x0", "from") + field("x1", "to") +
      '<span class="axis-name">' + esc(o.yl) + '</span>' + field("y0", "from") + field("y1", "to") + '<button type="button" data-range-apply>Show this window</button><span class="count" aria-live="polite"></span><p class="range-error" role="alert" hidden></p></div>' +
      '<div class="viz-scroll medium"><svg data-chart="' + id + '" tabindex="0" viewBox="0 0 ' + charts[id].w + " " + charts[id].h + '" role="img" aria-label="' + esc(o.title) + '. Arrow keys move, plus and minus zoom, zero shows everything."></svg></div>' +
      '<div class="plate-foot">' + (charts[id].keys ? keys(charts[id].keys) : "") + '<p class="readout" aria-hidden="true"></p><p class="tip" hidden></p><p class="chance-note" hidden></p><div class="detail" hidden></div>' +
      '<p class="meta hint">Click a point for its detail. The window is kept for your next visit.</p></div></section>';
  }
  function frame(id) {
    const o = charts[id], z = zooms[id], d = z && z.base === o.x + "|" + o.y ? z : {x: [...o.x], y: [...o.y]};
    const X = v => L + (v - d.x[0]) / (d.x[1] - d.x[0]) * (o.w - L - RIGHT), Y = v => o.h - BOTTOM - (v - d.y[0]) / (d.y[1] - d.y[0]) * (o.h - TOP - BOTTOM);
    return {o, d, X, Y};
  }
  // From a place in the picture back to the numbers of the axes.
  const toData = (id, [x, y]) => {
    const {o, d} = frame(id);
    return [d.x[0] + (x - L) / (o.w - L - RIGHT) * (d.x[1] - d.x[0]), d.y[0] + (o.h - BOTTOM - y) / (o.h - TOP - BOTTOM) * (d.y[1] - d.y[0])];
  };
  const typed = v => Number(v.toPrecision(8)).toString();
  // 10 to the power v as Robert writes it, 1.5e20, with the figures a window of this many decades needs.
  const figures = width => Math.max(1, Math.min(8, 1 + Math.ceil(-Math.log10(Math.max(1e-9, 10 ** Math.min(width, 1) - 1)))));
  const tenth = (v, width) => { let e = Math.floor(v + 1e-9), m = (10 ** (v - e)).toFixed(figures(width)); if (Number(m) >= 10) { m = "1"; e++; } return String(Number(m)) + "e" + e; };
  const windowY = id => { const {d} = frame(id); return d.y[1] - d.y[0]; };
  const windowOf = id => { const {d} = frame(id); return d.x[1] - d.x[0]; };
  const sci = x => x < 1e6 ? n0(Math.round(x)) : x.toExponential(2).replace(/\.?0*e\+/, "e");
  // Everything the page knows about one gap, from the exact primes that bound it.
  function detail(g) {
    const s = store[g.own ? "own" : "chain"], rank = s.gaps.reduce((n, x) => n + (x.merit > g.merit ? 1 : 0), 1);
    const row = (k, v) => "<dt>" + k + "</dt><dd>" + v + "</dd>";
    return '<h4>Gap ' + n0(g.gap) + ' · merit ' + f2(g.merit) + '</h4><dl class="pairs">' +
      row("Lower prime p", code(g.lower)) + row("Next prime q", code(String(g.q))) + row("Gap q − p", n0(g.gap)) +
      row("Merit gap / ln p", f2(g.merit) + " (ln p = " + f2(g.ln) + ", " + g.lower.length + " digits)") + row("Gap / (ln p)²", (g.gap / g.ln ** 2).toFixed(4)) +
      row("Rank by merit", "#" + n0(rank) + " of " + n0(s.gaps.length) + " published gaps") +
      row("Under chance", "a given prime starts a gap this long with probability e<sup>−merit</sup> ≈ 1 in " + sci(Math.exp(g.merit)) + " (Cramér model)") +
      (g.ticket ? row("Ticket", n0(g.ticket) + (g.at ? " · place " + (g.at % 1).toFixed(4) + " of its width" : "")) : "") +
      (g.own ? "" : row("Block", n0(g.height) + (g.gold ? " · Gold gap" : " · near miss"))) + row("Published as", esc(g.request)) + '</dl>' +
      '<p class="tools"><button type="button" data-go="gap-section-live">Open the anatomy of this gap</button><button type="button" data-copy="' + g.lower + '">Copy p</button></p>';
  }
  function paint(id) {
    const svg = document.querySelector('svg[data-chart="' + id + '"]');
    if (!svg) return;
    const {o, d, X, Y} = frame(id), bottom = o.h - BOTTOM;
    let s = '<defs><clipPath id="clip-' + id + '"><rect x="' + L + '" y="' + TOP + '" width="' + (o.w - L - RIGHT) + '" height="' + (bottom - TOP) + '"/></clipPath></defs><rect width="' + o.w + '" height="' + o.h + '" rx="6" fill="' + C.plate + '"/>';
    for (const v of marks(d.y[0], d.y[1], 5, o.yWhole, o.ylog)) s += '<path d="M' + L + " " + Y(v).toFixed(1) + "H" + (o.w - RIGHT) + '" stroke="' + C.grid + '"/><text class="axis" x="' + (L - 8) + '" y="' + (Y(v) + 4).toFixed(1) + '" text-anchor="end">' + esc(label(v, o.yf)) + "</text>";
    for (const v of marks(d.x[0], d.x[1], Math.max(3, Math.round(o.w / 120)), o.xWhole, o.xlog)) s += '<path d="M' + X(v).toFixed(1) + " " + bottom + 'v5" stroke="' + C.line + '"/><text class="axis" x="' + X(v).toFixed(1) + '" y="' + (bottom + 18) + '" text-anchor="' + (X(v) > o.w - RIGHT - 24 ? "end" : "middle") + '">' + esc(label(v, o.xf)) + "</text>";
    s += '<path d="M' + L + " " + TOP + "V" + bottom + "H" + (o.w - RIGHT) + '" fill="none" stroke="' + C.line + '"/>';
    s += '<text class="axis strong" x="' + (o.w - RIGHT) + '" y="' + (o.h - 6) + '" text-anchor="end">' + esc(o.xl) + '</text><text class="axis strong" x="' + L + '" y="' + (o.h - 6) + '">↑ ' + esc(o.yl) + "</text>";
    s += '<g clip-path="url(#clip-' + id + ')">' + o.draw(X, Y, d) + (o.chance && chanceOn(id) ? o.chance.draw(X, Y, d) : "") + pinned(o, X, Y) + '</g>' + notes(o, X, Y, d) + '<path class="cross" d="" fill="none" stroke="#f8f2d6" stroke-opacity=".35" stroke-dasharray="3 4" visibility="hidden"/><circle class="ring" r="7" fill="none" stroke="#f8f2d6" stroke-width="1.6" visibility="hidden"/>';
    svg.innerHTML = s;
    const whole = d.x[0] <= o.x[0] && d.x[1] >= o.x[1] && d.y[0] <= o.y[0] && d.y[1] >= o.y[1], head = svg.closest("[data-plate]");
    const wholeY = d.y[0] <= o.y[0] && d.y[1] >= o.y[1];
    for (const b of head.querySelectorAll("[data-zoom]")) b.disabled = b.dataset.zoom === "in" ? d.x[1] - d.x[0] <= (o.x[1] - o.x[0]) * (o.min || 1e-4) : b.dataset.zoom === "left" ? d.x[0] <= o.x[0] : b.dataset.zoom === "right" ? d.x[1] >= o.x[1] : b.dataset.zoom === "up" ? wholeY || d.y[1] >= o.y[1] : b.dataset.zoom === "down" ? wholeY || d.y[0] <= o.y[0] : whole;
    const stateText = head.querySelector(".svg-tools .state");
    if (stateText) stateText.textContent = whole ? "Showing everything" : "Zoomed ×" + Math.max((o.x[1] - o.x[0]) / (d.x[1] - d.x[0]), (o.y[1] - o.y[0]) / (d.y[1] - d.y[0])).toFixed(1);
    // The window bar always says what the window is, in the units of the axes.
    const bar = head.querySelector(".range");
    if (bar) {
      for (const [name, v] of [["x0", d.x[0]], ["x1", d.x[1]], ["y0", d.y[0]], ["y1", d.y[1]]]) { const input = bar.elements?.[name] || bar.querySelector('[name="' + name + '"]'); if (input && input !== document.activeElement) input.value = input.written = shown(name, v, o, d); }
      const inside = o.pts.reduce((n, p) => n + (p.x >= d.x[0] && p.x <= d.x[1] && p.y >= d.y[0] && p.y <= d.y[1] ? 1 : 0), 0);
      bar.querySelector(".count").textContent = o.pts.length ? n0(inside) + " of " + n0(o.pts.length) + " points in this window" + (whole ? "" : " · zoomed") : "";
    }
    const note = head.querySelector(".chance-note");
    if (note) { const text = o.chance && chanceOn(id) ? o.chance.note(d) : ""; note.hidden = !text; note.textContent = text; }
    const pin = window.pgnLensPin, pt = pin && o.pts.find(p => p.gap?.lower === pin.lower), box = head.querySelector(".detail");
    if (box) { box.hidden = !pt; box.innerHTML = pt ? detail(pt.gap) : ""; }
  }
  // The gaps found on this computer, whatever chain view they appear in, are matched by their lower prime.
  let mineFor = null, mineSet = new Set();
  const mine = g => { const n = store.own.gaps.length; if (mineFor !== n) { mineFor = n; mineSet = new Set(store.own.gaps.map(x => x.lower)); } return g.own || mineSet.has(g.lower); };
  const NOTE = 'font-size="13" font-weight="600" stroke="#081b20" stroke-width="4" stroke-linejoin="round" paint-order="stroke"';
  const TC = {above: "#ffd479", chance: "#69efc5", below: "#7fb8ff", note: "#a7c8d1", check: "#ffad4a", gold: "#ffd479"};
  const tag = (x, y, text, color, anchor = "start") => '<text x="' + x.toFixed(1) + '" y="' + y.toFixed(1) + '" text-anchor="' + anchor + '" fill="' + color + '" ' + NOTE + ">" + esc(text) + "</text>";
  function notes(o, X, Y, d) {
    const bottom = o.h - BOTTOM, right = o.w - RIGHT, inside = (x, y) => x >= L && x <= right && y >= TOP && y <= bottom;
    let s = "";
    for (const g of o.pts) if (g.gap && inside(X(g.x), Y(g.y)) && (g.gap.gold || mine(g.gap))) s += '<circle cx="' + X(g.x).toFixed(1) + '" cy="' + Y(g.y).toFixed(1) + '" r="' + (o.small ? 3.4 : mine(g.gap) ? 9 : 7.5) + '" fill="none" stroke="' + (mine(g.gap) ? C.mine : C.gold) + '" stroke-width="' + (o.small ? 1 : mine(g.gap) ? 2.6 : 1.8) + '"/>';
    for (const ln of o.lines || []) {
      if (ln.y !== undefined) { const y = Y(ln.y); if (y < TOP + 8 || y > bottom) continue; s += '<path d="M' + L + " " + y.toFixed(1) + "H" + right + '" stroke="' + ln.color + '" stroke-width="1.6" stroke-dasharray="7 5"/>' + tag(right - 6, y - 7, ln.text, ln.color, "end"); }
      else { const x = X(ln.x); if (x < L + 8 || x > right) continue; s += '<path d="M' + x.toFixed(1) + " " + TOP + "V" + bottom + '" stroke="' + ln.color + '" stroke-width="1.6" stroke-dasharray="7 5"/>' + tag(x + 7, TOP + 16 + (ln.row || 0) * 17, ln.text, ln.color); }
    }
    for (const t of o.tags || []) { const x = X(t.x), y = Y(t.y); if (inside(x, y)) s += tag(x, y + (t.dy ?? -7), t.text, t.color || "#e8fffb", t.anchor || "start"); }
    if (o.record) {
      let top = null; const by = o.recordBy || "y"; for (const p of o.pts) if (p.gap && p.x >= d.x[0] && p.x <= d.x[1] && p.y >= d.y[0] && p.y <= d.y[1] && (!top || p[by] > top[by])) top = p;
      if (top) {
        const x = X(top.x), y = Y(top.y), left = x > L + (right - L) * .62, tx = left ? x - 16 : x + 16, ty = Math.max(o.badge ? TOP + 50 : TOP + 16, y - 14);
        s += '<circle cx="' + x.toFixed(1) + '" cy="' + y.toFixed(1) + '" r="10" fill="none" stroke="#fff6c9" stroke-width="2.4"/><path d="M' + x.toFixed(1) + " " + y.toFixed(1) + "L" + tx.toFixed(1) + " " + (ty + 4).toFixed(1) + '" stroke="#fff6c9" stroke-width="1.2"/>' + tag(tx + (left ? -4 : 4), ty, o.record(top), "#fff6c9", left ? "end" : "start");
      }
    }
    if (o.badge) { const b = o.badge(d); if (b) s += '<g><rect x="' + (right - 12 - b.text.length * 7.4).toFixed(1) + '" y="' + (TOP + 6) + '" width="' + (b.text.length * 7.4 + 12).toFixed(1) + '" height="24" rx="12" fill="#0b2a30" stroke="' + b.color + '"/>' + tag(right - 6, TOP + 23, b.text, b.color, "end") + "</g>"; }
    return s;
  }
  const pinned = (o, X, Y) => { const pin = window.pgnLensPin, pt = pin && o.pts.find(p => p.gap?.lower === pin.lower); return pt ? '<circle cx="' + X(pt.x).toFixed(1) + '" cy="' + Y(pt.y).toFixed(1) + '" r="8" fill="none" stroke="#ffd700" stroke-width="2.5"/>' : ""; };
  // Zoom around a place; the vertical axis follows only when the chart asks for it.
  function zoom(id, factor, cx, cy) {
    const {o, d} = frame(id), next = {base: o.x + "|" + o.y, x: [...d.x], y: [...d.y]};
    const axis = (now, full, c) => {
      let size = Math.min(full[1] - full[0], Math.max((full[1] - full[0]) * (o.min || 1e-4), (now[1] - now[0]) * factor)), a = c - (c - now[0]) * size / (now[1] - now[0]);
      a = Math.max(full[0], Math.min(full[1] - size, a));
      return [a, a + size];
    };
    next.x = axis(d.x, o.x, cx ?? (d.x[0] + d.x[1]) / 2);
    if (o.zoomY) next.y = axis(d.y, o.y, cy ?? (d.y[0] + d.y[1]) / 2);
    zooms[id] = next; touched(id); paint(id);
  }
  function move(id, dx, dy = 0) {
    const {o, d} = frame(id), shift = (now, full, by) => { const size = now[1] - now[0], a = Math.max(full[0], Math.min(full[1] - size, now[0] + by)); return [a, a + size]; };
    zooms[id] = {base: o.x + "|" + o.y, x: shift(d.x, o.x, dx), y: o.zoomY ? shift(d.y, o.y, dy) : d.y}; touched(id); paint(id);
  }
  function moveY(id, by) {
    const {o, d} = frame(id), a = Math.max(o.y[0], Math.min(o.y[1] - (d.y[1] - d.y[0]), d.y[0] + by));
    zooms[id] = {base: o.x + "|" + o.y, x: d.x, y: [a, a + d.y[1] - d.y[0]]}; touched(id); paint(id);
  }
  // A window chosen by its numbers (the window bar, the box, a lesson): kept inside the data and never thinner than the zoom limit.
  function view(id, x, y) {
    const {o} = frame(id), fit = (want, full) => {
      const span = full[1] - full[0];
      if (!finite2(want)) return [...full];
      const size = Math.min(span, Math.max(span * (o.min || 1e-4), want[1] - want[0])), a = Math.max(full[0], Math.min(full[1] - size, want[0]));
      return [a, a + size];
    };
    const wx = fit(x, o.x), wy = fit(y, o.y);
    if (wx[0] <= o.x[0] && wx[1] >= o.x[1] && wy[0] <= o.y[0] && wy[1] >= o.y[1]) delete zooms[id]; else zooms[id] = {base: o.x + "|" + o.y, x: wx, y: wy};
    touched(id); paint(id);
  }
  const reset = id => { delete zooms[id]; touched(id); paint(id); };
  // 1.5e20, 1,5e20, 1.5 × 10^20 and 10^20 say the same as the number in full.
  const number = text => {
    const s = String(text).replace(/\s/g, "").replace(/(?:^|[x×*·])10\^\+?(?=\d)/i, m => (m[0] === "1" ? "1" : "") + "e").replace(/^(\d),(?!\d{3}e)(?=\d+e)/i, "$1.").replace(/,/g, ""), v = Number(s);
    return s && Number.isFinite(v) ? v : null;
  };
  // Values the reader can read: the lower end rounded down and the upper end up, to two or three figures of the window.
  const shown = (name, v, o, d) => {
    const x = name[0] === "x", log = x ? o.xlog : o.ylog, up = name[1] === "1";
    if (log) {
      const w = x ? d.x : d.y, k = figures(w[1] - w[0]), real = 10 ** v, scale = 10 ** (Math.floor(Math.log10(Math.max(real, 1e-12)) + 1e-9) - k), n = (up ? Math.ceil(real / scale - 1e-9) : Math.floor(real / scale + 1e-9)) * scale;
      return n >= 1e6 ? n.toExponential(k).replace(/\.?0*e\+/, "e") : String(Number(n.toPrecision(k + 1)));
    }
    const span = (x ? d.x : d.y)[1] - (x ? d.x : d.y)[0], step = 10 ** (Math.floor(Math.log10(Math.max(span, 1e-12))) - 1);
    return String(Number(((up ? Math.ceil(v / step - 1e-9) : Math.floor(v / step + 1e-9)) * step).toPrecision(8)));
  };
  const unlog = v => { const x = 10 ** v; return x >= 1e6 ? x.toExponential(2).replace(/\.?0*e\+/, "e") : typed(Number(x.toPrecision(4))); };
  function apply(id) {
    const bar = document.querySelector('[data-range="' + id + '"]'), {d, o} = frame(id);
    if (!bar) return;
    const log = name => name[0] === "x" ? o.xlog : o.ylog, box = name => bar.querySelector('[name="' + name + '"]'), wrong = bar.querySelector(".range-error");
    // A window that cannot be shown is refused with its reason, and the picture stays as it is.
    const refuse = (names, why) => { for (const name of names) box(name).setAttribute?.("aria-invalid", "true"); if (wrong) { wrong.textContent = why; wrong.hidden = false; } box(names[0]).focus?.(); };
    for (const name of ["x0", "x1", "y0", "y1"]) box(name).removeAttribute?.("aria-invalid");
    if (wrong) wrong.hidden = true;
    const want = {};
    for (const name of ["x0", "x1", "y0", "y1"]) {
      const text = String(box(name).value).trim(), v = number(text), axis = name[0] === "x" ? o.xl : o.yl;
      if (text && v === null) return refuse([name], axis + ": “" + text.slice(0, 40) + "” is not a number. Write it in full or as 1.5e20.");
      if (v !== null && log(name) && v <= 0) return refuse([name], axis + ": this scale starts above zero.");
      // A box left as the page wrote it keeps the exact end of the window: the text is rounded, the window is not.
      const now = d[name[0]][name[1]];
      want[name] = v === null || text === box(name).written ? now : log(name) ? Math.log10(v) : v;
    }
    for (const axis of ["x", "y"]) {
      const a = want[axis + "0"], b = want[axis + "1"], full = o[axis], name = axis === "x" ? o.xl : o.yl, end = i => shown(axis + i, full[i], o, {x: o.x, y: o.y});
      if (a >= b) return refuse([axis + "0", axis + "1"], name + ": the first value must be below the second one.");
      if (b <= full[0] || a >= full[1]) return refuse([axis + "0", axis + "1"], name + ": nothing to show there. This chart goes from " + end(0) + " to " + end(1) + ".");
    }
    view(id, [want.x0, want.x1], [want.y0, want.y1]);
  }
  // For the lessons: what the window is, and a way to set it.
  window.pgnLensChart = {
    window: id => { if (!charts[id] || !document.querySelector('svg[data-chart="' + id + '"]')) return null; const {o, d} = frame(id); return {x: [...d.x], y: [...d.y], full: {x: [...o.x], y: [...o.y]}, zoomed: d.x[0] > o.x[0] || d.x[1] < o.x[1] || d.y[0] > o.y[0] || d.y[1] < o.y[1]}; },
    show: (id, x, y) => { if (charts[id]) view(id, x, y); },
    reset: id => { if (charts[id]) reset(id); },
    ids: () => Object.keys(charts).filter(id => document.querySelector('svg[data-chart="' + id + '"]')),
  };
  document.addEventListener("click", ev => {
    const go = ev.target.closest?.("[data-go]"), copy = ev.target.closest?.("[data-copy]"), ok = ev.target.closest?.("[data-range-apply]");
    if (go) { location.hash = "#" + go.dataset.go; return; }
    if (copy) { navigator.clipboard?.writeText(copy.dataset.copy).then(() => { copy.textContent = "Copied"; }, () => {}); return; }
    if (ok) { apply(ok.closest("[data-range]").dataset.range); return; }
    const b = ev.target.closest?.("[data-zoom]"), id = b?.closest("[data-plate]")?.dataset.plate;
    if (!id) return;
    const {d} = frame(id), size = d.x[1] - d.x[0], way = b.dataset.zoom;
    if (way === "all") reset(id); else if (way === "in") zoom(id, 0.5); else if (way === "out") zoom(id, 2); else if (way === "up" || way === "down") moveY(id, (way === "up" ? 0.5 : -0.5) * (d.y[1] - d.y[0])); else move(id, (way === "left" ? -0.5 : 0.5) * size);
  });
  document.addEventListener("keydown", ev => {
    const input = ev.target.closest?.("[data-range] input");
    if (input && ev.key === "Enter") { ev.preventDefault(); apply(input.closest("[data-range]").dataset.range); return; }
    const svg = ev.target.closest?.("svg[data-chart]");
    if (!svg || ev.ctrlKey || ev.altKey || ev.metaKey) return;
    const id = svg.dataset.chart, {d} = frame(id), size = d.x[1] - d.x[0];
    if (ev.key === "ArrowLeft") move(id, -size / 4); else if (ev.key === "ArrowRight") move(id, size / 4);
    else if (ev.key === "+" || ev.key === "=") zoom(id, 0.5); else if (ev.key === "-") zoom(id, 2); else if (ev.key === "0" || ev.key === "Home") reset(id); else return;
    ev.preventDefault();
    document.querySelector('svg[data-chart="' + id + '"]')?.focus();
  });
  document.addEventListener("dblclick", ev => { const svg = ev.target.closest?.("svg[data-chart]"); if (svg) reset(svg.dataset.chart); });
  const locate = (svg, ev) => { const r = svg.getBoundingClientRect(), k = charts[svg.dataset.chart].w / r.width; return [(ev.clientX - r.left) * k, (ev.clientY - r.top) * k]; };
  document.addEventListener("wheel", ev => {
    const svg = ev.target.closest?.("svg[data-chart]");
    if (!svg || !(ev.ctrlKey || ev.shiftKey)) return;
    ev.preventDefault();
    const {o, d} = frame(svg.dataset.chart), [x, y] = locate(svg, ev);
    zoom(svg.dataset.chart, (ev.deltaY || ev.deltaX) > 0 ? 1.4 : 1 / 1.4, d.x[0] + (x - L) / (o.w - L - RIGHT) * (d.x[1] - d.x[0]), d.y[0] + (o.h - BOTTOM - y) / (o.h - TOP - BOTTOM) * (d.y[1] - d.y[0]));
  }, {passive: false});
  let drag = null;
  document.addEventListener("pointerdown", ev => { const svg = ev.target.closest?.("svg[data-chart]"); if (svg && ev.button === 0) drag = {id: svg.dataset.chart, at: locate(svg, ev), from: locate(svg, ev), moved: false, box: ev.shiftKey}; });
  document.addEventListener("pointerup", ev => {
    const was = drag; drag = null;
    if (was?.box && was.moved) {
      const svg = document.querySelector('svg[data-chart="' + was.id + '"]');
      svg?.querySelector(".box")?.remove();
      if (svg) { const [x1, y1] = toData(was.id, was.from), [x2, y2] = toData(was.id, locate(svg, ev)); view(was.id, [Math.min(x1, x2), Math.max(x1, x2)], [Math.min(y1, y2), Math.max(y1, y2)]); }
      return;
    }
    const svg = ev.target.closest?.("svg[data-chart]");
    if (!was || was.moved || !svg) return;
    const hit = nearest(svg, ev);
    if (hit?.gap) window.pgnPinGap(hit.gap); else if (hit?.go) hit.go();
  });
  function nearest(svg, ev) {
    const {o, X, Y} = frame(svg.dataset.chart), [x, y] = locate(svg, ev);
    let found = null, far = 14 ** 2;
    for (const p of o.pts) { const e = (X(p.x) - x) ** 2 + (Y(p.y) - y) ** 2; if (e < far) { far = e; found = p; } }
    return found;
  }
  document.addEventListener("pointermove", ev => {
    const svg = ev.target.closest?.("svg[data-chart]");
    if (drag) {
      const at = document.querySelector('svg[data-chart="' + drag.id + '"]');
      if (!at) { drag = null; return; }
      const [x, y] = locate(at, ev), {o, d} = frame(drag.id);
      if (!drag.moved && Math.hypot(x - drag.at[0], y - drag.at[1]) < 5) return;
      drag.moved = true;
      if (drag.box) {
        let r = at.querySelector(".box");
        if (!r) { r = document.createElementNS("http://www.w3.org/2000/svg", "rect"); r.setAttribute("class", "box"); r.setAttribute("fill", "#ffd479"); r.setAttribute("fill-opacity", ".12"); r.setAttribute("stroke", "#ffd479"); at.appendChild(r); }
        r.setAttribute("x", Math.min(drag.from[0], x)); r.setAttribute("y", Math.min(drag.from[1], y)); r.setAttribute("width", Math.abs(x - drag.from[0])); r.setAttribute("height", Math.abs(y - drag.from[1]));
        return;
      }
      move(drag.id, (drag.at[0] - x) / (o.w - L - RIGHT) * (d.x[1] - d.x[0]), (y - drag.at[1]) / (o.h - TOP - BOTTOM) * (d.y[1] - d.y[0]));
      drag.at = [x, y];
      return;
    }
    if (!svg) return;
    const id = svg.dataset.chart, hit = nearest(svg, ev), ring = svg.querySelector(".ring"), cross = svg.querySelector(".cross"), plate = svg.closest("[data-plate]"), tip = plate.querySelector(".tip"), readout = plate.querySelector(".readout"), {o, X, Y} = frame(id);
    tip.hidden = !hit;
    ring?.setAttribute("visibility", hit ? "visible" : "hidden");
    if (hit) { ring?.setAttribute("cx", X(hit.x)); ring?.setAttribute("cy", Y(hit.y)); tip.textContent = hit.t; }
    // The exact place under the cursor, in the units of the axes.
    const [px, py] = locate(svg, ev), inside = px >= L && px <= o.w - RIGHT && py >= TOP && py <= o.h - BOTTOM;
    if (cross) { cross.setAttribute("visibility", inside ? "visible" : "hidden"); if (inside) cross.setAttribute("d", "M" + px.toFixed(1) + " " + TOP + "V" + (o.h - BOTTOM) + "M" + L + " " + py.toFixed(1) + "H" + (o.w - RIGHT)); }
    if (readout) { const [vx, vy] = toData(id, [px, py]); readout.textContent = inside ? o.xl + " " + label(vx, o.xf) + " · " + o.yl + " " + label(vy, o.yf) : ""; }
  });
  const dots = (list, X, Y, r, color, opacity = 1) => '<path d="' + list.map(p => "M" + (X(p.x) - r).toFixed(1) + " " + Y(p.y).toFixed(1) + "a" + r + " " + r + " 0 1 0 " + 2 * r + " 0a" + r + " " + r + " 0 1 0 " + -2 * r + " 0").join("") + '" fill="' + color + '" fill-opacity="' + opacity + '"/>';
  const path = (list, X, Y, color, extra = "") => '<path d="' + list.map(([x, y], i) => (i ? "L" : "M") + X(x).toFixed(1) + " " + Y(y).toFixed(1)).join("") + '" fill="none" stroke="' + color + '" stroke-width="2" ' + extra + "/>";
  const describe = g => "Gap " + n0(g.gap) + " · merit " + f2(g.merit) + (g.ticket ? " · ticket " + n0(g.ticket) : "") + (g.own ? "" : " · block " + n0(g.height) + (g.gold ? " · Gold" : " · near miss"));
  // At most 20,000 dots, the largest merits first: a longer history stays readable and quick.
  const Most = 20000, shownGaps = s => s.gaps.length > Most ? [...s.gaps].sort((a, b) => b.merit - a.merit).slice(0, Most) : s.gaps;
  const cut = s => s.gaps.length > Most ? meta("The " + n0(Most) + " highest merits of " + n0(s.gaps.length) + " gaps are drawn; the figures use all of them.") : "";
  const gapRow = (g, rank) => '<tr data-lower="' + g.lower + '" tabindex="0" class="' + [window.pgnLensPin?.lower === g.lower ? "pin-row" : "", g.gold ? "gold-row" : "", mine(g) ? "mine-row" : ""].join(" ").trim() + '"><td>' + rank + "</td><td>" + code(g.lower) + "</td><td>" + code(g.q) + "</td><td>" + n0(g.gap) + "</td><td>" + f2(g.merit) + "</td><td>" + (g.ticket ? n0(g.ticket) : "—") + "</td><td>" + (g.own ? "—" : n0(g.height)) + "</td><td>" + (g.own ? "Yours" : g.gold ? "Gold" : "Near miss") + "</td></tr>";
  // With line, rows are the items themselves and line(item, place) writes one: only what is near the screen is written.
  const table = (heads, rows, name, line) => {
    const key = line && rows.length > Lines ? lists.push([rows, line]) : 0, first = key ? "" : (line ? rows.map(line) : rows).join("");
    return '<div class="table-scroll" tabindex="0" aria-label="' + esc(name) + '"><table><thead><tr>' + heads.map(h => '<th scope="col">' + h + "</th>").join("") + "</tr></thead><tbody" + (key ? ' data-list="' + (key - 1) + '"' : "") + ">" + first + "</tbody></table></div>";
  };
  // A list of any length: blocks of a hundred lines, written when they come near the screen; the others keep their exact
  // height, empty. The scroll bar, the End key and the order are those of the whole list.
  const Lines = 100, lists = [];
  function fillList(first, items, line) {
    const table = first.closest("table"), heads = [...table.querySelectorAll("thead th")], blocks = [];
    const size = i => Math.min(Lines, items.length - i * Lines);
    const write = i => {
      const b = blocks[i]; b.innerHTML = items.slice(i * Lines, (i + 1) * Lines).map((x, j) => line(x, i * Lines + j)).join(""); b.written = true;
      if (items.length > Lines) for (const h of heads) { const w = h.offsetWidth; if (w > (parseFloat(h.style.minWidth) || 0)) h.style.minWidth = w + "px"; }  // no column moves while reading
    };
    const empty = (i, height) => { blocks[i].innerHTML = '<tr aria-hidden="true"><td colspan="' + heads.length + '" style="height:' + height + 'px;padding:0;border:0"></td></tr>'; blocks[i].written = false; };
    first.watch?.disconnect(); first.watch = null;
    for (const old of table.querySelectorAll("tbody.next-lines")) old.remove();
    for (const h of heads) h.style.minWidth = "";
    blocks.push(first); write(0);
    if (items.length <= Lines) return;
    const tall = first.offsetHeight / size(0) || 28, all = document.createDocumentFragment();
    for (let i = 1; i * Lines < items.length; i++) { blocks.push(document.createElement("tbody")); blocks[i].className = "next-lines"; empty(i, tall * size(i)); all.append(blocks[i]); }
    table.append(all);
    blocks.forEach((b, i) => { b.place = i; });
    const watch = first.watch = new IntersectionObserver(seen => {
      if (!table.isConnected) { watch.disconnect(); return; }
      for (const {target: b, isIntersecting: near, boundingClientRect: box} of seen)
        if (near && !b.written) write(b.place);
        else if (!near && b.written && box.height && !b.contains(document.activeElement)) empty(b.place, box.height);
    }, {rootMargin: "1500px 0px", scrollMargin: "1500px 0px"});
    for (const b of blocks) watch.observe(b);
  }
  window.pgnLensList = fillList;  // the Workbench lists its gaps the same way
  const GapHeads = ["#", "Lower prime p", "Next prime q", "Gap", "Merit", "Ticket", "Block", "Published as"];

  // Chance model of one ticket (Cramér): its N primes each start a gap of merit ≥ m with probability e^-m, so the best merit M
  // follows P(M ≤ m) = exp(−N e^−m): median ln N + 0.3665, and 90 % of tickets between ln N − 1.0972 and ln N + 2.9702.
  const bestMerit = N => ({low: Math.log(N) - 1.0972, mid: Math.log(N) + 0.3665, high: Math.log(N) + 2.9702});
  const primesIn = (t, g) => Number(g.w) / lnBig(String(g.o + BigInt(Math.max(0, Math.floor(t) - 1)) * g.w + g.w / 2n));
  // The tickets listed on the chain are not a random sample of tickets: a ticket is listed because it holds a Gold gap, that is
  // a gap at least as long as the shortest published Gold (Lg), and only some of the revealed tickets do. With a = the mean number
  // of Gold-length gaps per revealed ticket, read off the share of revealed tickets that hold one (p = 1 − e^−a), the best merit of a
  // listed ticket follows P(M ≤ m | M ≥ T) = (F(m) − F(T)) / (1 − F(T)) with F(m) = exp(−λ e^−m), λ e^−T = a and T = (Lg − 1) / ln x
  // (continuity correction: gaps are even). A whole ticket would hold N e^−T Gold-length gaps (about 6 here), so the model searches
  // "as if" a share λ / N of each ticket, which is what the real rate of Gold gaps implies. Nothing is fitted to the merits tested.
  let modelKey = "", modelValue = null;
  const chainModel = s => {
    const key = s && s.source + ":" + s.gaps.length + ":" + live.rows.length + ":" + live.status; if (key === modelKey) return modelValue;
    modelKey = key; modelValue = null;
    if (!s || s.source === "own" || !grid() || live.status !== "ready") return null;
    let Lg = Infinity, near = 0; for (const g of s.gaps) if (g.gold) Lg = Math.min(Lg, g.gap);
    if (!isFinite(Lg)) return null;
    for (const g of s.gaps) if (!g.gold && g.gap >= Lg) near++;
    const listed = new Set(s.gaps.filter(g => g.ticket !== null).map(g => g.ticket)).size, revealed = live.rows.length;
    if (near || listed < 10 || revealed <= listed) return null;
    return modelValue = {Lg, listed, revealed, a: -Math.log1p(-listed / revealed)};
  };
  const condBand = (m, t) => {
    const g = grid(), L = lnBig(String(g.o + BigInt(Math.max(0, Math.floor(t) - 1)) * g.w + g.w / 2n)), T = (m.Lg - 1) / L, lam = m.a * Math.exp(T), N = Number(g.w) / L, rest = -Math.expm1(-m.a);
    const q = p => Math.log(lam) - Math.log(-Math.log1p(-(1 - p) * rest));
    return {T, lam, N, share: lam / N, low: q(.05), mid: q(.5), high: q(.95), tail: x => -Math.expm1(-lam * Math.exp(-x)) / rest};
  };
  const bandPath = (X, Y, a, b, low, high, mid) => '<path d="M' + X(a).toFixed(1) + " " + Y(high(a)).toFixed(1) + "L" + X(b).toFixed(1) + " " + Y(high(b)).toFixed(1) + "L" + X(b).toFixed(1) + " " + Y(low(b)).toFixed(1) + "L" + X(a).toFixed(1) + " " + Y(low(a)).toFixed(1) +
    'Z" fill="' + C.pink + '" fill-opacity=".14"/>' + '<path d="M' + X(a).toFixed(1) + " " + Y(mid(a)).toFixed(1) + "L" + X(b).toFixed(1) + " " + Y(mid(b)).toFixed(1) + '" stroke="' + C.pink + '" stroke-width="1.6" stroke-dasharray="6 4" fill="none"/>';
  const atlasChance = (list, s) => {
    const best = new Map();
    for (const g of list) if (!best.has(g.ticket) || g.merit > best.get(g.ticket)) best.set(g.ticket, g.merit);
    const model = chainModel(s), at = x => model ? condBand(model, Math.max(1, x)) : bestMerit(primesIn(Math.max(1, x), grid()));
    return {
      draw: (X, Y, d) => grid() ? bandPath(X, Y, d.x[0], d.x[1], x => at(x).low, x => at(x).high, x => at(x).mid) : "",
      note: d => {
        if (!grid()) return "";
        if (model) { const inside = [...best].filter(([t]) => t >= d.x[0] && t <= d.x[1]), above = inside.filter(([t, m]) => m > at(t).high).length, below = inside.filter(([t, m]) => m < at(t).low).length, mid = at((d.x[0] + d.x[1]) / 2);
          return "Chance for a listed ticket: a ticket is listed because it holds a Gold gap (length " + n0(model.Lg) + " or more), and only " + n0(model.listed) + " of the " + n0(model.revealed) + " revealed tickets do, as if about " + (100 * mid.share).toFixed(1) + " % of a range were searched. For such a ticket the best merit has median " + f2(mid.mid) + ", and 90 % of listed tickets lie between " + f2(mid.low) + " and " + f2(mid.high) + " (pink band). In this window " + n0(above) + " of " + n0(inside.length) + " tickets lie above the band and " + n0(below) + " below it."; }
        const inside = [...best].filter(([t]) => t >= d.x[0] && t <= d.x[1]), above = inside.filter(([t, m]) => m > at(t).high).length, below = inside.filter(([t, m]) => m < at(t).low).length, mid = at((d.x[0] + d.x[1]) / 2);
        return "Chance (Cramér model): the best merit of a random range of about " + sciN(primesIn((d.x[0] + d.x[1]) / 2, grid())) + " primes has median " + f2(mid.mid) + ", and 90 % of ranges lie between " + f2(mid.low) + " and " + f2(mid.high) + " (pink band). In this window " + n0(above) + " of " + n0(inside.length) +
          " tickets lie above the band and " + n0(below) + " below it. Only tickets that published a gap are drawn, so some excess above is expected.";
      }};
  };
  const sciN = sci;

  // ---- Views. Each one returns its HTML; "needs" names what it cannot do without.
  const views = {}, verdicts = {};
  const value = (id, standard) => byId(id)?.value || standard;

  function atlasStat(list, s) {
    const bestBy = new Map(); for (const g of list) if (!bestBy.has(g.ticket) || g.merit > bestBy.get(g.ticket)) bestBy.set(g.ticket, g.merit);
    const model = chainModel(s); if (!model) return null;
    let above = 0, below = 0; for (const [tk, m] of bestBy) { const b = condBand(model, Math.max(1, tk)); if (m > b.high) above++; else if (m < b.low) below++; }
    const n = bestBy.size, sd = Math.sqrt(Math.max(n, 1) * .0475), zUp = n ? (above - .05 * n) / sd : 0, zDown = n ? (below - .05 * n) / sd : 0, z = zDown >= 2 && zDown > zUp ? -zDown : zUp, merits = [...bestBy.values()].sort((a, b) => a - b);
    return {n, above, below, z, model, share: condBand(model, 1).share, median: merits.length ? merits[Math.floor(merits.length / 2)] : 0};
  }
  views["range-atlas"] = {needs: "gaps", draw(s) {
    const list = shownGaps(s).filter(g => g.ticket !== null), rows = live.rows.length ? tickets() : [];
    const reach = Math.max(1, ...list.map(g => g.ticket), ...rows.map(r => r.t)), reachAtlas = atlas ? Number((atlas.last - grid().o) / grid().w) : 0, close = reachAtlas > 0 && reachAtlas <= 20 * reach, last = Math.max(reach, close ? reachAtlas : 1) + 1;
    const low = floor(s), top = best(s), pts = list.map(g => ({x: g.at, y: g.merit, t: describe(g), gap: g})), st = grid() ? atlasStat(list, s) : null;
    if (st && st.n >= 10) { const tone = toneOf(st.z), m = st.model, expect = n0(Math.round(.05 * st.n)), why = "A ticket is listed because it holds a Gold gap (length " + n0(m.Lg) + " or more) and only " + n0(m.listed) + " of the " + n0(m.revealed) + " revealed tickets do: as if about " + (100 * st.share).toFixed(1) + " % of a range were searched. " + n0(st.above) + " of " + n0(st.n) + " listed tickets rise above the 90 % chance band and " + n0(st.below) + " fall below it (about " + expect + " each way expected).";
      wanted = {tone, text: tone === "chance" ? ours(s) + " best gaps sit where chance puts them" : tone === "above" ? "More ranges than chance reach above its band: " + ours(s).toLowerCase() + " best gaps run long" : "More ranges than chance fall below its band: " + n0(st.below) + " of " + n0(st.n), sub: why, facts: [[f2(top.merit), "Record merit"], [n0(st.above) + " · " + n0(st.below), "Tickets above · below the band"], [signed(st.z), "Distance from chance"]]}; }
    const stages = [["assigned", "#a0b4d2", "Assigned"], ["pending_audits", "#e7bc6a", "Pending audits"], ["audits_assigned", "#8acaec", "Audits assigned"], ["audits_passed", "#2f7a64", "Audits passed"], ["audit_failed", C.bad, "Audit failed"]];
    const yLow = Math.floor(low * 2) / 2 - 1.5, cells = close ? atlas.bins.flatMap(b => b.values.map((v, i) => v.positions > 0n ? [Number((b.a - grid().o) * 1000n / grid().w) / 1000 + 1, Number((b.b - grid().o) * 1000n / grid().w) / 1000 + 1, stages[i][1]] : null).filter(Boolean)) :
      rows.map(r => [r.t, r.t + 1, "#2f7a64"]);
    const m = live.meta, domain = big.test(m?.range_limit || "") ? (() => {
      const a = Math.log2(Number(m.range_origin)), b = Math.log2(Number(m.range_limit)), w = Number(grid().w), here = Math.log2(Number(m.range_origin) + last * w), X = v => 20 + (v - a) / (b - a) * 940;
      return '<section class="plate"><h3>Where this range sits in the whole domain of the chain</h3><svg viewBox="0 0 980 62" role="img" aria-label="Domain of the chain in bits"><rect x="20" y="16" width="940" height="14" rx="3" fill="' + C.quiet + '"/><rect x="20" y="10" width="' + Math.max(3, X(here) - 20).toFixed(2) + '" height="26" fill="' + C.data + '"/>' +
        Array.from({length: Math.floor(b) - Math.ceil(a) + 1}, (_, i) => Math.ceil(a) + i).filter((v, i, l) => l.length < 16 || i % 3 === 0).map(v => '<text class="axis" x="' + X(v).toFixed(1) + '" y="54" text-anchor="middle">2' + sup(v) + "</text>").join("") + "</svg>" +
        meta("Explored so far: tickets 1 to " + n0(last - 1) + ", " + (100 * last * w / (Number(m.range_limit) - Number(m.range_origin))).toExponential(1) + " % of the domain.") + "</section>"; })() : "";
    return tokens([[n0(s.byTicket.size), "Tickets with published gaps"], [n0(s.gaps.length), "Published gaps"], [f2(top.merit), "Highest merit · gap " + n0(top.gap)], [n0(rows.length), "Revealed reports"]]) +
      chart("range-atlas", {title: "Gaps by place and merit", h: 360, record: p => "Record · gap " + n0(p.gap.gap) + " · merit " + f2(p.gap.merit), lines: st && st.n >= 10 ? [{y: st.median, text: "Median best merit " + f2(st.median), color: C.data}] : [], badge: () => st && st.n >= 10 ? {text: n0(st.above) + " above · " + n0(st.below) + " below the chance band (of " + n0(st.n) + ")", color: TC[toneOf(st.z)]} : null, x: [1, last], y: [yLow, Math.ceil(top.merit) + 0.5], xl: "Ticket on the number line", yl: "Merit", xWhole: true, min: 0.002, pts,
        chance: atlasChance(list, s), keys: [[C.data, s.source === "own" ? "Your gap" : "Near miss"], [C.gold, "Gold gap"], ...stages.filter(([k], i) => k === "audits_passed" || close && atlas.bins.some(b => b.values[i].positions > 0n)).map(x => [x[1], x[2]])],
        draw: (X, Y) => cells.map(([a, b, c]) => '<rect x="' + X(a).toFixed(2) + '" y="' + (Y(yLow) - 24) + '" width="' + Math.max(0.5, X(b) - X(a) - 0.6).toFixed(2) + '" height="18" fill="' + c + '"/>').join("") +
          dots(pts.filter(p => !p.gap.gold), X, Y, 2.6, C.data, 0.75) + dots(pts.filter(p => p.gap.gold), X, Y, 4, C.gold)}) + cut(s) + domain;
  }};

  const folded = {
    revealed: ["Revealed report", r => r ? 1 : 0], gaps: ["Published gaps", r => r ? r.gaps.length : 0], merit: ["Best merit", r => r ? Math.max(0, ...r.gaps.map(g => g.merit)) : 0],
    block: ["Block of registration", r => r ? r.row.registered : 0], delay: ["Blocks until audits settled", r => r && r.row.settled !== null ? r.row.settled - r.row.registered : 0]};
  views["folded-territory"] = {needs: "tickets", draw() {
    const rows = tickets(), by = new Map(rows.map(r => [r.t, r])), last = Math.max(...by.keys()), cols = Number(value("fold-cols", "32")), [name, of] = folded[value("fold-by", "merit")];
    const shown = Math.min(last, 4096), first = last - shown + 1, values = Array.from({length: shown}, (_, i) => of(by.get(first + i))), most = Math.max(...values), known = values.filter(v => v > 0), least = known.length ? Math.min(...known) : 0;
    const size = Math.min(26, Math.floor(900 / cols)), high = Math.ceil(shown / cols) * size + 8;
    const cells = values.map((v, i) => { const t = first + i, r = by.get(t), k = most > least ? (v - least) / (most - least) : 1;
      return '<rect data-ticket="' + (r ? t : "") + '" x="' + (46 + (i % cols) * size) + '" y="' + (4 + Math.floor(i / cols) * size) + '" width="' + (size - 2) + '" height="' + (size - 2) + '" rx="2" fill="' + (v > 0 ? C.data : C.quiet) + '" fill-opacity="' + (v > 0 ? (0.25 + 0.75 * k).toFixed(2) : r ? 1 : 0.35) + '"><title>Ticket ' + n0(t) + (r ? " · " + name.toLowerCase() + " " + (Number.isInteger(v) ? n0(v) : f2(v)) : " · no revealed report") + "</title></rect>"; }).join("");
    const labels = Array.from({length: Math.ceil(shown / cols)}, (_, i) => i).filter(i => i % Math.max(1, Math.round(16 / size)) === 0).map(i => '<text class="axis" x="40" y="' + (4 + i * size + size * 0.65) + '" text-anchor="end">' + n0(first + i * cols) + "</text>").join("");
    return tokens([[n0(rows.length), "Revealed tickets"], [n0(last), "Last ticket reached"], [pct(rows.length / last), "Of the tickets up to there"], [most ? (Number.isInteger(most) ? n0(most) : f2(most)) : "—", "Highest value · " + name.toLowerCase()]]) +
      '<section class="plate"><div class="plate-head"><h3>' + esc(name) + " · " + cols + ' tickets per row</h3></div><div class="viz-scroll"><svg viewBox="0 0 ' + Math.max(400, 54 + cols * size) + " " + high + '" style="max-width:' + Math.max(400, 54 + cols * size) + 'px" role="img" aria-label="Tickets folded into rows">' + labels + cells + "</svg></div>" +
      keys([[C.data, "Brighter: higher value"], [C.quiet, "Dark: none, or not revealed"]]) + "</section>" + meta("Choose a square to open its ticket in the microscope." + (last > shown ? " The last 4,096 tickets are drawn." : ""));
  }};

  views["disclosure-span-v2"] = {needs: "tickets", draw() {
    const rows = tickets(), tip = live.meta.height, last = Math.max(...rows.map(r => r.t)) + 1;
    const reg = rows.map(r => ({x: r.t + .5, y: r.row.registered, t: "Ticket " + n0(r.t) + " · registered in block " + n0(r.row.registered)})), done = rows.filter(r => r.row.settled !== null).map(r => ({x: r.t + .5, y: r.row.settled, t: "Ticket " + n0(r.t) + " · audits settled in block " + n0(r.row.settled)}));
    const gold = rows.filter(r => r.gold).map(r => ({x: r.t + .5, y: r.gold.height, t: "Ticket " + n0(r.t) + " · won block " + n0(r.gold.height) + " · merit " + f2(r.gold.merit), gap: r.gold}));
    return tokens([[n0(rows.length), "Tickets"], [n0(tip), "Blocks"], [n0(gold.length), "Tickets that won a block"], [(rows.length / Math.max(1, tip)).toFixed(1), "Tickets per block"]]) +
      chart("over-time", {title: "Ticket and block", h: 380, x: [1, last], y: [0, tip + 1], xl: "Ticket on the number line", yl: "Block", xWhole: true, yWhole: true, min: 0.01, pts: [...gold, ...reg, ...done], keys: [[C.data, "Registered"], [C.warm, "Audits settled"], [C.gold, "Won a block"]],
        draw: (X, Y) => '<path d="' + rows.filter(r => r.row.settled !== null).map(r => "M" + X(r.t + .5).toFixed(1) + " " + Y(r.row.registered).toFixed(1) + "V" + Y(r.row.settled).toFixed(1)).join("") + '" stroke="' + C.line + '" stroke-opacity=".55"/>' + dots(done, X, Y, 2.4, C.warm) + dots(reg, X, Y, 2.6, C.data) + dots(gold, X, Y, 4.2, C.gold)});
  }};

  views["ticket-microscope"] = {needs: "gaps", draw(s) {
    const select = byId("micro-ticket"), all = [...s.byTicket.keys()].sort((a, b) => a - b), g = grid();
    if (!all.length || !g) return waitingGrid();
    if (select.dataset.for !== s.source + all.length) { const keep = Number(select.value) || ui.ticket; select.innerHTML = all.map(t => '<option value="' + t + '">Ticket ' + n0(t) + " · " + plural(s.byTicket.get(t).length, "gap") + "</option>").join(""); select.dataset.for = s.source + all.length; select.value = String(all.includes(keep) ? keep : best(s).ticket ?? all[0]); }
    if (ui.ticket && all.includes(ui.ticket)) { select.value = String(ui.ticket); ui.ticket = 0; }
    const t = Number(select.value), gaps = [...s.byTicket.get(t)].sort((a, b) => b.merit - a.merit), start = g.o + BigInt(t - 1) * g.w, row = live.rows.find(r => r.a <= start && start < r.b), width = Number(g.w);
    const pts = gaps.map(x => ({x: Number(x.p - start), y: x.merit, t: describe(x) + " · position " + n0(Number(x.p - start)), gap: x})), low = Math.min(...gaps.map(x => x.merit)), top = gaps[0].merit;
    const N = primesIn(t, g), model = chainModel(s), cb = model ? condBand(model, t) : bestMerit(N), pv = model ? cb.tail(top) : -Math.expm1(-N * Math.exp(-top)), tone = top > cb.high ? "above" : top < cb.low ? "below" : "chance";
    wanted = {tone, text: "Ticket " + n0(t) + ": its best gap (merit " + f2(top) + ") is " + (tone === "above" ? "above" : tone === "below" ? "below" : "inside") + " the chance band, median " + f2(cb.mid), sub: model ? "A ticket is listed because it holds a Gold gap, and only " + n0(model.listed) + " of " + n0(model.revealed) + " revealed tickets do, as if about " + (100 * cb.share).toFixed(1) + " % of its " + sciN(N) + " primes were searched. Such a range has a best merit between " + f2(cb.low) + " and " + f2(cb.high) + " nine times in ten." : "A random range of about " + sciN(N) + " primes has a best merit between " + f2(cb.low) + " and " + f2(cb.high) + " nine times in ten.", facts: [[f2(top), "Best merit of this range"], [f2(cb.mid), "Chance median"], [pv < .5 ? "1 in " + n0(Math.round(1 / pv)) : pct(pv), model ? "Chance of a best gap this good among listed tickets" : "Chance of a best gap this good"]]};
    const near = [...gaps].sort((a, b) => a.p < b.p ? -1 : 1), apart = near.slice(1).map((x, i) => Number(x.p - near[i].q));
    return tokens([[n0(gaps.length), "Published gaps"], [f2(top), "Best merit · gap " + n0(gaps[0].gap)], [apart.length ? n0(Math.min(...apart)) : "—", "Shortest distance between two"], [row ? n0(row.registered) : "—", "Block of registration"]]) +
      chart("micro-" + t, {title: "Ticket " + n0(t) + " · " + n0(width) + " positions", h: 300, record: p => "Best · gap " + n0(p.gap.gap) + " · merit " + f2(p.gap.merit), lines: [{y: cb.mid, text: "Chance median " + f2(cb.mid), color: C.pink}, {y: cb.high, text: "Chance 90 % ceiling " + f2(cb.high), color: C.warm}], x: [0, width], y: [Math.floor(low - 1.5), Math.ceil(top) + 0.5], xl: "Position inside the range", yl: "Merit", min: 1e-8, pts,
        chance: {draw: (X, Y, d) => { const b = cb; return bandPath(X, Y, d.x[0], d.x[1], () => b.low, () => b.high, () => b.mid); },
          note: () => { const b = cb; return (model ? "Chance for a listed ticket (it holds a Gold gap; about " + (100 * b.share).toFixed(1) + " % of its " + sciN(primesIn(t, g)) + " primes searched): the best merit has median " + f2(b.mid) + "; 90 % of listed tickets lie between " : "Chance (Cramér model): the best merit among the " + sciN(primesIn(t, g)) + " primes of a range has median " + f2(b.mid) + "; 90 % of ranges lie between ") + f2(b.low) + " and " + f2(b.high) + " (pink band). This range's best merit is " + f2(top) + "."; }}, keys: [[C.data, "Near miss"], [C.gold, "Gold gap"]],
        xf: v => v >= 1e12 ? (v / 1e12).toFixed(0) + " T" : v >= 1e9 ? (v / 1e9).toFixed(1) + " G" : n0(Math.round(v)), draw: (X, Y, d) => pts.map(p => '<path d="M' + X(p.x).toFixed(1) + " " + Y(d.y[0]).toFixed(1) + "V" + Y(p.y).toFixed(1) + '" stroke="' + (p.gap.gold ? C.gold : C.data) + '" stroke-width="' + Math.max(1.4, X(p.x + p.gap.gap) - X(p.x)).toFixed(1) + '"/>').join("") + dots(pts.filter(p => !p.gap.gold), X, Y, 3, C.data) + dots(pts.filter(p => p.gap.gold), X, Y, 4.5, C.gold)}) +
      '<section class="aside"><dl class="pairs"><dt>Interval [start, end)</dt><dd>' + spot(start) + " → " + spot(start + g.w) + "</dd>" + (row ? "<dt>Audits</dt><dd>" + esc(row.audits.join(" / ")) + (row.settled === null ? "" : " · settled in block " + n0(row.settled)) + "</dd>" + (row.root ? "<dt>Report root</dt><dd>" + code(row.root) + "</dd>" : "") : "") + "</dl></section>" +
      table(GapHeads, gaps, "Gaps of this range", (x, i) => gapRow(x, n0(i + 1)));
  }};

  views["fixture-records"] = {needs: "gaps", draw(s) {
    const by = value("history-by", "merit"), of = g => by === "merit" ? g.merit : g.gap, show = v => by === "merit" ? f2(v) : n0(v);
    const list = s.source === "own" ? [...s.gaps].sort((a, b) => a.p < b.p ? -1 : 1) : s.gaps, at = s.source === "own" ? (g, i) => i + 1 : g => g.height, records = [];
    list.forEach((g, i) => { if (!records.length || of(g) > of(records.at(-1).g)) records.push({g, x: at(g, i)}); });
    const end = s.source === "own" ? list.length : s.meta.height || Math.max(...s.gaps.map(g => g.height)), low = Math.min(...list.map(of)), top = of(records.at(-1).g);
    const pts = list.slice(0, Most).map((g, i) => ({x: at(g, i), y: of(g), t: describe(g), gap: g})), line = records.flatMap((r, i) => [[r.x, i ? of(records[i - 1].g) : low], [r.x, of(r.g)]]).concat([[end + .5, top]]);
    return tokens([[show(top), by === "merit" ? "Record merit" : "Longest gap"], [n0(records.length), "Times the record was broken"], [s.source === "own" ? "—" : n0(records.at(-1).g.height), "Block of the last record"], [n0(list.length), "Gaps published"]]) +
      chart("history-" + by, {title: by === "merit" ? "Record merit, block after block" : "Longest gap, block after block", h: 320, x: [0, end + 1], y: [low - (top - low) * .06, top + (top - low) * .08], xl: s.source === "own" ? "Your gaps, along the number line" : "Block", yl: by === "merit" ? "Merit" : "Gap length", xWhole: true, min: .01, pts,
        keys: [[C.gold, "Record"], [C.data, "Published gap"]], draw: (X, Y) => dots(pts, X, Y, 2.2, C.data, .45) + path(line, X, Y, C.gold) + dots(records.map(r => ({x: r.x, y: of(r.g)})), X, Y, 4.5, C.gold)}) + cut(s) +
      table(GapHeads, [...records].reverse().map((r, i) => gapRow(r.g, records.length - i)), "Successive records");
  }};

  // Deterministic Miller–Rabin below 3,317,044,064,679,887,385,961,981 with the first 13 primes as bases (Sorenson and Webster).
  const Bases = [2n, 3n, 5n, 7n, 11n, 13n, 17n, 19n, 23n, 29n, 31n, 37n, 41n], Exact = 3317044064679887385961981n;
  const small = (() => { const out = []; for (let i = 2; i < 2000; i++) if (out.every(p => i % p)) out.push(i); return out; })();
  const power = (b, e, m) => { let r = 1n; b %= m; for (; e > 0n; e >>= 1n) { if (e & 1n) r = r * b % m; b = b * b % m; } return r; };
  function witness(n) {  // null: prime (proved below Exact); otherwise the base that proves n composite
    let d = n - 1n, s = 0; while (!(d & 1n)) { d >>= 1n; s++; }
    for (const a of Bases) { if (a % n === 0n) continue; let x = power(a, d, n); if (x === 1n || x === n - 1n) continue; let i = 1; for (; i < s; i++) { x = x * x % n; if (x === n - 1n) break; } if (i === s) return a; }
    return null;
  }
  const isPrime = n => { for (const p of small) if (n % BigInt(p) === 0n) return n === BigInt(p); return witness(n) === null; };
  const proofs = new Map();
  function prove(g) {
    if (proofs.has(g.lower)) return proofs.get(g.lower);
    const state = {done: false, factors: new Array(g.gap + 1).fill(0), started: performance.now()}; proofs.set(g.lower, state);
    for (const p of small) { const r = Number((BigInt(p) - g.p % BigInt(p)) % BigInt(p)); for (let i = r; i <= g.gap; i += p) if (!state.factors[i]) state.factors[i] = p; }
    const left = [0, g.gap, ...state.factors.flatMap((f, i) => f || i === 0 || i === g.gap ? [] : [i])]; state.tested = left.length; state.bad = [];
    const step = () => { const until = performance.now() + 12; while (left.length && performance.now() < until) { const i = left.shift(), prime = !state.factors[i] && witness(g.p + BigInt(i)) === null; if (!prime) state.factors[i] ||= -1; if (prime !== (i === 0 || i === g.gap)) state.bad.push(i); }
      if (left.length) setTimeout(step); else { state.done = true; state.ms = performance.now() - state.started; schedule(); } };
    setTimeout(step); return state;
  }
  views["gap-section"] = {needs: "gaps", draw(s) {
    const select = byId("proof-gap"), top = [...s.gaps].sort((a, b) => b.merit - a.merit).slice(0, 100), pin = window.pgnLensPin && s.gaps.find(g => g.lower === window.pgnLensPin.lower);
    if (pin && !top.includes(pin)) top.unshift(pin);
    const keep = select.value; select.innerHTML = top.map(g => '<option value="' + g.lower + '">Merit ' + f2(g.merit) + " · gap " + n0(g.gap) + (g.ticket ? " · ticket " + n0(g.ticket) : "") + "</option>").join("");
    select.value = top.some(g => g.lower === keep) ? keep : (pin || top[0]).lower;
    const g = top.find(x => x.lower === select.value), r = prove(g), inside = r.factors.slice(1, -1), count = f => inside.filter(f).length;
    const bands = [["2", C.quiet, f => f === 2], ["3", "#1f5a50", f => f === 3], ["5 or 7", "#2f7a64", f => f === 5 || f === 7], ["11 to 1,999", C.data, f => f > 7], ["No factor below 2,000: full test", C.pink, f => f <= 0]];
    const cols = 70, size = 13, cells = r.factors.map((f, i) => { const end = i === 0 || i === g.gap, color = end ? C.gold : bands.find(b => b[2](f))[1]; return '<rect x="' + (4 + i % cols * size) + '" y="' + (4 + Math.floor(i / cols) * size) + '" width="11" height="11" rx="1.5" fill="' + color + '"><title>p + ' + n0(i) + (end ? " · prime" : f > 0 ? " · divisible by " + f : r.done ? " · composite, proved by the full test" : " · being tested") + "</title></rect>"; }).join("");
    const known = g.q < Exact, ok = r.done && !r.bad.length;
    return verdict(!r.done ? "Testing every integer of this gap on this computer…" : ok ? "Proved on this computer: p and q are " + (known ? "prime" : "probable primes") + " and the " + n0(g.gap - 1) + " integers between them are all composite." : "This gap fails: " + r.bad.map(i => "p + " + i).slice(0, 5).join(", ") + ".") +
      tokens([[n0(g.gap - 1), "Integers between the two primes"], [n0(count(f => f > 0)), "Ruled out by a factor below 2,000"], [n0(count(f => f <= 0)), "Ruled out by the full test"], [r.done ? Math.max(1, Math.round(r.ms)) + " ms" : "…", "Time on this computer"]]) +
      '<section class="plate"><h3>Every integer from p to q</h3><div class="viz-scroll medium"><svg viewBox="0 0 ' + (cols * size + 8) + " " + (Math.ceil(r.factors.length / cols) * size + 8) + '" role="img" aria-label="Integers of the gap by smallest factor">' + cells + "</svg></div>" + keys([[C.gold, "Prime endpoint"], ...bands.map(b => [b[1], (b[0].startsWith("No") ? "" : "Divisible by ") + b[0]])]) + "</section>" +
      '<section class="aside"><dl class="pairs"><dt>Lower prime p</dt><dd>' + code(g.lower) + "</dd><dt>Next prime q</dt><dd>" + code(g.q) + "</dd><dt>Gap · merit</dt><dd>" + n0(g.gap) + " · " + g.merit.toFixed(4) + "</dd><dt>Test</dt><dd>" + (known ? "Miller–Rabin with the first 13 primes, a proof below 3.3e24" : "Miller–Rabin with the first 13 primes, a strong probable-prime test at this size") + "</dd></dl></section>";
  }};

  const order = {key: "merit", down: true, page: 0};
  views["exact-records"] = {needs: "gaps", draw(s) {
    const text = value("records-find", "").replace(/[\s,]/g, ""), kind = value("records-kind", "all"), of = {lower: g => g.p, gap: g => g.gap, merit: g => g.merit, ticket: g => g.ticket ?? 0, height: g => g.height}[order.key];
    // Ranges chosen by the reader: a merit floor, a stretch of blocks, a stretch of tickets.
    const bound = id => { const x = value(id, ""); return x === "" || !Number.isFinite(Number(x)) ? null : Number(x); };
    const floorMerit = bound("records-merit"), [fromBlock, toBlock, fromTicket, toTicket] = ["records-block-a", "records-block-b", "records-ticket-a", "records-ticket-b"].map(bound);
    const within = (x, a, b) => (a === null || (num(x) && x >= a)) && (b === null || (num(x) && x <= b));
    const list = s.gaps.filter(g => (floorMerit === null || g.merit >= floorMerit) && within(g.height, fromBlock, toBlock) && within(g.ticket, fromTicket, toTicket) && (kind === "all" || (kind === "gold") === g.gold) && (!text || g.lower.includes(text) || String(g.q).includes(text) || String(g.ticket) === text || String(g.gap) === text)).sort((a, b) => (of(a) < of(b) ? -1 : of(a) > of(b) ? 1 : 0) * (order.down ? -1 : 1));
    const size = 25, pages = Math.max(1, Math.ceil(list.length / size)); order.page = Math.min(order.page, pages - 1);
    const heads = [["", "#"], ["lower", "Lower prime p"], ["", "Next prime q"], ["gap", "Gap"], ["merit", "Merit"], ["ticket", "Ticket"], ["height", "Block"], ["", "Published as"]].map(([k, t]) => k ? '<button type="button" class="sort" data-sort="' + k + '">' + t + (order.key === k ? order.down ? " ↓" : " ↑" : "") + "</button>" : t);
    const top = best(s), long = s.gaps.reduce((a, g) => g.gap > a.gap ? g : a, s.gaps[0]), golds = s.gaps.filter(g => g.gold).length;
    wanted = {tone: top.gold ? "gold" : "note", text: "Record: a gap of " + n0(top.gap) + " after a prime of " + top.lower.length + " digits, merit " + f2(top.merit) + (top.gold ? ", a Gold gap" : ""), sub: "Chance gives a merit this high to about one prime in " + sci(Math.exp(top.merit)) + ". " + n0(golds) + " of the " + n0(s.gaps.length) + " published gaps are Gold; they are marked in the list.", facts: [[f2(top.merit), "Record merit"], [n0(golds) + " Gold", "Of " + n0(s.gaps.length) + " published gaps"], [n0(long.gap), "Longest gap"]]};
    return tokens([[n0(s.gaps.length), "Published gaps"], [n0(s.gaps.filter(g => g.gold).length), "Gold gaps"], [f2(top.merit), "Highest merit · gap " + n0(top.gap)], [n0(long.gap), "Longest gap · merit " + f2(long.merit)]]) +
      (list.length ? table(heads, list.slice(order.page * size, (order.page + 1) * size).map((g, i) => gapRow(g, n0(order.page * size + i + 1))), "Published gaps") : verdict("No published gap matches this search.")) +
      '<div class="tools pager"><button type="button" data-page="-1"' + (order.page ? "" : " disabled") + ">Previous</button><span>Page " + n0(order.page + 1) + " of " + n0(pages) + " · " + plural(list.length, "gap") + '</span><button type="button" data-page="1"' + (order.page + 1 < pages ? "" : " disabled") + ">Next</button></div>";
  }};

  // Six published curves, recomputed. li(x) stands for the count of primes; Kourbatov–Wolf trends as in arXiv:2002.02115.
  const li = lx => { let s = 0.5772156649015329 + Math.log(lx), t = 1; for (let k = 1; k < 600; k++) { t *= lx / k; s += t / k; if (k > lx && t / k < s * 1e-16) break; } return s; };
  const at = lx => { const n = li(lx), lnN = Math.log(n); return {a: Math.exp(lx) / n, lnN, lx}; };
  const curves = [["average", "Average gap ln x", "#9fb4b7", v => v.lx], ["cramer", "Cramér (ln x)²", "#ffb762", v => v.lx ** 2], ["kw-max", "Kourbatov–Wolf, maximal gaps", "#72ccef", v => v.a * (2 * v.lnN - v.lx)], ["kw-first", "Kourbatov–Wolf, first occurrences", "#a9de82", v => v.a * (2 * v.lnN - v.lx + 3 - 1.58 * Math.log(v.lx))],
    ["firoozbakht", "Firoozbakht", "#e6a1ec", v => Math.exp(v.lx) * Math.expm1(v.lx / Math.exp(v.lnN))], ["nicholson", "Nicholson", "#9d9dee", v => v.a * Math.log(v.lnN * Math.exp(v.lnN))], ["farhadian", "Farhadian", "#f3a489", v => v.a * (v.lx + Math.log(v.lnN) - Math.log(v.lx))]];
  const off = new Set();
  window.pgnScaleCurves = x => Object.fromEntries(curves.map(c => [c[0], c[3](at(Math.log(x)))]));
  views["gap-scale"] = {needs: "", draw(s) {
    const log = value("scale-axis", "log") === "log", Yv = v => log ? Math.log10(Math.max(1, v)) : v, first = data.firstPairs.filter(p => p.p > 2).map(p => ({x: Math.log10(p.p), y: Yv(p.d), t: "Exact sieve · gap " + p.d + " first at " + n0(p.p)}));
    const chain = shownGaps(s).map(g => ({x: g.ln / Math.LN10, y: Yv(g.gap), t: describe(g), gap: g})), here = s.gaps.length ? best(s).ln / Math.LN10 : 20;
    const xs = Array.from({length: 291}, (_, i) => 1 + i / 10), lines = curves.map(c => [c, xs.filter(x => x >= 2.2 || ["average", "cramer"].includes(c[0])).map(x => [x, Yv(c[3](at(x * Math.LN10)))])]);
    const place = Number(value("scale-at", "0")) || here;
    if (s.gaps.length) { const long = s.gaps.reduce((a, g) => g.gap > a.gap ? g : a, s.gaps[0]), share = long.gap / long.ln ** 2; wanted = {tone: share < 1 ? "chance" : "above", text: share < 1 ? "Every gap stays under the Cramér scale: the longest reaches " + Math.round(100 * share) + " % of (ln x)²" : "The longest gap passes the Cramér scale (ln x)²", sub: "Gap " + n0(long.gap) + " after a prime of " + long.lower.length + " digits: " + (long.gap / long.ln).toFixed(1) + " times the average gap there. No curve here is a proved bound.", facts: [[n0(long.gap), "Longest published gap"], [(long.gap / long.ln).toFixed(1) + " ×", "The average gap there"], [Math.round(100 * share) + " %", "Of the Cramér scale (ln x)²"]]}; }
    return '<div class="tools" id="model-picks" role="group" aria-label="Curves on the chart">' + curves.map(c => '<label><input type="checkbox" data-curve="' + c[0] + '"' + (off.has(c[0]) ? "" : " checked") + '><i style="--swatch:' + c[2] + '"></i>' + esc(c[1]) + "</label>").join("") + "</div>" +
      chart("scale-" + (log ? "log" : "linear"), {title: "Gap length against the size of its prime", h: 420, x: [0, 30], y: [0, log ? Math.log10(6000) : 5000], xl: "Size of the prime x", yl: "Gap length", xlog: true, record: p => "Longest published · gap " + n0(p.gap.gap),
        tags: [["average", "Average gap ln x"], ["cramer", "Cramér (ln x)²"]].filter(([k]) => !off.has(k)).map(([k, name]) => ({x: 29.6, y: Yv(curves.find(c => c[0] === k)[3](at(29.6 * Math.LN10))), text: name, color: curves.find(c => c[0] === k)[2], anchor: "end", dy: -8})), ylog: log, zoomY: true, small: true, min: 1e-5, xf: v => tenth(v, windowOf("scale-" + (log ? "log" : "linear"))), yf: v => log ? n0(Math.round(10 ** v)) : n0(Math.round(v)), pts: [...chain, ...first],
        keys: [[C.data, "Exact sieve to 2,000,000: first gap of each length"], [C.gold, s.source === "own" ? "Your gaps" : "Gaps published on the chain"]],
        draw: (X, Y) => lines.filter(([c]) => !off.has(c[0])).map(([c, l]) => path(l, X, Y, c[2], 'stroke-dasharray="' + (c[0] === "average" ? "none" : "7 4") + '"')).join("") + dots(first, X, Y, 1.4, C.data) + dots(chain, X, Y, 1.4, C.gold, .8)}) + (s.gaps.length ? "" : status(s)) +
      '<section class="plate"><div class="plate-head"><h3>The models at x = ' + tenth(place, 1) + "</h3></div>" + table(["Curve", "Meaning", "Gap length"], curves.map(c => '<tr><th scope="row">' + esc(c[1]) + "</th><td>" + {average: "Mean distance between primes", cramer: "Scale of the largest gaps", "kw-max": "Descriptive trend", "kw-first": "Fitted trend", firoozbakht: "Conjectured ceiling", nicholson: "Conjectured ceiling", farhadian: "Conjectured ceiling"}[c[0]] + "</td><td>" + c[3](at(place * Math.LN10)).toFixed(1) + "</td></tr>"), "Model values") +
      meta('Sources: <a target="_blank" rel="noopener noreferrer" href="https://doi.org/10.4064/aa-2-1-23-46">Cramér</a> · <a target="_blank" rel="noopener noreferrer" href="https://arxiv.org/html/2002.02115">Kourbatov–Wolf</a> · <a target="_blank" rel="noopener noreferrer" href="https://www.mdpi.com/2227-7390/7/8/691">Visser, formulas 11–13</a>. None of these curves is a proved bound.') + "</section>";
  }};

  let firstPick = 0;
  views["first-known"] = {needs: "", draw(s) {
    const mode = value("first-mode", "prefix");
    if (mode === "prefix") {
      const pairs = data.firstPairs, pts = pairs.map(p => ({x: p.d, y: Math.log10(p.p), t: "Gap " + p.d + " · first at " + n0(p.p) + " → " + n0(p.q), go: () => { firstPick = p.d; draw(); }})), max = Math.max(...pairs.map(p => p.d)), chosen = pairs.find(p => p.d === firstPick) || pairs.at(-1);
      const longest = pairs.find(p => p.d === max);
      wanted = {tone: "note", text: "The longest gap below 2,000,000 is " + n0(max) + ", first met after the prime " + n0(longest.p), sub: pairs.length + " different gap lengths occur below 2,000,000; each dot is the first prime after which a gap of that length appears. Proved by an exhaustive sieve on this computer.", facts: [[n0(pairs.length), "Gap lengths found"], [n0(max), "Longest gap"], [n0(longest.p), "Its first prime, proved"]]};
      return tokens([[n0(pairs.length), "Gap lengths found below 2,000,000"], [n0(max), "Longest gap below 2,000,000"], [n0(chosen.d), "Chosen length"], [n0(chosen.p), "Its first prime, proved"]]) +
        chart("first-sieve", {title: "First prime of each gap length", h: 320, tags: [{x: max, y: Math.log10(pairs.at(-1).p), text: "Longest below 2,000,000: gap " + n0(max), color: "#fff6c9", anchor: "end", dy: -12}], x: [0, max + 4], y: [0, 6.5],  ylog: true, xl: "Gap length", yl: "First prime", xWhole: true, yWhole: true, min: .05, yf: v => tenth(v, 1), pts, keys: [[C.data, "Proved by the exhaustive sieve"], [C.gold, "Chosen length"]], draw: (X, Y) => dots(pts, X, Y, 1.8, C.data) + dots([{x: chosen.d, y: Math.log10(chosen.p)}], X, Y, 6, C.gold)});
    }
    if (!s.gaps.length) return status(s);
    const by = new Map(); for (const g of s.gaps) { const e = by.get(g.gap); if (!e) by.set(g.gap, {n: 1, g, first: g.height}); else { e.n++; e.first = Math.min(e.first, g.height); if (g.p < e.g.p) e.g = g; } }
    const list = [...by.entries()].sort((a, b) => a[0] - b[0]), most = Math.max(...list.map(e => e[1].n)), pts = list.map(([d, e]) => ({x: d, y: e.n, t: "Gap " + n0(d) + " · found " + plural(e.n, "time") + " · smallest prime " + e.g.lower, gap: e.g})), lo = list[0][0], hi = list.at(-1)[0];
    const even = Array.from({length: (hi - lo) / 2 + 1}, (_, i) => lo + 2 * i), missing = even.filter(d => !by.has(d));
    return tokens([[n0(list.length), "Different lengths found"], [n0(lo) + " – " + n0(hi), "Shortest and longest"], [n0(missing.length), "Even lengths between them not seen yet"], [missing.length ? n0(missing[0]) : "—", "Smallest one missing"]]) +
      chart("first-chain", {title: "Gap lengths found on the chain", h: 320, x: [lo - 4, hi + 4], y: [0, most + 1], xl: "Gap length", yl: "Times found", xWhole: true, yWhole: true, min: .02, pts, keys: [[C.data, "Length divisible by 6"], [C.blue, "Other length"]], draw: (X, Y, d) => list.map(([g, e]) => '<rect x="' + (X(g) - Math.max(.8, (X(2) - X(0)) * .4)).toFixed(1) + '" y="' + Y(e.n).toFixed(1) + '" width="' + Math.max(1.6, (X(2) - X(0)) * .8).toFixed(1) + '" height="' + (Y(0) - Y(e.n)).toFixed(1) + '" fill="' + (g % 6 ? C.blue : C.data) + '"/>').join("")}) +
      table(["Gap", "Times found", "Smallest lower prime on this chain", "First block"], list.slice(-25).reverse().map(([d, e]) => '<tr data-lower="' + e.g.lower + '" tabindex="0"><td>' + n0(d) + "</td><td>" + n0(e.n) + "</td><td>" + code(e.g.lower) + "</td><td>" + (e.g.own ? "—" : n0(e.first)) + "</td></tr>"), "Longest lengths found");
  }};

  // How close together the large gaps lie (Robert, 22 Dec 2026): the gaps of at least a chosen length, taken two by two along each
  // ticket. The distance shown runs from the end of one gap to the start of the next one; chance is judged from start to start, where
  // two gaps that share a prime are not at zero. For n gaps dropped at random in a range of width
  // W, a given pair of neighbours lies closer than d with probability 1 − (1 − d/W)ⁿ.
  views["close-pairs"] = {needs: "gaps", draw(s) {
    const g = grid(); if (!g) return status(s);
    const typedMin = Number(value("pairs-min", "0")), min = Number.isFinite(typedMin) && typedMin > 0 ? typedMin : 0, far = value("pairs-order", "close") === "far", W = Number(g.w), pairs = [], sizes = [];
    let used = 0;
    for (const [t, all] of s.byTicket) {
      const row = all.filter(x => x.gap >= min).sort((a, b) => a.p < b.p ? -1 : a.p > b.p ? 1 : 0).filter((x, i, l) => !i || l[i - 1].p !== x.p); used += row.length;
      if (row.length > 1) sizes.push(row.length);
      for (let i = 1; i < row.length; i++) pairs.push({t, a: row[i - 1], b: row[i], d: Number(row[i].p - row[i - 1].q)});
    }
    const shortest = s.gaps.reduce((m, x) => Math.min(m, x.gap), Infinity), longest = s.gaps.reduce((m, x) => Math.max(m, x.gap), 0);
    if (!pairs.length) return verdict("No range holds two gaps of length " + n0(min) + " or more. The gaps read here run from " + n0(shortest) + " to " + n0(longest) + ": choose a smaller length.");
    pairs.sort((a, b) => (far ? b.d - a.d : a.d - b.d) || b.a.gap + b.b.gap - a.a.gap - a.b.gap);
    const nearer = d => sum(sizes.map(n => (n - 1) * -Math.expm1(n * Math.log1p(-Math.min(d / W, 1 - 1e-12))))), chance = d => far ? pairs.length - nearer(d) : nearer(d);
    const from = x => x.d + x.a.gap, times = v => v >= 100 ? n0(Math.round(v)) : v >= 1 ? v.toFixed(1) : Number(v.toPrecision(2)).toString(), top = pairs[0], span = d => d >= 1e6 ? sci(d) : n0(d);
    const pts = pairs.map(x => ({x: Math.min(x.a.gap, x.b.gap), y: Math.log10(Math.max(1, x.d)), t: "Ticket " + n0(x.t) + " · gaps " + n0(x.a.gap) + " and " + n0(x.b.gap) + " · " + span(x.d) + " apart", gap: x.a.gap >= x.b.gap ? x.a : x.b}));
    const X0 = pts.reduce((m, p) => Math.min(m, p.x), Infinity), X1 = pts.reduce((m, p) => Math.max(m, p.x), 0), Y0 = pts.reduce((m, p) => Math.min(m, p.y), Infinity), Y1 = pts.reduce((m, p) => Math.max(m, p.y), 0);
    const words = (far ? "The two neighbours furthest apart lie " : "The two closest gaps lie ") + span(top.d) + " apart, in ticket " + n0(top.t) + ": lengths " + n0(top.a.gap) + " and " + n0(top.b.gap) + ". Random positions would give " + times(chance(from(top))) + (far ? " pairs at least that far apart." : " pairs at least that close.");
    return verdict(words) + tokens([[n0(used), min ? "Gaps of length " + n0(min) + " or more" : "Gaps of every length read"], [n0(pairs.length), "Pairs of neighbours in the same range"], [span(pairs[Math.floor(pairs.length / 2)].d), "Median distance"], [n0(shortest) + " – " + n0(longest), "Lengths read"]]) +
      chart("pairs", {title: "Distance between neighbours against their size", h: 320, x: [X0 - 4, X1 + 4], y: [Math.max(0, Y0 - .3), Y1 + .3], ylog: true, small: true, zoomY: true, xl: "Length of the smaller gap of the pair", yl: "Distance between the two gaps", xWhole: true, min: 1e-4, yf: v => tenth(v, windowY("pairs")), pts, keys: [[C.data, "Two neighbouring gaps of one range"], [C.gold, far ? "The 10 furthest apart" : "The 10 closest"]], draw: (X, Y) => dots(pts.slice(10), X, Y, 1.4, C.data, .8) + dots(pts.slice(0, 10), X, Y, 2.4, C.gold)}) +
      table(["#", "Ticket", "First gap", "Its lower prime", "Next gap", "Its lower prime", "Distance", far ? "Pairs this far, random positions" : "Pairs this close, random positions"], pairs.slice(0, 50).map((x, i) => '<tr data-lower="' + x.a.lower + '" tabindex="0"><td>' + (i + 1) + "</td><td>" + n0(x.t) + "</td><td>" + n0(x.a.gap) + "</td><td>" + code(x.a.lower) + "</td><td>" + n0(x.b.gap) + "</td><td>" + code(x.b.lower) + "</td><td>" + n0(x.d) + "</td><td>" + times(chance(from(x))) + "</td></tr>"), far ? "Neighbours furthest apart" : "Closest gaps") +
      meta("The 50 " + (far ? "widest" : "closest") + " pairs. The distance runs from the end of the first gap to the start of the next one. " + (s.source === "own" ? "A report keeps its 100 largest gaps: below that size, neighbours are missing." : "The chain publishes the largest gaps of each range only: smaller gaps between two of them are not listed."));
  }};

  const seriesOf = (s, what) => what === "registered" || what === "delay" ? tickets().filter(r => what !== "delay" || r.row.settled !== null).map(r => [r.t, what === "delay" ? r.row.settled - r.row.registered : r.row.registered]).sort((a, b) => a[0] - b[0]) :
    complete(s).map(([t, gaps]) => [t, what === "count" ? (s.source === "own" ? gaps.length : gaps.filter(g => !g.gold).length) : Math.max(...gaps.map(g => g.merit))]).sort((a, b) => a[0] - b[0]);
  const seriesName = {merit: "Best merit of each range", count: "Near misses of each range", delay: "Blocks until the audits settled", registered: "Block of registration"};
  views["fold"] = {needs: "gaps", draw(s) {
    const what = value("lag-series", "merit"), full = seriesOf(s, what), list = full.slice(-2000), v = list.map(x => x[1]);
    if (v.length < 12) return short(v.length, 12, "tickets whose near misses are published");
    const lags = Array.from({length: Math.min(24, Math.floor(v.length / 3))}, (_, i) => i + 1), pick = Math.min(Number(value("lag-k", "8")) || 8, lags.length), corr = list => lags.map(k => correlation(list.slice(0, -k), list.slice(k)));
    const observed = corr(v), rnd = random(130), worlds = v.length > 600 ? 199 : 499, runs = Array.from({length: worlds}, () => corr(shuffle(v, rnd)));
    const band = lags.map((_, i) => { const l = runs.map(r => r[i]).sort((a, b) => a - b); return [l[Math.floor(worlds * .025)], l[Math.floor(worlds * .975)], mean(l), Math.sqrt(mean(l.map(x => (x - mean(l)) ** 2)))]; }), z = observed.map((r, i) => (r - band[i][2]) / band[i][3]), far = Math.max(...z.map(Math.abs)), beats = runs.filter(r => Math.max(...r.map((x, i) => Math.abs((x - band[i][2]) / band[i][3]))) >= far).length, pv = (beats + 1) / (worlds + 1), strong = z.findIndex(x => Math.abs(x) === far);
    const lo = Math.min(...v), hi = Math.max(...v), size = Math.min(24, Math.floor(880 / pick)), drawn = list.slice(-Math.floor(24 * pick));
    return verdict(pv < .05 ? "Lag " + lags[strong] + " stands out even after looking at " + lags.length + " lags: only " + pct(pv) + " of shuffled orders go as far." : "No lag stands out: " + pct(pv) + " of shuffled orders hold a lag at least as strong, after looking at " + lags.length + ".") +
      tokens([[n0(v.length), "Tickets in the series"], [observed[pick - 1].toFixed(2), "Correlation at lag " + pick], [signed(z[pick - 1]), "Against shuffled orders"], [n0(worlds), "Shuffled orders"]]) +
      '<section class="plate"><h3>' + esc(seriesName[what]) + " · folded at lag " + pick + '</h3><div class="viz-scroll"><svg viewBox="0 0 ' + (pick * size + 8) + " " + (Math.ceil(drawn.length / pick) * size + 8) + '" style="max-width:' + (pick * size + 8) + 'px" role="img" aria-label="Series folded at the lag">' + drawn.map(([t, x], i) => '<rect x="' + (4 + i % pick * size) + '" y="' + (4 + Math.floor(i / pick) * size) + '" width="' + (size - 2) + '" height="' + (size - 2) + '" rx="2" fill="' + C.data + '" fill-opacity="' + (.12 + .88 * (hi > lo ? (x - lo) / (hi - lo) : 1)).toFixed(2) + '"><title>Ticket ' + n0(t) + " · " + (Number.isInteger(x) ? n0(x) : f2(x)) + "</title></rect>").join("") + "</svg></div></section>" +
      chart("lags-" + what, {title: "Correlation at each lag", h: 260, x: [.5, lags.length + .5], y: [Math.min(-.5, ...observed) - .05, Math.max(.5, ...observed) + .05], xl: "Lag, in tickets of the series", yl: "Correlation", xWhole: true, min: .2, pts: lags.map((k, i) => ({x: k, y: observed[i], t: "Lag " + k + " · correlation " + observed[i].toFixed(3) + " · " + signed(z[i])})), keys: [[C.data, "This chain"], ["#5aa9e6", "95 % of shuffled orders"]],
        draw: (X, Y) => lags.map((k, i) => '<rect x="' + X(k - .32).toFixed(1) + '" y="' + Y(band[i][1]).toFixed(1) + '" width="' + (X(.64) - X(0)).toFixed(1) + '" height="' + (Y(band[i][0]) - Y(band[i][1])).toFixed(1) + '" fill="#5aa9e6" fill-opacity=".25"/><rect x="' + X(k - .16).toFixed(1) + '" y="' + Math.min(Y(0), Y(observed[i])).toFixed(1) + '" width="' + (X(.32) - X(0)).toFixed(1) + '" height="' + Math.abs(Y(0) - Y(observed[i])).toFixed(1) + '" fill="' + (k === pick ? C.gold : C.data) + '"/>').join("") + '<path d="M' + X(0) + " " + Y(0) + "H" + X(99) + '" stroke="' + C.line + '"/>'});
  }};

  views["gap-heatmap"] = {needs: "gaps", draw(s) {
    const list = s.gaps.filter(g => g.ticket !== null), cols = Number(value("heat-cols", "10")), all = list.map(g => g.gap).sort((a, b) => a - b), last = Math.max(...list.map(g => g.ticket));
    if (list.length < 40) return short(list.length, 40, "published gaps");
    const cuts = [.0, .25, .5, .7, .85, .95].map(q => all[Math.floor(q * (all.length - 1))]).filter((v, i, l) => !i || v > l[i - 1]), rowOf = g => { let i = cuts.length - 1; while (i && g.gap < cuts[i]) i--; return i; }, colOf = g => Math.min(cols - 1, Math.floor((g.ticket - 1) / last * cols));
    const a = list.map(rowOf), b = list.map(colOf), count = (x, y) => { const m = Array.from({length: cuts.length}, () => new Array(cols).fill(0)); x.forEach((r, i) => m[r][y[i]]++); return m; }, m = count(a, b), rows = m.map(sum), totals = m[0].map((_, j) => sum(m.map(r => r[j]))), e = (i, j) => rows[i] * totals[j] / list.length;
    const chi = t => sum(t.flatMap((r, i) => r.map((v, j) => e(i, j) ? (v - e(i, j)) ** 2 / e(i, j) : 0))), seen = chi(m), rnd = random(131), worlds = list.length > 5000 ? 99 : 299, worse = Array.from({length: worlds}, () => chi(count(shuffle(a, rnd), b))).filter(v => v >= seen).length, pv = (worse + 1) / (worlds + 1), top = Math.max(...m.flat());
    return verdict(pv < .05 ? "Length and place are linked beyond chance: only " + pct(pv) + " of shuffled worlds are as uneven." : "Length and place look independent: " + pct(pv) + " of shuffled worlds are at least as uneven.") + tokens([[n0(list.length), "Published gaps"], [cuts.length + " × " + cols, "Lengths × stretches"], [seen.toFixed(1), "Chi-squared"], [n0(worlds), "Shuffled worlds"]]) +
      '<div class="table-scroll heat"><table><thead><tr><th scope="col">Gap length</th>' + totals.map((_, j) => '<th scope="col">' + n0(Math.floor(j * last / cols) + 1) + "–" + n0(Math.floor((j + 1) * last / cols)) + "</th>").join("") + '<th scope="col">All</th></tr></thead><tbody>' + m.map((r, i) => [i, r]).reverse().map(([i, r]) => '<tr><th scope="row">' + n0(cuts[i]) + (i + 1 < cuts.length ? " – " + n0(cuts[i + 1] - 2) : " – " + n0(all.at(-1))) + "</th>" + r.map((v, j) => { const x = e(i, j), z = x ? (v - x) / Math.sqrt(x * (1 - rows[i] / list.length) * (1 - totals[j] / list.length) || 1) : 0; return '<td title="' + n0(v) + " gaps · " + x.toFixed(1) + " expected · " + signed(z) + '" style="background:rgba(105,239,197,' + (v ? .1 + .6 * v / top : 0).toFixed(3) + ")" + (Math.abs(z) > 3 ? ";outline:2px solid #f5c542;outline-offset:-2px" : "") + '">' + (v || "") + "</td>"; }).join("") + "<td>" + n0(rows[i]) + "</td></tr>").join("") + '<tr><th scope="row">All</th>' + totals.map(v => "<td>" + n0(v) + "</td>").join("") + "<td>" + n0(list.length) + "</td></tr></tbody></table></div>" + meta("Columns are stretches of tickets on the number line.");
  }};

  views["pattern-lab"] = {needs: "gaps", draw(s) {
    const done = sample(s).by, bins = Number(value("pattern-bins", "16")), last = Math.max(...done.map(d => d[0]));
    if (done.length < 10) return short(done.length, 10, "tickets whose near misses are published");
    const count = new Array(bins).fill(0), work = new Array(bins).fill(0); for (const [t, gaps] of done) { const i = Math.min(bins - 1, Math.floor((t - 1) / last * bins)); count[i] += gaps.length; work[i]++; }
    const total = sum(count), flat = total / bins, rate = total / done.length, chart2 = (id, title, yl, vals, expected, spread) => { const top = Math.max(...vals, ...vals.map((_, i) => expected(i) + 2 * spread(i))) * 1.1; return chart(id + bins, {title, h: 250, lines: [{y: expected(0), text: "Chance average " + (expected(0) >= 100 ? n0(Math.round(expected(0))) : expected(0).toFixed(1)), color: "#5aa9e6"}], x: [0, bins], y: [0, top], xl: "Stretch of the number line", yl, xWhole: true, min: .2, xf: v => v < bins ? "ticket " + n0(Math.floor(v * last / bins) + 1) : "", pts: vals.map((v, i) => ({x: i + .5, y: v, t: n0(count[i]) + " gaps · " + plural(work[i], "ticket") + " published"})), keys: [[C.data, "This chain"], ["#5aa9e6", "Expected by chance, ± 2 σ"]],
      draw: (X, Y) => vals.map((v, i) => { const out = work[i] && Math.abs(v - expected(i)) > 2 * spread(i); return '<rect x="' + X(i + .12).toFixed(1) + '" y="' + Y(v).toFixed(1) + '" width="' + (X(.76) - X(0)).toFixed(1) + '" height="' + (Y(0) - Y(v)).toFixed(1) + '" fill="' + (out ? C.warm : C.data) + '"/>' + (spread(i) ? '<rect x="' + X(i + .04).toFixed(1) + '" y="' + Y(expected(i) + 2 * spread(i)).toFixed(1) + '" width="' + (X(.92) - X(0)).toFixed(1) + '" height="' + (Y(Math.max(0, expected(i) - 2 * spread(i))) - Y(expected(i) + 2 * spread(i))).toFixed(1) + '" fill="#5aa9e6" fill-opacity=".22" stroke="#5aa9e6" stroke-opacity=".6" stroke-dasharray="3 3"/>' : ""); }).join("")}); };
    const rawOut = count.filter(v => Math.abs(v - flat) > 2 * Math.sqrt(flat)).length, per = count.map((c, i) => work[i] ? c / work[i] : 0), outs = per.filter((v, i) => work[i] && Math.abs(v - rate) > 2 * Math.sqrt(rate / work[i])).length, searched = work.filter(Boolean).length;
    wanted = {tone: outs <= Math.max(1, Math.ceil(.1 * searched)) ? "chance" : "above", text: outs <= Math.max(1, Math.ceil(.1 * searched)) ? "The raw pattern is coverage, not rhythm: per range searched the stretches are like chance" : "Part of the pattern is not coverage: some stretches stay above chance per range", sub: "Raw counts: " + n0(rawOut) + " of " + bins + " stretches leave the band. Per ticket searched: " + n0(outs) + " of " + searched + ".", facts: [[n0(rawOut) + " of " + bins, "Stretches outside the band, raw"], [n0(outs) + " of " + searched, "Outside it per range searched"], [rate.toFixed(1), "Gaps per range"]]};
    return '<div class="stack-charts">' + chart2("raw", "Raw count of gaps", "Gaps", count, () => flat, () => Math.sqrt(flat)) + chart2("rate", "Gaps per range searched", "Gaps per range", per, () => rate, i => work[i] ? Math.sqrt(rate / work[i]) : 0) + "</div>" + tokens([[n0(done.length), "Tickets with all their near misses published"], [n0(total), "Their gaps"], [rate.toFixed(1), "Gaps per range"], [n0(bins - searched), "Stretches without such a ticket"]]);
  }};

  views["two-orders-v2"] = {needs: "tickets", draw() {
    const rows = tickets().sort((a, b) => a.t - b.t), n = rows.length, inChain = rows.map((r, i) => [r.row.registered, i]).sort((a, b) => a[0] - b[0] || a[1] - b[1]), rank = new Array(n); inChain.forEach(([, i], k) => { rank[i] = k; });
    const pts = rows.map((r, i) => ({x: i + 1, y: rank[i] + 1, t: "Ticket " + n0(r.t) + " · " + n0(i + 1) + " on the number line, " + n0(rank[i] + 1) + " in the chain · block " + n0(r.row.registered), go: () => openTicket(r.t)})), d2 = sum(rank.map((r, i) => (r - i) ** 2)), rho = n > 1 ? 1 - 6 * d2 / (n * (n * n - 1)) : 1, shift = rank.map((r, i) => Math.abs(r - i));
    wanted = {tone: "note", text: rho > .7 ? "The chain registers tickets almost in the order of the number line (ρ = " + rho.toFixed(2) + ")" : Math.abs(rho) < .3 ? "The chain registers tickets in an order unrelated to the number line (ρ = " + rho.toFixed(2) + ")" : "The chain's order follows the number line only in part (ρ = " + rho.toFixed(2) + ")", sub: "Each dot is a ticket: its rank on the number line across, its rank in the chain up. On the diagonal, the two orders agree.", facts: [[rho.toFixed(3), "Rank correlation"], [n0(Math.round(mean(shift))), "Mean distance between ranks"], [n0(shift.filter(v => v <= 5).length) + " of " + n0(n), "Tickets within five ranks"]]};
    return tokens([[n0(n), "Tickets"], [rho.toFixed(3), "Rank correlation"], [n0(Math.round(mean(shift))), "Mean distance between the two ranks"], [n0(shift.filter(v => v <= 5).length), "Tickets within five ranks"]]) +
      chart("orders", {title: "Two ranks of each ticket", h: 400, badge: () => ({text: "ρ = " + rho.toFixed(3), color: C.data}), tags: [{x: n * .62, y: n * .62, text: "Same rank in both orders", color: C.line, dy: 22}], x: [0, n + 1], y: [0, n + 1], xl: "Rank on the number line", yl: "Rank in the chain", xWhole: true, yWhole: true, zoomY: true, min: .03, pts, keys: [[C.data, "Ticket"], [C.line, "Same rank in both orders"]], draw: (X, Y) => path([[0, 0], [n + 1, n + 1]], X, Y, C.line, 'stroke-dasharray="5 5"') + dots(pts, X, Y, 3, C.data, .85)});
  }};

  verdicts["merit-tail"] = s => { const e = excess(s); if (e.n < 20) return null; const tone = toneOf(e.z), top = best(s), words = tone === "chance" ? "fall as fast as chance predicts" : tone === "above" ? "run higher than chance predicts" : "run lower than chance predicts";
    return {tone, text: ours(s) + " merits " + words + " (" + signed(e.z) + ")", sub: (s.source === "chain" && sample(s).golds.length ? "Near misses" : "Merits") + " average " + e.seen.toFixed(3) + " above the floor; random primes give " + e.want.toFixed(3) + ". Distance: " + signed(e.z) + ", " + zone(e.z) + ".", facts: [[f2(top.merit), "Record merit"], [signed(e.z), "Distance from chance"], [n0(e.n), "Near misses measured"]]}; };
  views["merit-tail"] = {needs: "gaps", draw(s) {
    const merits = s.gaps.map(g => g.merit).sort((a, b) => b - a), n = merits.length, top = merits[0], e = excess(s); if (e.n < 20) return short(e.n, 20, "near misses");
    const law = m => e.total * Math.exp(-(m - e.low)), low = merits.at(-1), end = Math.max(top, e.low + Math.log(e.total)) + 1, lg = v => Math.log10(Math.max(.3, v)), by = new Map(s.gaps.map(g => [g.merit, g]));
    const pts = merits.slice(0, 4000).map((m, i) => ({x: m, y: lg(i + 1), t: plural(i + 1, "gap") + " with a merit of " + f2(m) + " or more · expected " + law(m).toFixed(1), gap: by.get(m)})), xs = Array.from({length: 80}, (_, i) => e.low + (end - e.low) * i / 79);
    const band = xs.map(x => [x, lg(law(x) + 2 * Math.sqrt(law(x)))]).concat(xs.map(x => [x, lg(Math.max(.3, law(x) - 2 * Math.sqrt(law(x))))]).reverse()), gold = s.source === "chain" && sample(s).golds.length;
    return tokens([[n0(n), "Published gaps"], [f2(gold ? low : e.low), gold ? "Lowest merit published" : "Merit above which your reports are complete"], [f2(top), "Highest merit"], gold ? [n0(gold) + " for " + law(e.high).toFixed(1), "Gold gaps, found and expected"] : [law(Math.floor(top)).toFixed(1), "Expected at merit " + Math.floor(top) + " or more"]]) +
      chart("merit-tail", {title: "Gaps at or above each merit", h: 340, recordBy: "x", record: p => "Record · gap " + n0(p.gap.gap) + " · merit " + f2(p.gap.merit), badge: () => ({text: signed(e.z) + " from chance", color: TC[toneOf(e.z)]}), tags: [{x: e.low + (end - e.low) * .22, y: lg(law(e.low + (end - e.low) * .22)), text: "Chance: the exponential law", color: C.pink, dy: -12}], x: [Math.floor(low * 2) / 2, end], y: [-.5, lg(n) + .2], xl: "Merit", yl: "Number of gaps", ylog: true, yf: v => Number.isInteger(v) ? n0(10 ** v) : "", min: .05, pts, keys: [[C.data, "This chain"], [C.pink, "Exponential law (Cramér)"], ["#5aa9e6", "± 2 σ"]], draw: (X, Y) => '<path d="' + band.map(([x, y], i) => (i ? "L" : "M") + X(x).toFixed(1) + " " + Y(y).toFixed(1)).join("") + 'Z" fill="#5aa9e6" fill-opacity=".18"/>' + (gold ? '<path d="M' + X(e.high).toFixed(1) + " 0V" + Y(-.5).toFixed(1) + '" stroke="' + C.gold + '" stroke-dasharray="4 4"/><text class="axis" x="' + (X(e.high) + 6).toFixed(1) + '" y="30">Gold from here</text>' : "") + path(xs.map(x => [x, lg(law(x))]), X, Y, C.pink, 'stroke-dasharray="7 4"') + path(pts.flatMap((p, i) => i ? [[p.x, pts[i - 1].y], [p.x, p.y]] : [[p.x, -.5], [p.x, p.y]]), X, Y, C.data)}) +
      (gold ? meta("A ticket publishes its list because it won a block: the list holds more Gold gaps than chance gives, so the law is measured on the near misses alone.") : "");
  }};

  // Retained-list ceiling: what each report of this computer declares against what its list keeps.
  let declared = null;
  views["cap"] = {needs: "", draw() {
    if (!declared) return verdict("Reading your reports…");
    if (declared.status !== "ready") return verdict("No report to show: " + declared.error);
    const rows = declared.rows.filter(r => Array.isArray(r) && big.test(r[1]) && big.test(r[3]) && Number.isSafeInteger(r[4]))
      .map(r => ({start: r[1], at: BigInt(r[1]), declared: Number(r[3]), kept: r[4]})).sort((a, b) => a.at < b.at ? -1 : a.at > b.at ? 1 : 0);
    if (!rows.length) return verdict("No report of this computer on this chain.");
    const total = sum(rows.map(r => r.declared)), kept = sum(rows.map(r => r.kept)), n = rows.length, top = Math.max(...rows.map(r => r.declared)), full = rows.filter(r => r.kept >= 100).length;
    const points = key => rows.map((r, i) => ({x: i + 1, y: r[key], t: "Report " + n0(i + 1) + " of " + n0(n) + " · " + n0(r.declared) + " gaps declared, " + n0(r.kept) + " kept"}));
    const high = points("declared"), low = points("kept");
    return verdict(n0(kept) + " of " + n0(total) + " declared gaps are kept in the lists: " + pct(total ? kept / total : 0) + ".") +
      tokens([[n0(n), "Reports read"], [n0(total), "Gaps declared"], [n0(kept), "Gaps kept"], [n0(full), "Lists at the ceiling of 100"]]) +
      chart("ceiling", {title: "Declared and kept, report by report", h: 320, x: [0, n + 1], y: [0, Math.max(top, 100) * 1.08], xl: "Reports, ordered along the number line", yl: "Gaps", xWhole: true, yWhole: true, min: .03, pts: high.concat(low),
        keys: [[C.data, "Declared by the report"], [C.gold, "Kept in its list"], [C.pink, "Ceiling: 100"]], draw: (X, Y) => path([[0, 100], [n + 1, 100]], X, Y, C.pink, 'stroke-dasharray="6 4"') + dots(high, X, Y, 3, C.data, .9) + dots(low, X, Y, 3, C.gold, .9)}) +
      table(["Report starts at", "Declared", "Kept", "Share kept"], rows.map(r => "<tr><td>" + spot(r.start) + "</td><td>" + n0(r.declared) + "</td><td>" + n0(r.kept) + "</td><td>" + pct(r.declared ? r.kept / r.declared : 0) + "</td></tr>"), "Declared and kept gaps of each report") +
      meta("Reports of this computer on the current chain (genesis " + esc(String(declared.genesis).slice(0, 8)) + "…). Declared: the sum of the 100 counts of the report, one per hundredth of its range. Kept: the exact pairs of its list." + (declared.more ? " The first 512 reports are shown." : "") + (declared.skipped ? " " + n0(declared.skipped) + " unreadable files are left out." : ""));
  }};

  views["cap-v2"] = {needs: "gaps", draw(s) {
    const counts = sample(s).by.map(([t, g]) => [g.length, t]), v = counts.map(c => c[0]); if (v.length < 8) return short(v.length, 8, "tickets whose near misses are published");
    const m = mean(v), spread = mean(v.map(x => (x - m) ** 2)) * v.length / (v.length - 1), ratio = spread / m, z = (ratio - 1) * Math.sqrt((v.length - 1) / 2), top = Math.max(...v), hist = Array.from({length: top + 2}, (_, k) => counts.filter(c => c[0] === k)), expected = hist.map((_, k) => v.length * poisson(k, m)), high = Math.max(...hist.map(h => h.length), ...expected) * 1.15;
    return verdict("Spread over mean: " + ratio.toFixed(2) + "; a Poisson law gives 1. Distance: " + signed(z) + ", " + zone(z) + ".") + tokens([[n0(v.length), "Tickets with their near misses published"], [m.toFixed(1), "On average per range"], [n0(top), "Most in one range"], [n0(s.byTicket.size - v.length), "Tickets still waiting for theirs"]]) +
      chart("per-ticket", {title: s.source === "own" ? "Ranges by number of large gaps" : "Ranges by number of near misses", h: 300, x: [-.5, top + 1.5], y: [0, high], xl: s.source === "own" ? "Large gaps of one range" : "Near misses of one range", yl: "Tickets", xWhole: true, yWhole: true, min: .1, pts: hist.map((h, k) => ({x: k, y: h.length, t: plural(h.length, "ticket") + " with " + plural(k, "gap") + " · expected " + expected[k].toFixed(1) + (h.length ? " · " + h.slice(0, 6).map(c => "ticket " + c[1]).join(", ") : "")})), keys: [[C.data, "This chain"], [C.pink, "Poisson law of the same mean"]],
        draw: (X, Y) => hist.map((h, k) => '<rect x="' + X(k - .4).toFixed(1) + '" y="' + Y(h.length).toFixed(1) + '" width="' + (X(.8) - X(0)).toFixed(1) + '" height="' + (Y(0) - Y(h.length)).toFixed(1) + '" fill="' + C.data + '"/>').join("") + path(expected.map((e, k) => [k, e]), X, Y, C.pink)});
  }};

  views["delays-v2"] = {needs: "tickets", draw() {
    const rows = tickets().sort((a, b) => a.row.registered - b.row.registered || a.t - b.t).slice(-2000), tip = live.meta.height, n = rows.length, waiting = rows.filter(r => r.row.settled === null).length, open = Array.from({length: tip + 1}, (_, h) => rows.filter(r => r.row.registered <= h && (r.row.settled === null || r.row.settled > h)).length), most = Math.max(...open);
    const pts = rows.map((r, i) => ({x: r.row.settled ?? tip, y: i + .5, t: "Ticket " + n0(r.t) + " · registered in block " + n0(r.row.registered) + (r.row.settled === null ? " · still under audit" : " · settled in block " + n0(r.row.settled)), go: () => openTicket(r.t)}));
    return tokens([[n0(n), "Tickets"], [n0(Math.max(0, ...rows.map(r => r.row.settled === null ? 0 : r.row.settled - r.row.registered))), "Longest audit, in blocks"], [n0(most), "Most tickets under audit at once"], [n0((live.meta.waiting || 0) + waiting), "Under audit now"]]) +
      chart("timeline", {title: "From registration to settled audits", h: Math.min(560, Math.max(260, 70 + n * 3)), x: [0, tip + 1], y: [0, n], xl: "Block", yl: "Tickets, by order of registration", xWhole: true, yWhole: true, min: .05, pts, keys: [[C.data, "Under audit"], [C.warm, "Audits settled"]], draw: (X, Y) => '<path d="' + rows.map((r, i) => "M" + X(r.row.registered).toFixed(1) + " " + Y(i + .5).toFixed(1) + "H" + Math.max(X(r.row.registered) + 1.5, X(r.row.settled ?? tip)).toFixed(1)).join("") + '" stroke="' + C.data + '" stroke-opacity=".7" stroke-width="' + Math.max(1.2, Math.min(8, (Y(0) - Y(1)) * .6)).toFixed(1) + '"/>' + dots(pts.filter((_, i) => rows[i].row.settled !== null), X, Y, 2.2, C.warm)}) +
      (!most ? meta("Every audit settled in the block that registered its ticket.") : chart("waiting", {title: "Tickets under audit at each block", h: 190, x: [0, tip + 1], y: [0, most + 1], xl: "Block", yl: "Tickets", xWhole: true, yWhole: true, min: .05, pts: open.map((v, h) => ({x: h + .5, y: v, t: "Block " + n0(h) + " · " + plural(v, "ticket") + " under audit"})), draw: (X, Y) => open.map((v, h) => '<rect x="' + X(h).toFixed(1) + '" y="' + Y(v).toFixed(1) + '" width="' + Math.max(.6, X(1) - X(0) - 1).toFixed(1) + '" height="' + (Y(0) - Y(v)).toFixed(1) + '" fill="' + C.blue + '"/>').join("")}));
  }};

  const mod = (g, q) => [Number(g.p % BigInt(q)), g.gap % q, Number(g.q % BigInt(q))], gcd = (a, b) => b ? gcd(b, a % b) : a;
  views["residue-flows"] = {needs: "gaps", draw(s) {
    const q = Number(value("flow-q", "30")), flows = new Map(), cols = [new Map(), new Map(), new Map()]; for (const g of s.gaps) { const r = mod(g, q); flows.set(r.join(), (flows.get(r.join()) || 0) + 1); r.forEach((v, i) => cols[i].set(v, (cols[i].get(v) || 0) + 1)); }
    const n = s.gaps.length, H = 460, pad = 5, X = [150, 490, 830], pos = cols.map(c => { const k = [...c.keys()].sort((a, b) => a - b), scale = (H - 40 - pad * (k.length - 1)) / n; let y = 30; return new Map(k.map(v => { const h = c.get(v) * scale, at = {y, h, scale, a: y, b: y}; y += h + pad; return [v, at]; })); }), ribbon = (x1, y1, h1, x2, y2, h2, c, t) => '<path d="M' + x1 + " " + y1.toFixed(1) + "C" + (x1 + x2) / 2 + " " + y1.toFixed(1) + " " + (x1 + x2) / 2 + " " + y2.toFixed(1) + " " + x2 + " " + y2.toFixed(1) + "v" + h2.toFixed(1) + "C" + (x1 + x2) / 2 + " " + (y2 + h2).toFixed(1) + " " + (x1 + x2) / 2 + " " + (y1 + h1).toFixed(1) + " " + x1 + " " + (y1 + h1).toFixed(1) + 'Z" fill="' + c + '" fill-opacity=".28"><title>' + t + "</title></path>";
    let body = ""; const tint = v => "hsl(" + Math.round(150 + 190 * v / q) + " 70% 66%)";
    for (const [key, c] of [...flows].sort((a, b) => a[0].localeCompare(b[0], "en", {numeric: true}))) { const r = key.split(",").map(Number), [a, b, d] = r.map((v, i) => pos[i].get(v)), t = r[0] + " + " + r[1] + " → " + r[2] + " mod " + q + " · " + plural(c, "gap"); body += ribbon(X[0] + 14, a.a, c * a.scale, X[1], b.a, c * b.scale, tint(r[0]), t) + ribbon(X[1] + 14, b.b, c * b.scale, X[2], d.a, c * d.scale, tint(r[0]), t); a.a += c * a.scale; b.a += c * b.scale; b.b += c * b.scale; d.a += c * d.scale; }
    body += pos.map((c, i) => [...c].map(([v, p]) => '<rect x="' + X[i] + '" y="' + p.y.toFixed(1) + '" width="14" height="' + Math.max(1, p.h).toFixed(1) + '" rx="2" fill="' + (i === 1 ? C.gold : C.data) + '"><title>' + v + " mod " + q + " · " + plural(cols[i].get(v), "gap") + "</title></rect>" + (p.h > 9 ? '<text class="axis" x="' + (i === 2 ? X[i] + 22 : X[i] - 8) + '" y="' + (p.y + p.h / 2 + 4).toFixed(1) + '" text-anchor="' + (i === 2 ? "start" : "end") + '">' + v + "</text>" : "")).join("")).join("");
    const top = [...flows].sort((a, b) => b[1] - a[1])[0], r = top[0].split(","), allowed = Array.from({length: q}, (_, i) => i).filter(i => gcd(i, q) === 1).length;
    return tokens([[n0(n), "Published gaps"], [n0(allowed), "Classes a prime can take mod " + q], [n0(flows.size), "Different paths taken"], [r[0] + " + " + r[1] + " → " + r[2], "Most common path · " + plural(top[1], "gap")]]) + '<section class="plate"><h3>Paths modulo ' + q + '</h3><div class="viz-scroll medium"><svg viewBox="0 0 980 ' + H + '" role="img" aria-label="Residue flows"><rect width="980" height="' + H + '" rx="6" fill="' + C.plate + '"/><text class="axis strong" x="' + X[0] + '" y="18" text-anchor="middle">p</text><text class="axis strong" x="' + X[1] + '" y="18" text-anchor="middle">gap</text><text class="axis strong" x="' + X[2] + '" y="18" text-anchor="middle">q</text>' + body + "</svg></div></section>";
  }};

  views["residue-ring"] = {needs: "gaps", draw(s) {
    const q = Number(value("wheel-q", "30")), side = value("wheel-side", "start"), allowed = Array.from({length: q}, (_, i) => i).filter(i => gcd(i, q) === 1), count = new Map(allowed.map(v => [v, 0])); for (const g of s.gaps) { const r = mod(g, q)[side === "start" ? 0 : 2]; if (count.has(r)) count.set(r, count.get(r) + 1); }
    const n = s.gaps.length, e = n / allowed.length, chi = sum([...count.values()].map(v => (v - e) ** 2 / e)), k = allowed.length - 1, z = (chi - k) / Math.sqrt(2 * k), top = Math.max(...count.values(), e * 1.3), size = 520, c = size / 2, R = v => 60 + 160 * v / top, xy = (r, a) => (c + r * Math.sin(a)).toFixed(1) + " " + (c - r * Math.cos(a)).toFixed(1);
    if (e < 5) return short(n, 5 * allowed.length, "published gaps for modulus " + q);
    const spokes = allowed.map(v => { const a = 2 * Math.PI * v / q, w = Math.PI / q * .8, m = count.get(v), out = Math.abs(m - e) / Math.sqrt(e) > 3; return '<path d="M' + xy(60, a - w) + "L" + xy(R(m), a - w) + "A" + R(m).toFixed(1) + " " + R(m).toFixed(1) + " 0 0 1 " + xy(R(m), a + w) + "L" + xy(60, a + w) + 'Z" fill="' + (out ? C.warm : C.data) + '" fill-opacity=".8"><title>' + v + " mod " + q + " · " + plural(m, "gap") + " · " + signed((m - e) / Math.sqrt(e)) + "</title></path>" + (q <= 60 ? '<text class="axis" x="' + xy(246, a).split(" ")[0] + '" y="' + (Number(xy(246, a).split(" ")[1]) + 4) + '" text-anchor="middle">' + v + "</text>" : ""); }).join("");
    return verdict("Chi-squared " + chi.toFixed(1) + " for " + k + " degrees of freedom: " + signed(z) + " from an even spread, " + zone(z) + ".") + tokens([[n0(n), "Published gaps"], [n0(allowed.length), "Allowed residues mod " + q], [e.toFixed(1), "Expected in each"], [Math.min(...count.values()) + " – " + Math.max(...count.values()), "Fewest and most"]]) +
      '<section class="plate"><h3>' + (side === "start" ? "Residue of the first prime" : "Residue of the next prime") + " modulo " + q + '</h3><svg viewBox="0 0 ' + size + " " + size + '" class="round" role="img" aria-label="Residue wheel">' + spokes + '<circle cx="' + c + '" cy="' + c + '" r="' + R(e).toFixed(1) + '" fill="none" stroke="#5aa9e6" stroke-width="2" stroke-dasharray="6 5"/></svg>' + keys([[C.data, "Gaps in this class"], [C.warm, "More than 3 σ away"], ["#5aa9e6", "Even spread"]]) + "</section>";
  }};

  // Six checks of the published gaps against random primes (Robert, 22 Dec 2026: each says what it counts, on which gaps).
  // The result is corrected for the six checks made together.
  const usedGaps = s => { const p = s.gaps.map(g => Number(g.p)), low = p.reduce((a, b) => Math.min(a, b)), high = p.reduce((a, b) => Math.max(a, b)); let k = 2; while (k < 8 && low.toExponential(k) === high.toExponential(k)) k++; const at = v => v.toExponential(k).replace(/\.?0*e\+/, "e"); return "Gaps used: the " + n0(s.gaps.length) + (s.source === "own" ? " gaps reported by this computer" : " gaps published in the blocks, rosettes and Golds") + ", merit " + f2(floor(s)) + " or more, from " + plural(s.byTicket.size, "ticket") + " between " + at(low) + " and " + at(high) + "."; };
  const checkRule = n => "A check fails when the difference is larger than chance gives about once in 20 times, all " + n + " checks counted together. When one differs a lot, look for a mistake in the data first.";
  function tests(s) {
    const out = [], add = (name, asks, need, n, unit, run, goes) => out.push({name, asks, need, n, unit, goes, ...(n >= need ? run() : {})}), g = s.gaps, done = sample(s).by, law = excess(s);
    const place = g.filter(x => x.at !== null).map(x => x.at % 1).sort((a, b) => a - b), pairs = seriesOf(s, "merit").map(x => x[1]);
    const share = (k, n, p) => ({seen: pct(k / n), expected: pct(p), z: (k - n * p) / Math.sqrt(n * p * (1 - p))});
    add("How fast gaps thin out with merit", "How far the merits lie above the lowest one, on average: the faster gaps become rare as they grow, the smaller it is." + (s.source === "own" ? "" : " Golds are left out."), 50, law.n, "gaps", () => ({seen: "average " + law.seen.toFixed(3), expected: law.want.toFixed(3), z: law.z}), "merit-tail");
    add("Gap length divisible by 6", "The share of gaps whose length is a multiple of 6. For primes it should be about half.", 50, g.length, "gaps", () => share(g.filter(x => x.gap % 6 === 0).length, g.length, .5), "first-known");
    add("Smaller prime modulo 3", "The share of gaps whose smaller prime leaves 1 when divided by 3. The others leave 2, so it should be half.", 50, g.length, "gaps", () => share(g.filter(x => x.p % 3n === 1n).length, g.length, .5), "residue-ring");
    add("Position of a gap in its range", "Whether gaps are found as often at the start, in the middle and at the end of a range.", 50, place.length, "gaps", () => { const d = Math.max(...place.map((v, i) => Math.max((i + 1) / place.length - v, v - i / place.length))), l = d * Math.sqrt(place.length), p = Math.min(1, 2 * sum([1, 2, 3, 4, 5].map(k => (k % 2 ? 1 : -1) * Math.exp(-2 * k * k * l * l)))); return {seen: "largest deviation " + pct(d), expected: "below " + pct(1.36 / Math.sqrt(place.length)), z: normal(p)}; }, "ticket-microscope");
    add("Number of gaps per range", "How much the number of gaps changes from one range to another. 1 is the spread of independent finds (Poisson).", 20, done.length, "tickets", () => { const v = done.map(d => d[1].length), a = mean(v), r = sum(v.map(x => (x - a) ** 2)) / (v.length - 1) / a; return {seen: "variance / mean " + r.toFixed(2), expected: "1", z: (r - 1) * Math.sqrt((v.length - 1) / 2)}; }, "cap-v2");
    add("Best merits of neighbouring ranges", "Whether a range with a high best merit has a neighbour on the number line with a high one too. The order of mining plays no part.", 20, pairs.length, "tickets", () => { const r = correlation(pairs.slice(0, -1), pairs.slice(1)); return {seen: "correlation " + r.toFixed(2), expected: "0", z: r * Math.sqrt(pairs.length - 1)}; }, "fold");
    const ran = out.filter(t => num(t.z)).length; for (const t of out) if (num(t.z)) t.fixed = Math.sign(t.z) * normal(Math.min(1, tail(Math.abs(t.z)) * ran));
    return out;
  }
  const tail = z => { const t = 1 / (1 + .5 * z / Math.SQRT2), x = z / Math.SQRT2; return Math.min(1, t * Math.exp(-x * x - 1.26551223 + t * (1.00002368 + t * (.37409196 + t * (.09678418 + t * (-.18628806 + t * (.27886807 + t * (-1.13520398 + t * (1.48851587 + t * (-.82215223 + t * .17087277)))))))))); };
  const normal = p => { let a = 0, b = 40; for (let i = 0; i < 60; i++) { const c = (a + b) / 2; if (tail(c) > p) a = c; else b = c; } return a; };
  const divides = t => t.goes === "first-known" || t.goes === "residue-ring";
  const result = z => Math.abs(z) < 2 ? "agrees" : Math.abs(z) < 3 ? "differs a little" : Math.abs(z) < 5 ? "differs" : "differs a lot";
  views["field-test"] = {needs: "gaps", draw(s) {
    const list = tests(s), ran = list.filter(t => num(t.z)), loud = ran.filter(t => zone(t.fixed) !== "ordinary"), W1 = 980;
    const ruler = '<svg viewBox="0 0 ' + W1 + " " + (34 + ran.length * 30) + '" role="img" aria-label="Difference of each check from random primes"><rect width="' + W1 + '" height="' + (34 + ran.length * 30) + '" rx="6" fill="' + C.plate + '"/>' + (() => { const X = z => 660 + Math.max(-6, Math.min(6, z)) * 48; return '<rect x="' + X(-2) + '" y="22" width="' + (X(2) - X(-2)) + '" height="' + ran.length * 30 + '" fill="#5aa9e6" fill-opacity=".18"/>' + [-5, -3, -2, 0, 2, 3, 5].map(v => '<text class="axis" x="' + X(v) + '" y="15" text-anchor="middle">' + v + " σ</text>").join("") + ran.map((t, i) => '<text class="axis strong" x="16" y="' + (42 + i * 30) + '">' + esc(t.name) + '</text><path d="M' + X(0) + " " + (37 + i * 30) + "H" + X(t.z).toFixed(1) + '" stroke="' + C.line + '" stroke-width="3"/><circle cx="' + X(t.z).toFixed(1) + '" cy="' + (37 + i * 30) + '" r="6" fill="' + (zone(t.fixed) === "ordinary" ? C.data : C.warm) + '"/>').join(""); })() + "</svg>";
    return verdict(!ran.length ? "Not enough published gaps for a first check yet." : loud.length ? n0(loud.length) + " of " + ran.length + (loud.length === 1 ? " checks differs" : " checks differ") + " from random primes: " + loud.map(t => t.name.toLowerCase()).join("; ") + "." : "All " + ran.length + " checks agree with random primes.") + "<p>" + esc(usedGaps(s) + (ran.length ? " " + checkRule(ran.length) : "")) + "</p>" + (ran.length ? '<section class="plate"><h3>Difference from random primes, in standard deviations</h3>' + ruler + "</section>" : "") +
      [["How many gaps, how large and where", t => !divides(t)], ["Divisibility of the gaps and of their primes", divides]].map(([title, keep]) => '<section class="plate"><h3>' + title + "</h3>" +
      table(["Check", "What is counted", "Rests on", "Measured", "Random primes", "Difference", "Result"], list.filter(keep).map(t => '<tr><td><a href="#' + t.goes + '">' + esc(t.name) + "</a></td><td style=\"white-space:normal;min-width:15rem;line-height:1.35\">" + esc(t.asks) + "</td><td>" + plural(t.n, t.unit.slice(0, -1), t.unit) + "</td>" + (num(t.z) ? "<td>" + esc(t.seen) + "</td><td>" + esc(t.expected) + "</td><td>" + signed(t.z) + "</td><td>" + result(t.fixed) + "</td>" : '<td colspan="4">Needs ' + n0(t.need) + " " + t.unit + "</td>") + "</tr>"), title) + "</section>").join("");
  }};

  // Exact checks, a few milliseconds at a time.
  const checks = {key: "", n: 0, bad: []};
  function checkPrimes(s) {
    const key = s.source + s.gaps.length + (s.gaps[0]?.lower || ""); if (checks.key === key) return; Object.assign(checks, {key, n: 0, bad: []});
    const step = () => { if (checks.key !== key) return; const until = performance.now() + 10; while (checks.n < s.gaps.length && performance.now() < until) { const g = s.gaps[checks.n++]; if (!isPrime(g.p) || !isPrime(g.q)) checks.bad.push(g); } const id = current?.view[0]; if (checks.n === s.gaps.length || performance.now() - (checks.drawn || 0) > 400) { checks.drawn = performance.now(); if (id === "method" || id === "production") draw(); } if (checks.n < s.gaps.length) setTimeout(step, 4); };
    setTimeout(step);
  }
  views["method"] = {needs: "gaps", draw(s) {
    checkPrimes(s); const g = s.gaps, seen = new Set(), twice = g.filter(x => seen.has(x.lower) || !seen.add(x.lower)), sorted = [...g].sort((a, b) => a.p < b.p ? -1 : 1), over = sorted.filter((x, i) => i && x.p < sorted[i - 1].q), row = t => live.rows.find(r => r.a <= t.p && t.p < r.b), placed = s.source === "chain" && live.status === "ready";
    const list = [["Both ends are odd and the gap is even", g.length, g.filter(x => x.p % 2n === 0n || x.gap % 2)], ["No end is divisible by 3, 5, 7, 11 or 13", g.length, g.filter(x => [3n, 5n, 7n, 11n, 13n].some(d => x.p % d === 0n || x.q % d === 0n))], ["Both ends are prime", checks.n, checks.bad], ["No gap is published twice", g.length, twice], ["No two gaps overlap", g.length, over], ];
    const early = placed ? g.filter(x => !row(x)) : [];
    const bad = sum(list.map(l => l[2].length)), busy = checks.n < g.length;
    return verdict(bad ? plural(bad, "check") + " failed: see the lines below." : busy ? "Testing the primes on this computer: " + n0(checks.n) + " of " + n0(g.length) + " gaps done." : "Every check passes on the " + n0(g.length) + " gaps.") + table(["Check", "Gaps tested", "Passed", "Failed"], list.map(([t, n, f]) => "<tr><td>" + t + "</td><td>" + n0(n) + "</td><td>" + n0(n - f.length) + "</td><td>" + (f.length ? n0(f.length) + " · " + f.slice(0, 2).map(x => code(x.lower)).join(", ") : "0") + "</td></tr>"), "Exact checks") + (early.length ? meta(plural(early.length, "gap") + (early.length === 1 ? " comes" : " come") + " from a ticket whose report is not revealed yet: " + [...new Set(early.map(x => x.ticket))].slice(0, 8).map(t => "ticket " + n0(t)).join(", ") + ".") : "") + meta("The interior of any gap is tested integer by integer in <a href=\"#gap-section\">Exact proof of a gap</a>.");
  }};

  views["production"] = {needs: "tickets", draw(s) {
    const rows = tickets(), listed = live.meta.waiting + rows.length, passed = rows.filter(r => r.row.passed).length, withGaps = rows.filter(r => r.gaps.length).length, ready = s.source === "chain" && s.status === "ready" && s.gaps.length; if (ready) checkPrimes(s);
    const bars = (title, list) => { const top = Math.max(...list.map(l => l[1]), 1); return '<section class="plate"><h3>' + title + '</h3><svg viewBox="0 0 980 ' + list.length * 34 + '" role="img" aria-label="' + title + '">' + list.map(([t, v], i) => '<text class="axis strong" x="4" y="' + (22 + i * 34) + '">' + esc(t) + '</text><rect x="420" y="' + (6 + i * 34) + '" width="' + Math.max(2, 470 * v / top).toFixed(1) + '" height="22" rx="3" fill="' + C.data + '" fill-opacity="' + (1 - i * .12) + '"/><text class="axis strong" x="' + (430 + 470 * v / top).toFixed(1) + '" y="' + (22 + i * 34) + '">' + n0(v) + "</text>").join("") + "</svg></section>"; };
    return bars("Tickets", [["Reports listed on the chain", Math.max(listed, rows.length)], ["Reports revealed", rows.length], ["Two independent audits passed", passed], ["Report root published", rows.filter(r => r.row.root).length], ["At least one gap published", withGaps], ["All near misses published", complete(store.chain).length]].filter(([t]) => ready || !/gap|near/.test(t))) +
      (ready ? bars("Published gaps", [["Published in the blocks", s.gaps.length], ["Both ends proved prime on this computer", checks.n - checks.bad.length], ["Won a block (Gold)", s.gaps.filter(g => g.gold).length]]) : status(store.chain)) + meta("Continue with <a href=\"#method\">Exact checks</a> or the <a href=\"#provenance\">Block ledger</a>.");
  }};

  const ledger = {page: 0};
  views["provenance"] = {needs: "gaps", chain: true, draw(s) {
    const tip = s.meta.height, by = new Map(); for (const g of s.gaps) { const e = by.get(g.height) || {near: 0, best: 0}; if (g.gold) e.gold = g; else { e.near++; e.best = Math.max(e.best, g.merit); } by.set(g.height, e); }
    const size = 25, pages = Math.max(1, Math.ceil(tip / size)); ledger.page = Math.min(ledger.page, pages - 1); const heights = Array.from({length: size}, (_, i) => tip - ledger.page * size - i).filter(h => h > 0), bad = new Set(s.meta.unreadable || []), pts = [...by].map(([h, e]) => ({x: h + .5, y: e.near + (e.gold ? 1 : 0), t: "Block " + n0(h) + (e.gold ? " · Gold gap " + n0(e.gold.gap) + ", merit " + f2(e.gold.merit) : "") + " · " + plural(e.near, "near miss", "near misses"), gap: e.gold})), top = Math.max(1, ...pts.map(p => p.y));
    return tokens([[n0(tip), "Blocks read"], [n0(s.meta.gold_blocks ?? 0), "Blocks with a Gold gap"], [n0(s.gaps.filter(g => !g.gold).length), "Near misses"], [n0(bad.size), "Unreadable blocks"]]) +
      chart("ledger", {title: "Gaps published in each block", h: 240, x: [1, tip + 1], y: [0, top * 1.08], xl: "Block", yl: "Gaps", xWhole: true, yWhole: true, min: .02, pts, keys: [[C.gold, "Gold gap"], [C.data, "Near misses"]], draw: (X, Y) => [...by].map(([h, e]) => { const w = Math.max(.8, X(1) - X(0) - 1).toFixed(1), g = e.gold ? 1 : 0; return (e.near ? '<rect x="' + X(h).toFixed(1) + '" y="' + Y(g + e.near).toFixed(1) + '" width="' + w + '" height="' + (Y(g) - Y(g + e.near)).toFixed(1) + '" fill="' + C.data + '"/>' : "") + (g ? '<rect x="' + X(h).toFixed(1) + '" y="' + Math.min(Y(1), Y(0) - 3).toFixed(1) + '" width="' + w + '" height="' + Math.max(3, Y(0) - Y(1)).toFixed(1) + '" fill="' + C.gold + '"/>' : ""); }).join("")}) +
      table(["Block", "Gold gap", "Merit", "Ticket", "Lower prime p", "Near misses", "Best near miss"], heights.map(h => { const e = by.get(h), g = e?.gold; return "<tr" + (g ? ' data-lower="' + g.lower + '" tabindex="0"' : "") + "><td>" + n0(h) + "</td>" + (bad.has(h) ? '<td colspan="6">Unreadable science data</td>' : "<td>" + (g ? n0(g.gap) : "—") + "</td><td>" + (g ? f2(g.merit) : "—") + "</td><td>" + (g?.ticket ? n0(g.ticket) : "—") + "</td><td>" + (g ? code(g.lower) : "—") + "</td><td>" + n0(e?.near || 0) + "</td><td>" + (e?.near ? f2(e.best) : "—") + "</td>") + "</tr>"; }), "Blocks") +
      '<div class="tools pager"><button type="button" data-ledger="-1"' + (ledger.page ? "" : " disabled") + ">Newer</button><span>Page " + n0(ledger.page + 1) + " of " + n0(pages) + '</span><button type="button" data-ledger="1"' + (ledger.page + 1 < pages ? "" : " disabled") + ">Older</button></div>" +
      '<section class="aside"><dl class="pairs"><dt>Genesis</dt><dd>' + code(esc(s.meta.genesis || "—")) + "</dd><dt>Tip read</dt><dd>" + code(esc(s.meta.tip || "—")) + "</dd>" + (grid() ? "<dt>Ticket grid</dt><dd>" + spot(grid().o) + " + " + n0(grid().w) + " per ticket</dd>" : "") + "</dl></section>";
  }};

  views["data-access"] = {needs: "", draw() {
    const c = store.chain, o = store.own, row = (name, what, state, count, button) => "<tr><td>" + name + "</td><td>" + what + "</td><td>" + esc(state) + "</td><td>" + esc(count) + "</td><td>" + (button && lensHost ? '<button type="button" data-ask="' + button + '">Read again</button>' : "") + "</td></tr>";
    const word = s => s.status === "ready" ? "Read" : s.status === "unavailable" ? "Unavailable: " + s.error : "Reading…", role = window.pgnLensRole === "full_node" ? "your full node" : "the network gateway";
    return table(["Source", "What it gives", "State", "Read so far", ""], [row("Revealed reports", "Tickets, audits and report roots, from " + role, word(live), live.status === "ready" ? plural(live.rows.length, "report") + " · block " + n0(live.meta.height) : "—", "refresh-disclosures"), row("Ticket registry", "State of every ticket of the chain, from " + role, atlas ? "Read" : "Reading…", atlas ? plural(atlas.visible, "ticket") + " · block " + n0(atlas.height) : "—", "refresh-atlas"), row("Blocks of the chain", "The gaps published in each block", word(c), c.status === "ready" ? plural(c.gaps.length, "gap") + " · " + plural(c.meta.height, "block") : "—", "refresh-extremes"), row("Your reports", "The gaps kept by the miner of this computer", word(o), o.status === "ready" ? plural(o.gaps.length, "gap") + " · " + plural(new Set(o.gaps.map(g => g.request)).size, "report") : "—", "refresh-own"), row("Exact sieve", "Consecutive primes computed on this computer", "Always available", n0(data.firstPairs.length) + " first gaps to 2,000,000", "")], "Sources of the Number Lens") + meta("The full node can also keep a corpus of every revealed report: build it in <a href=\"#source-export\">Source + Export</a>.");
  }};

  // ---- Messages when a source is missing: what is missing, and what fills it.
  const status = s => verdict(s.status === "unavailable" ? (s.source === "own" ? "No report of yours to show: " : "The published gaps are unavailable: ") + (s.error || "no answer.") : s.status === "ready" ? s.source === "own" ? "Your reports hold no gap yet." : "No gap is published on the chain yet (block " + n0(s.meta?.height || 0) + ")." : s.source === "own" ? "Reading your reports…" : "Reading the gaps published in the blocks…");
  const waitingGrid = () => verdict(live.status === "unavailable" ? "The ticket grid is unavailable: " + live.error : "Reading the ticket grid of the chain…");
  const short = (n, need, what) => verdict("This view needs " + n0(need) + " " + what + "; the chain has " + n0(n) + " so far.");

  // The same views on the reports of this computer: nothing there is published, and the words say so.
  const own = [["Tickets with all their near misses published", "Your ranges"], ["Tickets with their near misses published", "Your ranges"], ["Tickets with published gaps", "Your ranges with gaps"], ["Tickets still waiting for theirs", "Ranges without a large gap"],
    ["Smallest lower prime on this chain", "Smallest lower prime in your reports"], ["Gaps published on the chain", "Your gaps"], ["Gaps published", "Your gaps"], ["Published gap", "Your gap"], ["Published as", "From"], ["This chain", "Your reports"], ["the chain has", "your reports have"], ["near misses are published", "large gaps are kept"], ["published gap", "gap"], ["Near misses", "Large gaps"], ["Near miss", "Your gap"]];
  function draw() {
    const id = current?.view[0], view = views[id];
    band(); startGap();
    if (!view) return;
    const body = byId(id + "-body"), s = view.chain ? store.chain : store[ui.src];
    for (const pick of document.querySelectorAll(".src-pick")) pick.value = ui.src;
    const missing = view.needs === "tickets" ? (live.status === "ready" ? live.rows.length ? "" : verdict("No revealed report yet on the chain (block " + n0(live.meta.height) + ").") : waitingGrid()) : view.needs === "gaps" ? (s.status !== "ready" || !s.gaps.length ? status(s) : !grid() ? waitingGrid() : "") : "";
    wanted = null;
    let html; try { html = missing || view.draw(s); } catch (error) { console.error(error); html = verdict("This view could not be drawn: " + error.message); }
    if (view.needs === "gaps" && s.source === "own") for (const [from, to] of own) html = html.replaceAll(from, to);
    for (const b of document.querySelectorAll("#native-" + id + ' .tools [data-export="published-csv"],#native-' + id + ' .tools [data-export="own-gaps-csv"]')) if (id !== "provenance") b.dataset.export = ui.src === "own" ? "own-gaps-csv" : "published-csv";
    for (const b of document.querySelectorAll("#native-" + id + ' .tools [data-export="published-json"]')) b.hidden = ui.src === "own";
    for (const old of body.querySelectorAll("tbody[data-list]")) old.watch?.disconnect();
    body.innerHTML = html; body.dataset.state = missing ? "waiting" : "drawn";
    for (const list of body.querySelectorAll("tbody[data-list]")) fillList(list, ...lists[list.dataset.list]);
    lists.length = 0;
    let say = null; if (!missing) try { say = wanted || verdicts[id]?.(s) || fromLine(body); } catch (error) { console.error(error); } wanted = null; banner(id, say);
    for (const svg of body.querySelectorAll("svg[data-chart]")) paint(svg.dataset.chart);
  }
  // A view that says its verdict in one line gets the same banner: the line moves up, its first cards go with it.
  function fromLine(body) {
    const line = body.querySelector(":scope > p.live"); if (!line) return null;
    const text = line.textContent.trim(); if (text.length < 25 || /^(Reading|Testing|Computing|Waiting|Sieving|Loading)\b/.test(text)) return null;
    const cut = text.search(/[.:] (?=[A-Z0-9])/), at = cut >= 20 && cut < text.length - 8 ? cut + 1 : text.length;
    const z = (text.match(/([+−-]\d+(?:\.\d)?) σ/) || [])[1], tone = z ? toneOf(Number(z.replace("−", "-"))) : /\b(leaves?|stands? out|remains?|linked beyond|failed)\b/i.test(text) && !/^No\b/.test(text) ? "check" : /\b(all \d+ tests are ordinary|no lag stands out|look independent|was coverage|every check passes)\b/i.test(text) ? "chance" : "note";
    const tiles = body.querySelector(":scope > .tokens"), facts = tiles ? [...tiles.children].slice(0, 3).map(c => [c.querySelector("strong")?.textContent || "", c.querySelector("span")?.textContent || ""]).filter(f => f[0]) : [];
    line.remove();
    return {tone, text: text.slice(0, at).replace(/:$/, ""), sub: text.slice(at).trim(), facts};
  }
  let queued = false;
  function schedule() { if (queued) return; queued = true; requestAnimationFrame(() => { queued = false; draw(); }); }

  // The figures above every view.
  function band() {
    const c = store.chain, top = c.gaps.length ? best(c) : null, set = (id, text) => { const e = byId(id); if (e && e.textContent !== text) e.textContent = text; };
    set("band-block", live.status === "ready" ? n0(live.meta.height) : live.status === "unavailable" ? "Not connected" : "…");
    set("band-tickets", live.status === "ready" ? n0(live.rows.length) : "—"); set("band-gaps", c.status === "ready" ? n0(c.gaps.length) : c.status === "unavailable" ? "Full node only" : "…"); set("band-merit", top ? f2(top.merit) : "—");
    const o = store.own, say = (x, where, wait) => x.status === "ready" ? plural(x.gaps.length, "gap") + " in " + plural(x.byTicket.size, "ticket") + where : x.status === "unavailable" ? x.error || "Not available here." : wait;
    set("card-gaps", say(c, ", with both primes, merit and block.", "Reading the blocks of the chain…")); set("card-own", say(o, " of this computer.", "Reading your reports…"));
    for (const b of document.querySelectorAll('#native-source-export [data-export^="published-"],#native-source-export [data-export="own-gaps-csv"]')) b.disabled = !(b.dataset.export === "own-gaps-csv" ? o : c).gaps.length;
  }
  function startGap() {
    const host = byId("start-gap"); if (!host || byId("native-start").hidden) return;
    const s = store.chain.gaps.length ? store.chain : store.own, g = s.gaps.length ? best(s) : null, e = data.firstPairs.at(-1);
    const x = g || {lower: String(e.p), q: e.q, gap: e.d, merit: e.d / Math.log(e.p), ln: Math.log(e.p)}, before = x.ln, X = v => 60 + v / x.gap * 320;
    host.innerHTML = '<svg viewBox="0 0 440 96" role="img" aria-label="The best gap, to scale"><rect width="440" height="96" rx="6" fill="' + C.plate + '"/><path d="M14 52H426" stroke="' + C.line + '"/><rect x="60" y="38" width="320" height="28" fill="' + C.gold + '" fill-opacity=".18" stroke="' + C.gold + '"/><rect x="60" y="72" width="' + Math.max(2, X(before) - 60).toFixed(1) + '" height="5" fill="' + C.data + '"/><text class="axis" x="' + (X(before) + 6).toFixed(1) + '" y="80">an average gap: ' + Math.round(before) + '</text><circle cx="60" cy="52" r="5" fill="' + C.data + '"/><circle cx="380" cy="52" r="5" fill="' + C.data + '"/><text class="axis strong" x="220" y="27" text-anchor="middle">' + n0(x.gap) + " · merit " + f2(x.merit) + "</text></svg><p>" + (g ? s === store.own ? "Your best gap: " : "The best gap of the chain: " : "A gap of the exact sieve: ") + n0(x.gap - 1) + " composite numbers in a row after the prime " + code(x.lower) + ". Merit is the length divided by the average gap there.</p>";
    const t = byId("start-tests"); if (!t) return;
    { const rows = s.gaps.length && grid() ? tests(s).filter(v => num(v.z)) : [], loud = rows.filter(v => zone(v.fixed) !== "ordinary"), far = rows.reduce((a, b) => !a || Math.abs(b.z) > Math.abs(a.z) ? b : a, null), top = s.gaps.length ? best(s) : null;
      banner("start", far ? {tone: loud.length ? "check" : "chance", text: loud.length ? n0(loud.length) + " of " + n0(rows.length) + (loud.length === 1 ? " checks differs" : " checks differ") + " from random primes: " + loud.map(v => v.name.toLowerCase()).join("; ") : "All " + n0(rows.length) + " checks agree with random primes", sub: usedGaps(s) + " " + checkRule(rows.length), facts: [[top ? f2(top.merit) : "—", "Best merit"], [n0(s.gaps.length), "Published gaps"], [signed(far.z), "Largest difference"]]} : null); } const list = s.gaps.length && grid() ? tests(s).filter(v => num(v.z)) : [], far = list.reduce((a, b) => !a || Math.abs(b.z) > Math.abs(a.z) ? b : a, null);
    t.innerHTML = far ? tokens([[n0(list.length), "Checks made on these gaps"], [n0(list.filter(v => zone(v.fixed) === "ordinary").length), "Agree with random primes"], [signed(far.z), "Largest difference"]]) + "<p>" + esc(usedGaps(s)) + "</p>" : "<p>Six checks start as soon as 50 gaps are published.</p>";
  }
  // What each tool holds right now, for the All tools page.
  const seen = new Map();
  window.pgnToolReading = key => {
    const s = store[ui.src], gaps = s.status === "ready" ? plural(s.gaps.length, "gap") : "", reports = live.status === "ready" ? plural(live.rows.length, "revealed report") : "";
    if (key === "cap") return declared?.status === "ready" ? plural(declared.rows.length, "report") + " of this computer" : "Your reports";
    if (views[key]) return views[key].needs === "tickets" ? reports || "Waiting for the chain" : key === "data-access" ? "5 sources" : gaps || (key === "gap-scale" || key === "first-known" ? "Exact sieve to 2,000,000" : s.status === "unavailable" ? "Needs a full node or your reports" : "Waiting for the chain");
    if (["barcode", "fingerprint-live", "disclosure-span", "two-orders", "delays", "matrix-live"].includes(key)) return reports || "Waiting for the chain";
    if (key === "provenance-live") return plural(seen.size, "data set") + " received"; if (key === "source-export") return [reports, gaps].filter(Boolean).join(" · ") || "Exact sieve to 2,000,000";
    if (key === "findings-notebook") return "Kept on this computer"; if (key === "surprise-board") return "Verdicts of this session"; if (routes.get(key)?.view[3] === "exact") return "Exact sieve on this computer";
    const p = seen.get("extremes|chain") || seen.get("extremes|own"); return Number.isSafeInteger(p?.tickets) && p.tickets > 0 ? plural(p.tickets, "ticket") + " with large gaps" : "Waiting for large gaps";
  };
  function openTicket(t) { if (!store[ui.src].byTicket?.has(t)) return; ui.ticket = t; go("ticket-microscope", true); }

  // ---- Wiring.
  const previous = window.pgnLensChannel;
  window.pgnLensChannel = packet => {
    if (packet?.channel === "declared") {
      if (packet.status === "ready" && !Array.isArray(packet.rows)) return false;
      declared = packet; schedule(); return true;
    }
    if (packet && typeof packet.channel === "string" && packet.status !== "loading") seen.set(packet.channel + "|" + (packet.source || packet.view || ""), {status: packet.status, tickets: packet.tickets});
    if (packet?.channel === "published") {
      const ok = accept(packet);
      if (!ui.chosen) ui.src = store.chain.status === "unavailable" && store.own.gaps.length ? "own" : "chain";
      previous(packet); schedule(); return ok;
    }
    const result = previous(packet);
    if (packet?.channel === "disclosures" && packet.status !== "loading") { place(store.chain); place(store.own); schedule(); }
    return result;
  };
  window.pgnAtlasRead = view => { atlas = view; schedule(); };
  if (window.pgnAtlasLast) window.pgnAtlasRead(window.pgnAtlasLast);  // the registry may arrive before this script
  window.pgnScienceShow = id => { if (views[id] || id === "start") { if (store.chain.status === "waiting" || store.own.status === "waiting") lensSend("refresh-extremes"); draw(); } else band(); };
  document.addEventListener("pgn-pin", schedule);
  document.addEventListener("change", ev => {
    const e = ev.target;
    if (e.matches?.(".src-pick")) { ui.src = e.value; ui.chosen = true; order.page = 0; draw(); }
    else if (e.matches?.("[data-curve]")) { if (e.checked) off.delete(e.dataset.curve); else off.add(e.dataset.curve); draw(); }
    else if (e.closest?.(".real-tools")) { order.page = 0; draw(); }
  });
  byId("records-find")?.addEventListener("input", () => { order.page = 0; draw(); });
  document.addEventListener("click", ev => {
    const e = ev.target, sort = e.closest?.("[data-sort]"), page = e.closest?.("[data-page]"), book = e.closest?.("[data-ledger]"), ask = e.closest?.("[data-ask]"), cell = e.closest?.("[data-ticket]"), step = e.closest?.("[data-step]"), row = e.closest?.(".real tr[data-lower]");
    if (sort) { order.down = order.key === sort.dataset.sort ? !order.down : true; order.key = sort.dataset.sort; order.page = 0; draw(); }
    else if (page) { order.page += Number(page.dataset.page); draw(); }
    else if (book) { ledger.page += Number(book.dataset.ledger); draw(); }
    else if (ask) lensSend(ask.dataset.ask, {force: true});
    else if (cell?.dataset.ticket) openTicket(Number(cell.dataset.ticket));
    else if (step) { const select = byId("micro-ticket"), i = select.selectedIndex + Number(step.dataset.step); if (i >= 0 && i < select.options.length) { select.selectedIndex = i; draw(); } }
    else if (row) pinRow(row);
  });
  const pinRow = row => { const g = store[ui.src].gaps.find(x => x.lower === row.dataset.lower); if (g) window.pgnPinGap(g); };
  document.addEventListener("keydown", ev => { if (ev.key === "Enter") { const row = ev.target.closest?.(".real tr[data-lower]"); if (row) pinRow(row); } });
  window.pgnScienceShow(current?.view[0]);
})();
