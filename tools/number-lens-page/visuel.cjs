// Beta 136, visual pass: a verdict at the head of the views drawn by the scripts of the Beta 130 page,
// and the key values written on their pictures (record, median, distance from the model).
module.exports = (html, once) => {
  // ---- Gap length histogram
  html = once(html, `  function counters(p) {
    const items = [[count(p.gaps), "Gaps compared (above their ticket's level)"]`, `  const LOOKS = "Looking at two things (multiples of 6, mean length above the ticket's level) makes one of them look unusual by luck more often than one alone would. The distance shown is corrected for these two looks: the chance that the best of the two reaches this far by luck, written in standard deviations (σ). The uncorrected distance of the mean length alone is larger and is not shown.";
  const adjusted = c => num(c?.adjusted_sigmas) ? (c.adjusted_sigmas >= 0 ? "+" : "−") + Math.abs(c.adjusted_sigmas).toFixed(1) + " σ" + (c.at_floor ? " or more" : "") : null;
  const lengthsVerdict = p => {
    const e = p.excess || {}, six = p.six || {}, a = adjusted(e); if (!a) return null;
    const z = e.adjusted_sigmas, zn = e.adjusted_zone, tone = zn === "ordinary" || zn === undefined && Math.abs(z) < 2 ? "chance" : zn === "worth a look" ? "check" : z > 0 ? "above" : "below", mine = p.source === "own" ? "Your" : "Our";
    return {tone, tip: LOOKS, text: tone === "chance" ? mine + " largest gaps are as long as chance predicts (" + a + ")" : tone === "check" ? mine + " largest gaps may be " + (z > 0 ? "longer" : "shorter") + " than chance predicts: worth a look (" + a + ")" : mine + " largest gaps are " + (z > 0 ? "longer" : "shorter") + " than chance predicts (" + a + ")",
      sub: "Mean length above the ticket's level: " + fixed(e.observed, 1) + " measured, " + fixed(e.granville, 1) + " expected once the small primes are sieved (Granville), " + fixed(e.cramer, 1) + " for chance alone (Cramér). The distance is corrected for the two looks of this view.",
      facts: [[a, "Mean length against Granville, corrected"], [pct(six.observed), "Multiples of 6 · Granville " + pct(six.granville)], [count(p.gaps), "Gaps compared"]]};
  };
  function counters(p) {
    const items = [[count(p.gaps), "Gaps compared (above their ticket's level)"]`, `  const lengthsVerdict = p => {
    const e = p.excess || {}, six = p.six || {}; if (!num(e.sigmas)) return null;
    const z = e.sigmas, tone = Math.abs(z) < 2 ? "chance" : z > 0 ? "above" : "below", mine = p.source === "own" ? "Your" : "Our";
    return {tone, text: mine + " largest gaps are " + (tone === "chance" ? "as long as chance predicts" : tone === "above" ? "longer than chance predicts" : "shorter than chance predicts") + " (" + sigma(e) + ")",
      sub: "Mean length above the ticket's level: " + fixed(e.observed, 1) + " measured, " + fixed(e.granville, 1) + " expected once the small primes are sieved (Granville), " + fixed(e.cramer, 1) + " for chance alone (Cramér)." + (zone(e) ? " Verdict after correction: " + zone(e) + "." : ""),
      facts: [[sigma(e), "Mean length against Granville"], [pct(six.observed), "Multiples of 6 · Granville " + pct(six.granville)], [count(p.gaps), "Gaps compared"]]};
  };
  function counters(p) {
    const items = [[count(p.gaps), "Gaps compared (above their ticket's level)"]`, "lengths: verdict");
  html = once(html, `[sigma(six), zone(six) || "against Granville"],`, `[adjusted(six) || "—", (zone(six) || "against Granville") + " · corrected"],`, "lengths: six card");
  html = once(html, `[sigma(excess), zone(excess) || "against Granville"],`, `[adjusted(excess) || "—", (zone(excess) || "against Granville") + " · corrected"],`, "lengths: excess card");
  html = once(html, `"Sigmas are measured against " + count(p.worlds) + " worlds drawn from Granville; the verdict beside them is corrected for the two looks.</p></div>";`, `"Distances are measured against " + count(p.worlds) + " replicates drawn from Granville and already corrected for the two looks; hover a distance for the reason.</p></div>";`, "lengths: note");
  html = once(html, `const pane = byId("native-gap-lengths"), body = byId("lengths-body"), banner = byId("lengths-banner");`, `const pane = byId("native-gap-lengths"), body = byId("lengths-body"), banner = byId("lengths-banner");
  if (body) new MutationObserver(() => { if (!body.firstChild) window.pgnVerdict?.("gap-lengths", null); }).observe(body, {childList: true});`, "lengths: reset");
  html = once(html, `body.innerHTML = counters(p) + verdicts(p) + histogram(p) + residues(p) + notes(p);`, `body.innerHTML = counters(p) + verdicts(p) + histogram(p) + residues(p) + notes(p);
      window.pgnVerdict?.("gap-lengths", lengthsVerdict(p));
      for (const strong of body.querySelectorAll(".tokens strong")) if (/σ/.test(strong.textContent)) strong.title = LOOKS;`, "lengths: verdict call");
  html = once(html, `const W = 980, H = 400, L = 66, R = 70, T = 58, B = 54;`, `const W = 980, H = 540, L = 66, R = 70, T = 58, B = 54;`, "lengths: taller");
  html = once(html, `const W = 980, H = 300, L = 66, R = 30, T = 30, B = 54;
    const top = Math.max(0.05, ...rows.flatMap(r => [r.observed, r.granville, r.cramer].filter(num))) * 1.12;`, `const W = 980, H = 400, L = 66, R = 30, T = 30, B = 54;
    const top = Math.max(0.05, ...rows.flatMap(r => [r.observed, r.granville, r.cramer].filter(num))) * 1.12;`, "lengths: residues taller");
  html = once(html, `    svg += curve("granville", colors.granville, "2 4", "Granville expects") + curve("cramer", colors.cramer, "7 5", "Cramér expects");`, `    svg += curve("granville", colors.granville, "2 4", "Granville expects") + curve("cramer", colors.cramer, "7 5", "Cramér expects");
    {  // The values that matter, written on the picture: medians, record, distance from the model.
      const halo = 'font-size="13" font-weight="600" stroke="#081b20" stroke-width="4" stroke-linejoin="round" paint-order="stroke"';
      const median = key => { const total = bins.reduce((a, b) => a + (num(b[key]) ? b[key] : 0), 0); let run = 0; for (const b of bins) { const v = num(b[key]) ? b[key] : 0; if (v > 0 && run + v >= total / 2) return b.from + (b.to - b.from) * (total / 2 - run) / v; run += v; } return null; };
      const real = median("observed"), chance = median("granville");
      const line = (v, color, text, row) => v === null ? "" : '<path d="M' + X(v).toFixed(1) + " " + T + "V" + (H - B) + '" stroke="' + color + '" stroke-width="1.8" stroke-dasharray="7 5"/><text x="' + (X(v) + 8).toFixed(1) + '" y="' + (T + 20 + row * 18) + '" fill="' + color + '" ' + halo + ">" + text + "</text>";
      svg += line(chance, colors.granville, "Chance median " + fmt.format(Math.round(chance || 0)), 1) + line(real, colors.data, "Real median " + fmt.format(Math.round(real || 0)), 0);
      const gaps = window.pgnScience?.store?.[p.source]?.gaps || [], rec = gaps.reduce((a, g) => !a || g.gap > a.gap ? g : a, null);
      if (rec && rec.gap >= x0 && rec.gap <= x1) {
        const bin = bins.find(b => rec.gap >= b.from && rec.gap < b.to), cy = Y(bin && num(bin.observed) ? bin.observed : 0), cx = X(rec.gap), left = cx > L + (W - L - R) * .7;
        svg += '<circle cx="' + cx.toFixed(1) + '" cy="' + (cy - 4).toFixed(1) + '" r="10" fill="none" stroke="#fff6c9" stroke-width="2.4"/><path d="M' + cx.toFixed(1) + " " + (cy - 14).toFixed(1) + "L" + (cx + (left ? -34 : 34)).toFixed(1) + " " + (cy - 70).toFixed(1) + '" stroke="#fff6c9" stroke-width="1.2"/><text x="' + (cx + (left ? -38 : 38)).toFixed(1) + '" y="' + (cy - 74).toFixed(1) + '" text-anchor="' + (left ? "end" : "start") + '" fill="#fff6c9" ' + halo + ">Record · gap " + fmt.format(rec.gap) + " · merit " + (rec.merit || rec.gap / rec.ln).toFixed(2) + "</text>";
      }
      const ex = p.excess || {};
      if (adjusted(ex)) { const t = adjusted(ex) + " from Granville, corrected", w = t.length * 7.4 + 14, calm = ex.adjusted_zone === "ordinary"; svg += '<rect x="' + (W - R - w).toFixed(1) + '" y="' + (T + 8) + '" width="' + w.toFixed(1) + '" height="24" rx="12" fill="#0b2a30" stroke="' + (calm ? colors.data : "#ffd479") + '"/><text x="' + (W - R - 7).toFixed(1) + '" y="' + (T + 25) + '" text-anchor="end" fill="' + (calm ? colors.data : "#ffd479") + '" ' + halo + ">" + t + "</text>"; }
    }`, "lengths: notes");

  // ---- Fourier spectrum
  html = once(html, `  function draw(key, part) {
    const p = data[part.source.value] || data.own;`, `  const fourierVerdict = p => {
    const s = p.stats || {}, c = s.spectrum; if (!c || !num(c.sigmas)) return null;
    const calm = (c.adjusted_zone || c.zone) === "ordinary", every = "every " + period(p.peak) + " hundredths";
    return {tone: calm ? "chance" : (c.adjusted_zone || c.zone) === "worth a look" ? "check" : "above", text: calm ? "No hidden rhythm: the strongest period (" + every + ") is no stronger than shuffles give (" + verdict(c, p.spectrum_worlds) + ")" : ((c.adjusted_zone || c.zone) === "worth a look" ? "One period is worth a look: " : "A rhythm stands out: ") + every + ", " + verdict(c, p.spectrum_worlds) + " from shuffles",
      sub: "Shuffled copies of every ticket set the ceiling; the verdict is corrected for the " + (p.wheel ? "four" : "three") + " looks of this family." + (zone(c) ? " After correction: " + zone(c) + "." : ""),
      facts: [[period(p.peak), "Strongest period, in hundredths"], [verdict(c, p.spectrum_worlds), "Against shuffles"], [count(p.tickets), "Tickets read"]]};
  };
  function draw(key, part) {
    window.pgnVerdict?.(key, null);
    const p = data[part.source.value] || data.own;`, "fourier: verdict");
  html = once(html, `part.body.innerHTML = key === "fourier-spectrum" ? fourier(p) : key === "autocorrelation" ? acf(p) : recurrence(p);`, `part.body.innerHTML = key === "fourier-spectrum" ? fourier(p) : key === "autocorrelation" ? acf(p) : recurrence(p);
      if (key === "fourier-spectrum") window.pgnVerdict?.(key, fourierVerdict(p));`, "fourier: verdict call");
  html = once(html, `const W = 980, H = 360, L = 60, R = 24, T = 40, B = 62, n = power.length;`, `const W = 980, H = 500, L = 60, R = 24, T = 40, B = 62, n = power.length;`, "fourier: taller");
  html = once(html, `    if (num(power[p.peak - 1])) svg += '<circle cx="' + X(p.peak) + '" cy="' + Y(power[p.peak - 1]) + '" r="4.5" fill="' + colors.data + '"/>';`, `    if (num(power[p.peak - 1])) {
      const cx = X(p.peak), cy = Y(power[p.peak - 1]), right = cx > W * .6, halo = 'font-size="13" font-weight="600" stroke="#081b20" stroke-width="4" stroke-linejoin="round" paint-order="stroke"';
      svg += '<circle cx="' + cx + '" cy="' + cy + '" r="6" fill="' + colors.data + '"/><circle cx="' + cx + '" cy="' + cy + '" r="11" fill="none" stroke="#fff6c9" stroke-width="2.4"/><text x="' + (cx + (right ? -16 : 16)) + '" y="' + (cy - 10) + '" text-anchor="' + (right ? "end" : "start") + '" fill="#fff6c9" ' + halo + ">Strongest · every " + period(p.peak) + " hundredths · " + power[p.peak - 1].toFixed(1) + " × noise</text>";
      if (num(s.spectrum?.sigmas)) { const hue = (s.spectrum.adjusted_zone || s.spectrum.zone) === "ordinary" ? colors.data : "#ffd479", t = verdict(s.spectrum, p.spectrum_worlds) + " from shuffles", w = t.length * 7.4 + 14; svg += '<rect x="' + (W - R - w) + '" y="' + (T + 6) + '" width="' + w + '" height="24" rx="12" fill="#0b2a30" stroke="' + hue + '"/><text x="' + (W - R - 7) + '" y="' + (T + 23) + '" text-anchor="end" fill="' + hue + '" ' + halo + ">" + t + "</text>"; }
    }`, "fourier: notes");

  // ---- Ulam & Sacks spirals
  html = once(html, `  function draw() {
    const p = data[pick.centre.value];`, `  const spiralVerdict = p => {
    const c = p.stat || {}; if (!num(c.sigmas)) return null;
    const calm = Math.abs(c.sigmas) < 2;
    return {tone: calm ? "chance" : "above", text: calm ? "The diagonals are as rich as chance makes them: the richest is no richer than the richest random one" : "One diagonal is richer than chance: " + (c.at_floor ? "beyond all " + count(p.worlds) + " random replicates" : (c.sigmas >= 0 ? "+" : "−") + Math.abs(c.sigmas).toFixed(1) + " σ"),
      sub: "The eye sees lines in the Ulam spiral because primes follow quadratic polynomials; the test asks whether the richest line beats the richest line of random odd numbers of the same density.",
      facts: [[num(p.best) ? p.best.toFixed(2) + " ×" : "—", "Richest diagonal against chance"], [num(c.sigmas) ? (c.at_floor ? "beyond all" : (c.sigmas >= 0 ? "+" : "−") + Math.abs(c.sigmas).toFixed(1) + " σ") : "—", "Against random replicates"], [count(list(p.primes).length), "Primes on the spiral"]]};
  };
  function draw() {
    window.pgnVerdict?.("ulam-spirals", null);
    const p = data[pick.centre.value];`, "spirals: verdict");
  html = once(html, `body.innerHTML = picture(p) + richest(p);`, `body.innerHTML = picture(p) + richest(p);
      window.pgnVerdict?.("ulam-spirals", spiralVerdict(p));`, "spirals: verdict call");
  html = once(html, `<div class="viz-scroll" style="max-width:640px;margin:auto">' + svg`, `<div class="viz-scroll" style="max-width:860px;margin:auto">' + svg`, "spirals: larger");
  return html;
};
