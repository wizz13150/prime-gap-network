// Famille « Explore » : le code-barres des rapports se lit au survol, se deplace a la souris et se zoome par paliers.
module.exports = (html, once) => {
  html = once(html, '<option value="256">256 tickets</option><option value="32">32 tickets</option>',
    '<option value="4096">4,096 tickets</option><option value="1024">1,024 tickets</option><option value="256">256 tickets</option><option value="64">64 tickets</option><option value="32">32 tickets</option><option value="8">8 tickets</option>', "barcode: paliers");
  html = once(html, `svg.addEventListener("click", ev => {
    if (live.status !== "ready" || !live.rows.length) return;`, `svg.addEventListener("click", ev => {
    if (moved || live.status !== "ready" || !live.rows.length) return;`, "barcode: clic apres un deplacement");
  html = once(html, `    else info(location);
  });
  lane();`, `    else info(location);
  });
  // The report under the pointer, read from its exact interval; a drag moves the window; Ctrl + wheel steps through the zoom choices around the report under the pointer.
  const placeOf = ev => {
    const point = svg.createSVGPoint(); point.x = ev.clientX; point.y = ev.clientY;
    const {x, y} = point.matrixTransform(svg.getScreenCTM().inverse());
    if (x < 28 || x >= 952 || y < 37 || y > 110) return null;
    const count = windowSize(), from = live.origin + low * live.unit, to = from + count * live.unit, at = from + BigInt(Math.floor((x - 28) * 1000)) * (to - from) / 924000n;
    return {at, hit: live.rows.findIndex(row => row.a <= at && at < row.b)};
  };
  let grab = null, moved = false;
  svg.addEventListener("pointermove", ev => {
    if (grab || live.status !== "ready" || !live.rows.length) return;
    const p = placeOf(ev), row = p && live.rows[p.hit];
    window.pgnLensTip?.(!p ? "" : row ? (row.ticket ? "Ticket " + row.ticket : "Revealed report") + "\\n[" + row.a + ", " + row.b + ")\\naudits " + (row.audits.join(" / ") || "unknown") + " · registered in block " + fmt.format(row.registered) + (row.settled === null ? "" : ", settled in block " + fmt.format(row.settled)) : "No revealed report here\\nposition " + p.at, ev);
  });
  svg.addEventListener("pointerleave", () => window.pgnLensTip?.(""));
  svg.addEventListener("pointerdown", ev => { if (ev.button === 0 && live.status === "ready" && windowSize() < live.cells) { grab = {x: ev.clientX, low}; moved = false; } });
  document.addEventListener("pointermove", ev => {
    if (!grab) return;
    const r = svg.getBoundingClientRect(), dx = (ev.clientX - grab.x) / r.width * 980;
    if (!moved && Math.abs(dx) < 4) return;
    moved = true; window.pgnLensTip?.("");
    const count = windowSize();
    let next = grab.low - BigInt(Math.round(dx / 924 * Number(count)));
    if (next + count > live.cells) next = live.cells - count;
    low = next < 0n ? 0n : next;
    draw();
  });
  document.addEventListener("pointerup", () => { grab = null; setTimeout(() => { moved = false; }, 0); });
  svg.addEventListener("wheel", ev => {
    if (!(ev.ctrlKey || ev.shiftKey) || live.status !== "ready" || !live.rows.length) return;
    ev.preventDefault();
    const next = zoom.selectedIndex + (ev.deltaY > 0 ? -1 : 1), p = placeOf(ev);
    if (next < 0 || next >= zoom.options.length) return;
    if (p && p.hit >= 0) focus = p.hit;
    zoom.selectedIndex = next;
    zoom.dispatchEvent(new Event("change", {bubbles: true}));
  }, {passive: false});
  lane();`, "barcode: survol, deplacement, molette");
  // Recurrence plot: the two hundredths under the pointer, their counts, and whether they recur.
  html = once(html, `'<svg viewBox="0 0 ' + S + " " + S + '" role="img" aria-label="Recurrence plot of one ticket">`, `'<svg viewBox="0 0 ' + S + " " + S + '" data-recur="' + [M, c, S, eps].join(",") + "|" + ex.join(",") + '" role="img" aria-label="Recurrence plot of one ticket">`, "recurrence: donnees du survol");
  html = once(html, "  function recurrence(p) {", `  document.addEventListener("pointermove", ev => {
    const svg = ev.target.closest?.("svg[data-recur]");
    if (!svg) return;
    const [geo, vals] = svg.dataset.recur.split("|"), [M, c, S, eps] = geo.split(",").map(Number), ex = vals.split(",").map(Number), r = svg.getBoundingClientRect(), k = S / r.width;
    const i = Math.floor(((ev.clientX - r.left) * k - M) / c), j = Math.floor((S - M - (ev.clientY - r.top) * k) / c);
    if (i < 0 || j < 0 || i > 99 || j > 99) { window.pgnLensTip?.(""); return; }
    const diff = Math.abs(ex[i] - ex[j]);
    window.pgnLensTip?.("Hundredth " + (i + 1) + " (count " + ex[i] + ") against hundredth " + (j + 1) + " (count " + ex[j] + ")\\n|difference| " + diff.toFixed(3) + (i === j ? " · the diagonal itself" : diff <= eps ? " ≤ " + eps.toFixed(3) + ": they recur" : " > " + eps.toFixed(3) + ": they do not recur"), ev);
  });
  function recurrence(p) {`, "recurrence: survol");

  // Spirals: the number under the pointer. The cells are numbered by walking the spiral and turning it to match the rows the sieve sent.
  html = once(html, "function picture(p) {\n    const ulam = pick.layout.value", `let now = null;
  const walkOffsets = side => {
    const half = (side - 1) / 2, cells = new Map(); let x = 0, y = 0, n = 0, len = 1, dx = 1, dy = 0;
    cells.set("0,0", 0);
    while (n < side * side - 1) {
      for (let leg = 0; leg < 2 && n < side * side - 1; leg++) {
        for (let k = 0; k < len && n < side * side - 1; k++) { x += dx; y += dy; n++; if (Math.abs(x) <= half && Math.abs(y) <= half) cells.set(x + "," + y, n); }
        [dx, dy] = [-dy, dx];
      }
      len++;
    }
    return cells;
  };
  // Turn and mirror the walk until it agrees with the first rows of the sieve.
  const orient = (cells, rows, start) => {
    const turns = [(x, y) => [x, y], (x, y) => [-y, x], (x, y) => [-x, -y], (x, y) => [y, -x]];
    const byOffset = new Map([...cells].map(([k, n]) => [n, k.split(",").map(Number)]));
    for (const mirror of [false, true]) for (const turn of turns) {
      const at = n => { const [x, y] = byOffset.get(n) || [NaN, NaN]; const [a, b] = turn(mirror ? -x : x, y); return [a, b]; };
      if (rows.slice(0, 40).every(r => { const [a, b] = at(r[0] - start); return a === r[1] && b === r[2]; })) return at;
    }
    return null;
  };
  body.addEventListener("pointermove", ev => {
    const svg = ev.target.closest?.("svg"), s = now;
    if (!svg || !s || !svg.closest("#spirals-body")) return;
    const m = svg.getScreenCTM(); if (!m) return;
    const point = svg.createSVGPoint(); point.x = ev.clientX; point.y = ev.clientY;
    const {x, y} = point.matrixTransform(m.inverse()), half = (s.side - 1) / 2;
    let text = "";
    if (s.ulam) {
      const ux = Math.round(x), uy = Math.round(-y);
      if (Math.abs(ux) <= half && Math.abs(uy) <= half) {
        if (!s.place) {
          const cells = walkOffsets(s.side), at = orient(cells, s.rows, s.start);
          s.place = new Map();
          if (at) for (let off = 0; off < s.side * s.side; off++) { const [a, b] = at(off); s.place.set(a + "," + b, off); }
        }
        const off = s.place.get(ux + "," + uy);
        if (off !== undefined) { const n = s.start + off; text = "Number " + fmt.format(n) + "\\n" + (s.lit.has(n) ? "prime, followed by a large gap" : s.set.has(n) ? (s.random ? "odd number kept at random" : "prime") : (s.random ? "not kept by this replicate" : "not prime")) + "\\nplace (" + ux + ", " + uy + ") from the centre"; }
      }
    } else {
      let best = null, d2 = 1.6;
      for (const r of s.rows) { const d = (r[3] - x) ** 2 + (-r[4] - y) ** 2; if (d < d2) { d2 = d; best = r; } }
      if (best) text = "Number " + fmt.format(best[0]) + "\\n" + (s.lit.has(best[0]) ? "prime, followed by a large gap" : s.random ? "odd number kept at random" : "prime");
    }
    window.pgnLensTip?.(text, ev);
  });
  function picture(p) {
    const ulam = pick.layout.value`, "spirals: survol");
  html = once(html, '    svg += "</svg>";\n    const keys = [[random ? colors.model', '    svg += "</svg>";\n    now = {ulam, random, side: p.side, start: Number(p.start), rows: rows.filter(r => Array.isArray(r) && r.length === 5), set: new Set(rows.filter(Array.isArray).map(r => r[0])), lit: gaps};\n    const keys = [[random ? colors.model', "spirals: donnees du survol");
  return html;
};
