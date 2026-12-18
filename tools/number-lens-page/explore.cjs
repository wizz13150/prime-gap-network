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
  return html;
};
