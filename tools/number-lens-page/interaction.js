// Une seule couche de manipulation pour toutes les vues, branchee sur ce qui est deja dessine : valeur exacte au survol,
// zoom et deplacement des figures qui n'ont pas de traceur commun, reglages gardes d'une ouverture a l'autre.
// Rien n'est calcule ici : chaque nombre affiche vient de la vue elle-meme (son <title> ou son data-tip).
(() => {
  "use strict";
  const SVGNS = "http://www.w3.org/2000/svg";
  const kept = () => window.pgnLensKept;
  // One pass per animation frame, for every pane that changed.
  const queued = (fn) => { const wait = new Set(); let on = false; return item => { wait.add(item); if (on) return; on = true; requestAnimationFrame(() => { on = false; for (const it of [...wait]) { wait.delete(it); try { fn(it); } catch (e) { console.warn("lens kit", e); } } }); }; };
  const panes = () => [...document.querySelectorAll('[id^="native-"].pane')];
  const paneOf = el => el?.closest?.('[id^="native-"].pane') || null;

  // ---- 1. The exact value under the pointer, for every mark that carries a <title> or a data-tip.
  const tip = document.createElement("div");
  tip.id = "lens-tip"; tip.setAttribute("role", "tooltip"); tip.hidden = true;
  document.body.appendChild(tip);
  let hot = null;
  const markOf = el => {
    for (let n = el; n && n.nodeType === 1 && n.tagName.toLowerCase() !== "svg"; n = n.parentNode) {
      if (n.dataset?.tip) return n;
      const t = [...n.children].find(c => c.tagName.toLowerCase() === "title");
      if (t && t.textContent.trim()) { n.dataset.tip = t.textContent.trim(); t.remove(); return n; }
    }
    return null;
  };
  const unhot = () => { hot?.classList.remove("lens-hot"); hot = null; tip.hidden = true; };
  document.addEventListener("pointermove", ev => {
    const svg = ev.target.closest?.("svg:not([data-chart])");
    if (!svg || !paneOf(svg) || ev.buttons) { if (hot) unhot(); return; }
    const mark = markOf(ev.target);
    if (!mark) { if (hot) unhot(); return; }
    if (hot !== mark) { hot?.classList.remove("lens-hot"); hot = mark; mark.classList.add("lens-hot"); tip.textContent = mark.dataset.tip; }
    tip.hidden = false;
    const r = tip.getBoundingClientRect(), x = Math.min(ev.clientX + 14, innerWidth - r.width - 8), y = ev.clientY + 18 + r.height > innerHeight ? ev.clientY - r.height - 12 : ev.clientY + 18;
    tip.style.left = Math.max(4, x) + "px"; tip.style.top = Math.max(4, y) + "px";
  });
  // For the views that read their own marks (the barcode): the same tip, anywhere in the tab.
  window.pgnLensTip = (text, ev) => {
    if (!text) { unhot(); return; }
    hot?.classList.remove("lens-hot"); hot = null;
    tip.textContent = text; tip.hidden = false;
    const r = tip.getBoundingClientRect(), x = Math.min(ev.clientX + 14, innerWidth - r.width - 8), y = ev.clientY + 18 + r.height > innerHeight ? ev.clientY - r.height - 12 : ev.clientY + 18;
    tip.style.left = Math.max(4, x) + "px"; tip.style.top = Math.max(4, y) + "px";
  };
  document.addEventListener("pointerout", ev => { if ((hot || !tip.hidden) && !ev.relatedTarget?.closest?.("svg")) unhot(); });
  document.addEventListener("scroll", unhot, true);

  // ---- 2. Zoom and move for the pictures that are not drawn by the common chart: the whole picture is enlarged, axes with it.
  const MIN = 1 / 64, shown = new Map();            // pane id + picture number -> window kept while the view is open
  const viewBoxOf = svg => (svg.getAttribute("viewBox") || "").trim().split(/[\s,]+/).map(Number);
  const plain = /^native-(spot-real|surprise-board|start|tools)$/;
  const zoomable = svg => {
    const v = svg.dataset.lensBox ? JSON.parse(svg.dataset.lensBox) : viewBoxOf(svg);   // a picture already zoomed keeps its first size
    return v.length === 4 && v.every(Number.isFinite) && (v[2] >= 240 && v[3] >= 120 || svg.clientWidth >= 300 && svg.clientHeight >= 200) && !plain.test(svg.closest(".pane")?.id || "") && !svg.closest("button,.tokens,.keys,summary") && !svg.hasAttribute("data-chart") && !svg.classList.contains("no-zoom") && svg.id !== "live-plot";
  };
  const keyOf = (pane, svg) => pane.id + "#" + [...pane.querySelectorAll("svg")].filter(zoomable).indexOf(svg);
  const setWindow = (svg, win) => {
    const o = JSON.parse(svg.dataset.lensBox), [w, h] = [Math.min(o[2], Math.max(o[2] * MIN, win[2])), Math.min(o[3], Math.max(o[3] * MIN, win[3]))];
    const x = Math.max(o[0], Math.min(o[0] + o[2] - w, win[0])), y = Math.max(o[1], Math.min(o[1] + o[3] - h, win[1]));
    svg.setAttribute("viewBox", [x, y, w, h].map(v => +v.toFixed(4)).join(" "));
    // The dots stay small when the picture is enlarged, so that a zoom tells crowded dots apart (Robert, 22 Dec 2026).
    const small = (w / o[2]) ** 0.7;
    for (const c of svg.querySelectorAll("circle")) {
      const r = +(c.dataset.r ??= c.getAttribute("r"));
      if (r > 0 && r <= 5) c.setAttribute("r", +(r * small).toFixed(4));
    }
    const whole = w >= o[2] && h >= o[3], pane = paneOf(svg), key = keyOf(pane, svg);
    if (whole) shown.delete(key); else shown.set(key, {orig: o.join(" "), win: [x, y, w, h]});
    const bar = svg.lensBar, state = bar?.querySelector(".state");
    if (state) state.textContent = whole ? "Showing everything" : "Zoomed ×" + (o[2] / w).toFixed(1);
    bar?.querySelector('[data-svgz="all"]')?.toggleAttribute("disabled", whole);
    if (pane) { const saved = kept(); saved?.set("svg:" + key, whole ? null : {orig: o.join(" "), win: [x, y, w, h]}); }
  };
  const currentWindow = svg => viewBoxOf(svg);
  const scaleAround = (svg, factor, fx = 0.5, fy = 0.5) => {
    const [x, y, w, h] = currentWindow(svg), nw = w * factor, nh = h * factor;
    setWindow(svg, [x + (w - nw) * fx, y + (h - nh) * fy, nw, nh]);
  };
  const enhance = pane => {
    // A toolbar whose picture was replaced goes with it.
    for (const bar of pane.querySelectorAll(".svg-tools")) { if (bar.querySelector("[data-zoom]")) continue; const next = bar.nextElementSibling; if (!(next?.matches?.("svg[data-lens]") || next?.querySelector?.("svg[data-lens]"))) bar.remove(); }
    for (const svg of pane.querySelectorAll("svg")) {
      if (svg.dataset.lens || !zoomable(svg)) continue;
      svg.dataset.lens = "1";
      const orig = viewBoxOf(svg);
      svg.dataset.lensBox = JSON.stringify(orig);
      const bar = document.createElement("div");
      bar.className = "svg-tools zoom"; bar.setAttribute("role", "group"); bar.setAttribute("aria-label", "Zoom the picture");
      bar.innerHTML = '<button type="button" data-svgz="left" aria-label="Move left">←</button><button type="button" data-svgz="right" aria-label="Move right">→</button>' +
        '<button type="button" data-svgz="up" aria-label="Move up">↑</button><button type="button" data-svgz="down" aria-label="Move down">↓</button>' +
        '<button type="button" data-svgz="out" aria-label="Zoom out">−</button><button type="button" data-svgz="in" aria-label="Zoom in">+</button><button type="button" data-svgz="all" disabled>Show all</button><button type="button" data-enlarge aria-pressed="false">Enlarge</button>' +
        '<span class="state">Showing everything</span><span class="hint">Click, then the wheel zooms · drag moves · double-click shows everything</span>';
      const holder = svg.closest(".viz-scroll") || svg;
      holder.before(bar);
      svg.lensBar = bar;
      svg.setAttribute("tabindex", svg.getAttribute("tabindex") ?? "0");
      // The window of the last visit, when the picture is the same size.
      const was = kept()?.get("svg:" + keyOf(pane, svg)) || shown.get(keyOf(pane, svg));
      if (was?.orig === orig.join(" ") && Array.isArray(was.win)) setWindow(svg, was.win);
    }
  };
  document.addEventListener("click", ev => {
    const b = ev.target.closest?.("[data-svgz]");
    if (b) {
      const holder = b.closest(".svg-tools").nextElementSibling, svg = holder?.matches("svg") ? holder : holder?.querySelector("svg");
      if (!svg?.dataset.lensBox) return;
      const [x, y, w, h] = currentWindow(svg), way = b.dataset.svgz;
      if (way === "all") setWindow(svg, JSON.parse(svg.dataset.lensBox));
      else if (way === "in") scaleAround(svg, 0.5); else if (way === "out") scaleAround(svg, 2);
      else setWindow(svg, [x + (way === "left" ? -w / 2 : way === "right" ? w / 2 : 0), y + (way === "up" ? -h / 2 : way === "down" ? h / 2 : 0), w, h]);
      return;
    }
    if (dragged) { dragged = false; ev.stopPropagation(); ev.preventDefault(); }
  }, true);
  const pointAt = (svg, ev) => { const r = svg.getBoundingClientRect(); return [(ev.clientX - r.left) / r.width, (ev.clientY - r.top) / r.height]; };
  // The wheel belongs to the page (Alex, 25 Dec 2026: "il me reste 5 mm a droite et 5 mm a gauche" to scroll). A click in a
  // picture or a long table gives it the wheel, and its outline says so; Escape or a click elsewhere gives it back.
  // Ctrl + wheel zooms at once. A picture enlarged over the whole tab has no page behind it: it keeps the wheel.
  const holders = "svg[data-chart],svg[data-lens],#live-plot,.wb-table,.table-scroll,.viz-scroll";
  let held = null;
  const tall = box => box.scrollHeight > box.clientHeight + 1;
  const holderAt = el => { const svg = el.closest?.("svg[data-chart],svg[data-lens],#live-plot"); if (svg) return svg;
    for (let box = el.closest?.(".wb-table,.table-scroll,.viz-scroll"); box; box = box.parentElement?.closest(".wb-table,.table-scroll,.viz-scroll")) if (tall(box)) return box;
    return null; };
  // A redrawn picture is a new element: it is known by its place in its view.
  const placeIn = el => { const pane = el.closest(".pane"); return pane ? pane.id + "|" + [...pane.querySelectorAll(holders)].indexOf(el) : ""; };
  const heldNow = () => { if (!held) return null; const [pane, at] = held.split("|"), p = document.getElementById(pane); return p && !p.hidden ? p.querySelectorAll(holders)[Number(at)] || null : null; };
  const markHeld = () => { const now = heldNow(); if (held && !now) held = null; for (const el of document.querySelectorAll(".has-wheel")) if (el !== now) el.classList.remove("has-wheel"); now?.classList.add("has-wheel"); };
  const hold = el => { held = el ? placeIn(el) || null : null; markHeld(); };
  addEventListener("pointerdown", ev => { if (ev.button === 0) hold(holderAt(ev.target)); }, true);
  addEventListener("keydown", ev => { if (ev.key === "Escape" && held) hold(null); }, true);
  new MutationObserver(() => { if (held) markHeld(); }).observe(byId("usage-panel") || document.body, {childList: true, subtree: true, attributes: true, attributeFilter: ["hidden"]});
  addEventListener("wheel", ev => {
    const el = holderAt(ev.target);
    if (!el || ev.ctrlKey || el === heldNow() || ev.target.closest(".lens-large")) return;
    ev.stopImmediatePropagation();
    if (el.matches("svg") && !el.closest(".wb-table,.table-scroll,.viz-scroll")) return;  // the browser scrolls the page itself
    const box = el.matches("svg") ? el.closest(".wb-table,.table-scroll,.viz-scroll") : el;
    if (!tall(box) || Math.abs(ev.deltaX) > Math.abs(ev.deltaY)) return;
    ev.preventDefault();
    scrollBy(0, ev.deltaY * (ev.deltaMode === 1 ? 33 : ev.deltaMode === 2 ? innerHeight : 1));
  }, {capture: true, passive: false});
  document.addEventListener("wheel", ev => {
    const svg = ev.target.closest?.("svg[data-lens]");
    if (!svg || !(ev.ctrlKey || ev.shiftKey)) return;
    ev.preventDefault();
    const [fx, fy] = pointAt(svg, ev);
    scaleAround(svg, (ev.deltaY || ev.deltaX) > 0 ? 1.4 : 1 / 1.4, fx, fy);
  }, {passive: false});
  document.addEventListener("dblclick", ev => { const svg = ev.target.closest?.("svg[data-lens]"); if (svg) setWindow(svg, JSON.parse(svg.dataset.lensBox)); });
  let pan = null, dragged = false;
  document.addEventListener("pointerdown", ev => {
    const svg = ev.target.closest?.("svg[data-lens]");
    if (svg && ev.button === 0 && !ev.shiftKey) pan = {svg, at: [ev.clientX, ev.clientY], win: currentWindow(svg), moved: false};
  });
  document.addEventListener("pointermove", ev => {
    if (!pan) return;
    const r = pan.svg.getBoundingClientRect(), dx = ev.clientX - pan.at[0], dy = ev.clientY - pan.at[1];
    if (!pan.moved && Math.hypot(dx, dy) < 6) return;
    const [x, y, w, h] = pan.win, o = JSON.parse(pan.svg.dataset.lensBox);
    if (w >= o[2] && h >= o[3]) return;              // nothing to move while the whole picture is shown
    pan.moved = true; unhot();
    setWindow(pan.svg, [x - dx / r.width * w, y - dy / r.height * h, w, h]);
  });
  document.addEventListener("pointerup", () => { dragged = !!pan?.moved; pan = null; if (dragged) setTimeout(() => { dragged = false; }, 0); });

  // A click on a mark keeps its exact value open under the picture, to read, copy or compare with the next one.
  document.addEventListener("click", ev => {
    if (ev.target.closest?.("[data-svgz], .picked")) return;
    const svg = ev.target.closest?.("svg:not([data-chart])"), pane = paneOf(svg);
    if (!svg || !pane) return;
    const mark = markOf(ev.target);
    if (!mark) return;
    for (const old of pane.querySelectorAll(".lens-picked")) old.classList.remove("lens-picked");
    for (const old of pane.querySelectorAll(".picked")) old.remove();
    mark.classList.add("lens-picked");
    const strip = document.createElement("div");
    strip.className = "picked"; strip.setAttribute("role", "status");
    const body = document.createElement("span"); body.textContent = mark.dataset.tip;
    strip.innerHTML = '<b>Selected</b> ';
    strip.append(body);
    strip.insertAdjacentHTML("beforeend", ' <button type="button" data-unpick>Close</button><button type="button" data-copy-text>Copy</button>');
    (svg.closest(".viz-scroll") || svg).after(strip);
  });
  document.addEventListener("click", ev => {
    const close = ev.target.closest?.("[data-unpick]"), copy = ev.target.closest?.("[data-copy-text]");
    if (copy) { navigator.clipboard?.writeText(copy.closest(".picked").querySelector("span").textContent).then(() => { copy.textContent = "Copied"; }, () => {}); return; }
    if (!close) return;
    const pane = paneOf(close);
    for (const old of pane?.querySelectorAll(".lens-picked") || []) old.classList.remove("lens-picked");
    close.closest(".picked").remove();
  });

  // ---- Any picture over the whole tab, with its own zoom, its values and its notes. Escape, the same key or another view brings it back.
  let large = null;  // {pane, place, from}: found again when a new block draws the view again
  const bars = pane => [...pane.querySelectorAll(".svg-tools.zoom")], frameOf = bar => bar.closest(".plate") || bar.parentElement;
  // The key of a common chart stands on its title line; the others have it in the corner of the picture.
  const enlargeKey = bar => bar?.querySelector("[data-enlarge]") || bar?.closest("[data-plate]")?.querySelector("[data-enlarge]"), barOf = key => key.closest(".svg-tools") || key.closest("[data-plate]").querySelector(".svg-tools.zoom");
  const shape = () => {
    const bar = large && !large.pane.hidden ? bars(large.pane)[large.place] : null, frame = bar && frameOf(bar);
    for (const old of document.querySelectorAll(".lens-large")) if (old !== frame) old.classList.remove("lens-large");
    for (const b of document.querySelectorAll('[data-enlarge][aria-pressed="true"]')) if (barOf(b) !== bar) { b.setAttribute("aria-pressed", "false"); b.textContent = "Enlarge"; }
    document.documentElement.classList.toggle("lens-large-open", !!frame);
    if (!frame) { large = null; return; }
    if (frame.classList.contains("lens-large")) return;
    const holder = bar.nextElementSibling, svg = holder.matches("svg") ? holder : holder.querySelector("svg"), key = enlargeKey(bar);
    const [, , w, h] = svg.dataset.lensBox ? JSON.parse(svg.dataset.lensBox) : viewBoxOf(svg);
    // A picture taller than the tab (one row under the other) never gets smaller than it was in the page.
    frame.style.setProperty("--lens-least", svg.getBoundingClientRect().width + "px"); frame.style.setProperty("--lens-ratio", w / h); frame.classList.add("lens-large");
    // What stands around the picture keeps its room; the picture takes the rest, and never less than a third of the tab.
    frame.style.setProperty("--lens-around", Math.min(innerHeight * 2 / 3, frame.scrollHeight - svg.getBoundingClientRect().height) + "px");
    key.setAttribute("aria-pressed", "true"); key.textContent = "Close";
  };
  const enlarge = bar => {
    const back = large;
    large = bar ? {pane: paneOf(bar), place: bars(paneOf(bar)).indexOf(bar), at: scrollY} : null;
    unhot(); shape();
    if (large) { enlargeKey(bar).focus(); return; }
    if (!back || back.pane.hidden) return;
    scrollTo(0, back.at); enlargeKey(bars(back.pane)[back.place])?.focus({preventScroll: true});
  };
  document.addEventListener("click", ev => { const b = ev.target.closest?.("[data-enlarge]"); if (b) enlarge(b.getAttribute("aria-pressed") === "true" ? null : barOf(b)); });
  document.addEventListener("keydown", ev => { if (ev.key === "Escape" && large) { ev.preventDefault(); ev.stopPropagation(); enlarge(null); } }, true);
  // The keyboard stays in what is on screen.
  document.addEventListener("focusin", ev => { const frame = document.querySelector(".lens-large"); if (frame && !frame.contains(ev.target)) frame.querySelector('[data-enlarge][aria-pressed="true"]')?.focus(); });

  // ---- 3. Settings kept from one opening to the next, per chain.
  const skip = /^(micro-ticket|section-gap|proof-gap|live-row|records-find|registry-bin)$/;
  const controls = pane => [...pane.querySelectorAll("select[id], input[id]")].filter(c => !skip.test(c.id) && c.type !== "search" && c.type !== "text" && c.type !== "hidden");
  const read = c => c.type === "checkbox" ? c.checked : c.value;
  document.addEventListener("change", ev => {
    const c = ev.target, pane = paneOf(c);
    if (!pane || !c.id || skip.test(c.id) || !(c.matches("select") || c.type === "checkbox" || c.type === "number") || ev.detail === "lens-restore") return;
    kept()?.set("ctl:" + c.id, read(c));
  });
  // Puts the kept settings back; returns false while one of them waits for options that are not there yet.
  const restore = pane => {
    const saved = kept();
    if (!saved?.name("x")) return false;               // the chain is not known yet: try again when a packet arrives
    let waiting = 0;
    const apply = (c, v) => { c.dispatchEvent(new CustomEvent("change", {bubbles: true, detail: "lens-restore"})); };
    for (const c of controls(pane)) {
      const v = saved.get("ctl:" + c.id);
      if (v === null || v === undefined) continue;
      if (c.type === "checkbox") { if (typeof v === "boolean" && c.checked !== v) { c.checked = v; apply(c); } }
      else if (c.matches("select")) {
        if (typeof v !== "string" || c.value === v) continue;
        if ([...c.options].some(o => o.value === v)) { c.value = v; apply(c); } else waiting++;
      } else if (typeof v === "string" && c.value !== v) { c.value = v; apply(c); }
    }
    return waiting === 0;
  };

  // ---- "ln" in the labels of the figures is set in a serif face (a small l and a capital I look the same in the sans-serif of the page). Text of cards and sentences is left alone: a box of its own would cut the line.
  const lnFix = root => {
    const walk = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, {acceptNode: n => /(^|[^A-Za-z])ln(?![A-Za-z])/.test(n.nodeValue) && n.parentElement instanceof SVGElement && !n.parentElement.closest(".ln") ? NodeFilter.FILTER_ACCEPT : NodeFilter.FILTER_REJECT});
    const nodes = []; while (walk.nextNode()) nodes.push(walk.currentNode);
    for (const node of nodes) {
      const svg = node.parentElement instanceof SVGElement, parts = node.nodeValue.split(/(?<![A-Za-z])(ln)(?![A-Za-z])/), frag = document.createDocumentFragment();
      parts.forEach((piece, i) => {
        if (i % 2 === 0) { if (piece) frag.append(piece); return; }
        const span = svg ? document.createElementNS("http://www.w3.org/2000/svg", "tspan") : document.createElement("span");
        span.setAttribute("class", "ln"); span.textContent = piece; frag.append(span);
      });
      // A flex or grid parent would turn every piece into a box of its own: the text stays one item.
      if (/flex|grid/.test(getComputedStyle(node.parentElement).display) && !svg) { const one = document.createElement("span"); one.append(frag); node.replaceWith(one); } else node.replaceWith(frag);
    }
  };
  // ---- Follow the panes.
  const touch = queued(pane => {
    enhance(pane); if (large?.pane === pane) shape(); try { lnFix(pane); } catch (e) { console.warn("lens ln", e); }
    const id = kept()?.name("x");
    if (pane.hidden || !id || pane.dataset.lensRestored === id) return;
    // Options of some lists arrive with the data: ask again on the next changes, ten times at most.
    const tries = Number(pane.dataset.lensTries || 0) + 1;
    pane.dataset.lensTries = String(tries);
    if (restore(pane) || tries >= 10) pane.dataset.lensRestored = id;
  });
  for (const pane of panes()) {
    new MutationObserver(() => touch(pane)).observe(pane, {childList: true, subtree: true, attributes: true, attributeFilter: ["hidden"]});
    touch(pane);
  }
  // A packet may be the first to tell the chain: restore what the open view still waits for.
  const wrap = () => {
    const inner = window.pgnLensChannel;
    if (typeof inner !== "function") return;
    window.pgnLensChannel = packet => { const r = inner(packet); for (const pane of panes()) if (!pane.hidden) touch(pane); return r; };
  };
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", wrap, {once: true}); else wrap();
})();
