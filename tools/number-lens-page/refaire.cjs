// Reconstruit assets/number-lens.html depuis la page de la Beta 130. node refaire.cjs <page d'origine> <page neuve>
const fs = require("fs"), path = require("path");
const {V, R} = require("./textes.cjs"), panes = require("./volets.cjs");
const [from, to] = process.argv.slice(2);
let html = fs.readFileSync(from, "utf8");
const here = f => fs.readFileSync(path.join(__dirname, f), "utf8");
const once = (text, old, now, name = String(old).slice(0, 70)) => {
  const n = typeof old === "string" ? text.split(old).length - 1 : (text.match(new RegExp(old.source, old.flags.includes("g") ? old.flags : old.flags + "g")) || []).length;
  if (n !== 1) throw Error(n + " fois : " + name);
  return typeof old === "string" ? text.split(old).join(now) : text.replace(old, () => now);
};
const between = (text, a, b, now, keepEnd = true) => {
  const i = text.indexOf(a); if (i < 0 || text.indexOf(a, i + 1) >= 0) throw Error("debut : " + a.slice(0, 80));
  const j = text.indexOf(b, i + a.length); if (j < 0) throw Error("fin : " + b.slice(0, 80));
  return text.slice(0, i) + now + text.slice(keepEnd ? j : j + b.length);
};
const att = s => s.replace(/&(?!amp;|lt;|gt;)/g, "&amp;");

// ---- Donnees embarquees : il ne reste que le crible exact.
const lines = html.split("\n"), at = lines.findIndex(l => l.startsWith('{"groups":'));
const rest = lines[at].slice(lines[at].indexOf("</script>") < 0 ? lines[at].length : lines[at].indexOf("</script>"));
const old = JSON.parse(lines[at].slice(0, lines[at].length - rest.length));
const names = {start: "Start here", explore: "Explore", inspect: "Inspect", models: "Models & records", compare: "Compare", sources: "Source + Export", tools: "All tools"};
const origins = {chain: ["Gaps and reports of the current chain", "observed"], own: ["This computer", "observed"], sieve: ["Exact sieve on this computer", "exact"], all: ["Every source", "observed"]};
const groups = Object.keys(names).map(g => [g, names[g], V.filter(v => v[0] === g).map(v => [v[1], v[2], ...origins[v[5]]])]);
lines[at] = JSON.stringify({groups, data: {firstPairs: old.data.firstPairs}, exports: {"firsts-csv": old.exports["firsts-csv"]}}) + rest;
html = lines.join("\n");

// ---- Volets.
const info = new Map(V.map(v => [v[1], v]));
html = html.replace(/<section class="pane" id="native-([a-z0-9-]+)"[\s\S]*?(?=<section class="pane" id="native-|<\/div><\/section><\/main>)/g, (pane, key) => {
  const v = info.get(key); if (!v) throw Error("volet inconnu " + key);
  let body = pane;
  if (panes.tools[key] !== undefined || key === "source-export" || key === "start")
    body = `<section class="pane real" id="native-${key}" hidden aria-labelledby="title-${key}"><h2 id="title-${key}"></h2>` +
      (key === "source-export" ? panes.exportsBody : key === "start" ? panes.start : `<div class="tools real-tools">${panes.tools[key]}</div><div class="stack" id="${key}-body"></div>`) + "</section>";
  body = body.replace(/<p class="eyebrow">[\s\S]*?<\/p>/, "").replace(/<p class="lead">[\s\S]*?<\/p>/, "");
  const lead = v[7] || v[4] || (key === "start" ? "What the network has found between the primes, and how to read it." : key === "tools" ? "" : null);
  return once(body, /(<h2 id="title-[^"]+">)[\s\S]*?<\/h2>/, `<h2 id="title-${key}">${att(v[2])}</h2>` + `<p class="lead">@@${key}@@</p>`, "titre " + key);
});
const present = new Set([...html.matchAll(/id="native-([a-z0-9-]+)"/g)].map(m => m[1]));
const missing = V.map(v => v[1]).filter(k => !present.has(k));
// Vues qui vivaient dans les deux volumes : leur volet est neuf.
const fresh = missing.map(key => { if (panes.tools[key] === undefined) throw Error("sans volet " + key); return `<section class="pane real" id="native-${key}" hidden aria-labelledby="title-${key}"><h2 id="title-${key}">${att(info.get(key)[2])}</h2><p class="lead">@@${key}@@</p><div class="tools real-tools">${panes.tools[key]}</div><div class="stack" id="${key}-body"></div></section>`; }).join("\n");
html = once(html, '<section class="pane real" id="native-source-export"', fresh + '\n<section class="pane real" id="native-source-export"');

// Barre au-dessus des vues : les chiffres du reseau, puis les vues de la meme famille.
html = between(html, '<div class="lens-context" id="lens-context"', '<div id="route-status"', `<div class="lens-context" id="lens-context" aria-label="The network now">` +
  [["band-block", "Chain block"], ["band-tickets", "Revealed tickets"], ["band-gaps", "Published gaps"], ["band-merit", "Best merit"], ["band-own", "Your tickets with gaps"]].map(([id, t]) => `<div class="figure"><span>${t}</span><strong id="${id}">…</strong></div>`).join("") +
  `<span class="ctx-pin" id="ctx-pin" hidden><i></i><span id="ctx-pin-text"></span><button type="button" id="ctx-pin-clear" aria-label="Clear the pinned gap">✕</button></span></div>` +
  `<div class="viewbar" id="view-bar"><div class="lens-crumb" id="lens-crumb"></div><div class="view-tabs" id="view-tabs" role="tablist" aria-label="Views in the selected section"></div><p id="question-trail" hidden></p>` +
  `<details id="reading" hidden><summary>How to read this view</summary><div class="reading"><div><b>What you see</b><p id="reading-see"></p></div><div><b>What would be surprising</b><p id="reading-surprise"></p></div><div><b>What can mislead</b><p id="reading-mislead"></p></div></div></details></div>` +
  `<p id="export-status" class="truth" data-kind="live" role="status" hidden></p>`);
html = once(html, /href="#two-orders" aria-controls="usage-panel"/, 'href="#fold" aria-controls="usage-panel"');
// Le code-barres ne garde que la chaine et le registre.
html = once(html, /<button id="barcode-archive"[\s\S]*?<\/button>/, "");
html = between(html, '<div id="report-lane" hidden>', '<section class="plate model-desc" id="registry-lane"', "");
html = once(html, /<p class="meta">A revealed report is confirmed in a block and passed[\s\S]*?<\/p>/, "");
html = once(html, /<p class="meta">Once a matching snapshot is available[\s\S]*?<\/p>/, "");

// ---- Script de navigation.
html = once(html, "const {groups, volumes, data, exports} = payload;", "const {groups, data, exports} = payload;");
html = between(html, "// Synthetic teaching screens are grouped apart", "function exportStatus(", `// The "Lessons" sub-tab: ten views that teach one method each, drawn from the same real data as the others.
const lessonKeys = ["range-atlas","folded-territory","ticket-microscope","fixture-records","fold","gap-heatmap","pattern-lab","residue-flows","data-access","method"];
{
  const lessons = [];
  for (const group of groups) group[2] = group[2].filter(view => lessonKeys.includes(view[0]) ? (lessons.push(view), false) : true);
  lessons.sort((a, b) => lessonKeys.indexOf(a[0]) - lessonKeys.indexOf(b[0]));
  groups.push(["lessons", "Lessons", lessons]);
}
// Views refreshed by the script of the revealed reports.
const liveKeys = new Set(["fingerprint-live","disclosure-span","two-orders","delays","matrix-live"]);
`);
// Registre des vues : familles et lectures d'origine, phrases reelles.
const source = html.slice(html.indexOf("const catalogue = {"), html.indexOf("const routes = new Map("));
const catalogue = new Function(source + "; return catalogue;")();
const families = catalogue.families.map(f => [f[0], f[1]]);
const views = {}, reading = {};
for (const v of V) {
  const [, key, , family, sentence, , model] = v; if (key === "start" || key === "tools") continue;
  const was = catalogue.views[key];
  views[key] = [family, sentence || was[1]]; const chance = model === "@" ? was[2] : model; if (chance) views[key].push(chance);
  reading[key] = R[key] || catalogue.reading[key]; if (!reading[key]) throw Error("sans aide : " + key);
}
reading["provenance-live"][2] = "A data set is as old as its arrival time; press Refresh to read the chain again.";
const questions = [["How big can a gap get?", ["gap-scale-live", "gap-scale", "extremes-live"]], ["Are the largest gaps random?", ["extremes-live", "merit-tail", "surprise-board"]], ["What is inside one gap?", ["gap-section-live", "gap-section", "exact-records"]],
  ["Where has the network looked?", ["range-atlas", "barcode", "disclosure-span"]], ["Is there a rhythm?", ["fingerprint-live", "fold", "folded-territory"]], ["Do some residues come back more often?", ["residue-ring", "residue-flows", "residue-maps"]],
  ["How does the network behave?", ["two-orders", "delays", "matrix-live"]], ["Can I trust a pattern?", ["pattern-lab", "field-test", "surprise-board"]]];
const row = o => "{\n" + Object.entries(o).map(([k, v]) => "    " + JSON.stringify(k) + ": " + JSON.stringify(v)).join(",\n") + "}";
html = between(html, "const catalogue = {", "const routes = new Map(", `const catalogue = {
  families: ${JSON.stringify(families)},
  // Eight questions, each a short path through existing views (study, section 3.2).
  questions: ${JSON.stringify(questions)},
  reading: ${row(reading)},
  views: ${row(views)},
};
`);
html = html.replace(/@@([a-z0-9-]+)@@/g, (_, key) => { const v = info.get(key); return att(v[7] || (views[key] ? views[key][1] : key === "start" ? "What the network has found between the primes, and how to read it." : "Every view of the Number Lens, by family, with what it holds now.")); });
html = once(html, "const mounted = new Map();\n", "");
html = between(html, "function frameFor(volume) {", "function go(key, focusHeading = false) {", "");
html = once(html, /  const \[id,label,source,kind,volume\] = route\.view;.*\n/, "  const [id,label] = route.view;\n");
html = once(html, /  byId\("route-context"\)\.textContent = context;\n.*\n  truth\(lessonKeys.*\n/, "");
html = once(html, 'textContent = label + ". " + context;', 'textContent = label + ".";');
html = once(html, /  if \(id === "first-known"\) describeFirst\(\);\n  if \(id === "barcode"\) describeLane\(\);\n/, "");
html = between(html, "  for (const [n, entry] of mounted)", "  if (wantedFocus) panel.focus", "  window.pgnScienceShow?.(id);\n\n");
// Toutes les vues : une carte par vue, avec ce qu'elle contient maintenant.
html = between(html, "const viewGlyph = {", "function paintCatalogue() {", `function toolTags(key) {
  const kind = routes.get(key).view, tags = [];
  if (kind[3] === "exact") tags.push(["exact", "Exact sieve"]);
  else if (kind[2] === "This computer") tags.push(["own", "This computer"]);
  else tags.push(["live", "Current chain"]);
  if (lessonKeys.includes(key)) tags.push(["lesson", "Lesson"]);
  if (catalogue.views[key]?.[2]) tags.push(["null", "Against chance: " + catalogue.views[key][2]]);
  return tags;
}
`);
html = once(html, 'const filters = [["all", "All"], ["real", "Real data"], ["live", "Live chain"], ["null", "Compared with chance"], ["lesson", "Lessons"], ["new", "New tools"]];', 'const filters = [["all", "All"], ["live", "Current chain"], ["own", "This computer"], ["exact", "Exact sieve"], ["null", "Against chance"], ["lesson", "Lessons"]];');
html = once(html, 'catalogueFilter === "all" || (catalogueFilter === "real" ? !tags.includes("lesson") : tags.includes(catalogueFilter))', 'catalogueFilter === "all" || tags.includes(catalogueFilter)');
html = once(html, /  byId\("native-tools"\)\?\.classList\.toggle\("one-family", !!only\);\n.*\n/, '  byId("title-tools").textContent = only ? only[1] : "All tools";\n  byId("title-tools").nextElementSibling.textContent = only ? familyWords[only[0]] || "" : "Every view of the Number Lens, by family, with what it holds now.";\n');
html = once(html, `html += '<h3 class="tool-family">'`, `html += (only ? "" : '<h3 class="tool-family">'`);
html = once(html, `' views') + '</small></h3><div class="tool-cards">' +`, `' views') + '</small></h3>') + '<div class="tool-cards">' +`);
html = once(html, /glyph\(viewGlyph\[key\].*?\) \+ '<b>'/, "'<b>'");
html = once(html, `'<span class="tool-tags">' + toolTags(key)`, `'<span class="tool-now">' + esc(window.pgnToolReading?.(key) || "") + '</span><span class="tool-tags">' + toolTags(key)`);
html = once(html, "// How to read this view: three boxes for the views Horizon draws itself; the volumes carry their own.", "// How to read this view: closed until asked, always under the sentence of the view.");
html = once(html, "  box.hidden = !text;\n", "  box.hidden = !text; box.open = false;\n  byId(\"title-\" + id)?.nextElementSibling?.after(box);\n");
html = once(html, '" Mine a few tickets with the Light Miner and they appear here.</p>"', '"</p>"');
// Code-barres d'archive, courbes figees et anciens scenarios : retires.
html = between(html, "const r = data.reportIndex;", 'document.addEventListener("click",ev => {\n  const button = ev.target.closest("button[data-export]");', `let laneShown = "live";
function showLane(which) {
  laneShown = which === true ? "registry" : which === false ? "live" : which;
  byId("barcode-reports").setAttribute("aria-pressed", String(laneShown === "live"));
  byId("barcode-registry").setAttribute("aria-pressed", String(laneShown === "registry"));
  byId("live-lane").hidden = laneShown !== "live";
  byId("registry-lane").hidden = laneShown !== "registry";
}
byId("barcode-reports").addEventListener("click", () => showLane("live"));
byId("barcode-registry").addEventListener("click", () => showLane("registry"));

`);
html = once(html, '  byId("barcode-archive").addEventListener("click",()=>{userChoseLane=true;});\n', "");
html = html.replace(/^\s*describeLane\(\);\n/gm, "");
// Registre : la plage exploree, avec le zoom par cellule.
html = once(html, "  if (zoomButton) zoomButton.hidden=true;\n", "  if (zoomButton) zoomButton.hidden=!host;\n");
html = once(html, "return {first,last,bins,height:input.height,", "return {first,last,bins,width:exact(input.ticket_width),height:input.height,");
html = once(html, "zoomButton.disabled=current.b-current.a<256n||atlas.bins.length===1;", "zoomButton.disabled=current.b-current.a<=atlas.width||atlas.bins.length===1;");
html = once(html, '        readyPanel.hidden=false;\n        manifest.hidden=false;\n', '        readyPanel.hidden=false;\n        manifest.hidden=false;\n        if (packet.focused!==true) window.pgnAtlasRead?.(atlas);\n');
html = html.replace('note.textContent="Each mark shows that a stage is present somewhere in its arithmetic bin. Select a bin to see exact stage counts and positions.";', 'note.textContent="The explored range of the chain, cut in equal bins. Choose a bin for its exact counts.";');
// Lecture des rapports : phrases courtes.
html = between(html, "  // Retained-list ceiling: not measurable on this chain", "  // Disclosure delays: registration to audit settlement", "");
html = once(html, "const views = {fingerprint, span, orders, cap, delays, matrix};", "const views = {fingerprint, span, orders, delays, matrix};");
html = once(html, '"not a property of prime gaps: the chain does not publish gap counts per ticket."', '"not a property of prime gaps."');
html = once(html, '        "The chain does not publish gap counts per report, so this matrix counts reports, not gaps.")', '        "Gaps have their own matrix: Gap distribution matrix.")');
html = once(html, /\. ' \+\n\s*"Volume I and Volume II keep their own methodology notes; they are not the current chain\.<\/p>";/, ".</p>';");
// Bandeau : les tickets de cet ordinateur.
html = between(html, "  // The mockup's 'Data on screen' bar says", "  // The mockup's pin:", `  // The figures band: how many of this computer's tickets hold gaps, from the packets themselves.
  const context = packet => {
    const own = document.getElementById("band-own");
    if (!own || packet?.channel !== "extremes" || packet.source !== "own" || packet.status === "loading") return;
    own.textContent = packet.status !== "unavailable" && Number.isFinite(Number(packet.tickets)) ? Number(packet.tickets).toLocaleString("en-US") : "None here";
  };
`);
// Rail : plus de lecons ; le fil montre les vues soeurs.
html = once(html, `'<p class="sep">Tool families</p>' + order`, `'<p class="sep"></p>' + order`);
html = once(html, /    crumb\.innerHTML = id === "start"[\s\S]*?"<\/span>";\n/, `    crumb.innerHTML = id === "start" || id === "tools" || !current || !family ? "" : [...routes.keys()].filter(k => familyOf(k) === family[0]).map(k =>
      '<button type="button" data-view="' + k + '"' + (k === id ? ' aria-current="page"' : "") + ">" + esc(routes.get(k).view[1]) + "</button>").join("");
`);
html = once(html, /  crumb\.addEventListener\("click", .*\n/, `  crumb.addEventListener("click", ev => { const b = ev.target.closest("button[data-view]"); if (b) go(b.dataset.view); });\n`);
// The rail lights "Lessons" only when the view was opened from that shortcut; a view reached from anywhere else lights its own family.
html = once(html, 'current?.group === "lessons" ? "lessons" : familyOf(id);', 'current?.group === "lessons" && viaLessons ? "lessons" : familyOf(id);');
html = once(html, "  const familyOf = id => catalogue.views[id]?.[0] || null;\n  function paint() {\n    const id = current?.view[0];\n", "  const familyOf = id => catalogue.views[id]?.[0] || null;\n  let viaLessons = false;\n  function paint() {\n    const id = current?.view[0];\n    if (current?.group !== \"lessons\") viaLessons = false;\n");
html = once(html, 'else if (key === "lessons") byId("tab-lessons")?.click();\n    else openFamily(key);', 'else if (key === "lessons") { viaLessons = true; byId("tab-lessons")?.click(); }\n    else { viaLessons = false; openFamily(key); }');
html = once(html, 'if (b) go(b.dataset.view); });\n  // Every route change', 'if (b) { viaLessons = false; go(b.dataset.view); } });\n  // Every route change');
html = html.replace(/ \(study of 9 Dec 2026, section 3\.3\): Start here, the tool families with their counts, Lessons and/, " (study of 9 Dec 2026, section 3.3): Start here, the tool families with their counts and");

// ---- Habillage, puis les vues neuves, en dernier : elles enveloppent tous les canaux.
html = html.replace(/\.truth\[data-kind=(frozen|lesson)\]\{[^}]*\}\n/g, "").replace(/\.ctx-tag[^{}]*\{[^}]*\}/g, "");
html = once(html, "</style><style>.pgn-boot", "</style><style>\n" + here("style.css") + "</style><style>.pgn-boot");
html = once(html, "// In Horizon the page is 6 MB: the browser paints", "// The browser paints");
html = require("./explore.cjs")(html, once);
html = require("./visuel.cjs")(html, once);
const last = html.lastIndexOf("</script>") + "</script>".length;
html = html.slice(0, last) + "<script>" + here("vues.js") + "</script><script>" + here("arrange.js") + "</script><script>" + here("interaction.js") + "</script><script>" + here("lessons.js") + "</script>" + html.slice(last);
html = html.replace(/#route-context[^{]*\{[^}]*\}\n?/g, "");
// Graphiques d'origine : texte a la taille des autres ; l'echelle des ecarts n'est ecrite que dans le tableau des verdicts.
html = html.replace(/ ?Sigma ruler: under 2 ordinary · 2 to 3 worth a look · 3 to 5 rare · 5 and more check twice( \(look for a mistake first\))?\.?/g, "");
html = html.replace(/" \+ \((big\.floor \|\| many\.floor) \? "; \\u2265/, '" + ($1 ? "\\u2265').replace(/hold 95% of them\." \+\n\s*\((drift\.floor \|\| clustering\.floor) \? "; \\u2265/, 'hold 95% of them." + ($1 ? " \\u2265').replace(/(distance may be larger\." : )"\."\)/g, '$1"")');
html = html.replace(/(fill="#(?:a5c2c1|69efc5)" font-size=")(?:24|22|18|16)"/g, '$113"').replace('(q > 36 ? 11 : 16)', '(q > 36 ? 11 : 13)');
html = once(html, /  const footer = \(\) => note\([\s\S]*?;\n/, '  const footer = () => "";\n');
html = once(html, "const h = c / top * 170, label", "const h = c / top * 150, label");
html = once(html, /window\.chrome\?\.webview && pairs\.length \? note\("Comparing with chance: Horizon is shuffling the block delays\."\)/, 'pairs.length && pairs.every(p => p[1] === pairs[0][1]) ? note("Every delay is the same: there is nothing to compare with chance.") :\n      window.chrome?.webview && pairs.length ? note("Comparing with chance: Horizon is shuffling the block delays.")');
html = html.replace(/Granville 2e\^-γ \(ln p\)² scales/, "Granville 2e⁻ᵞ (ln p)² scales").replace("Granville 2e^-γ (ln p)²", "Granville 2e⁻ᵞ (ln p)²");
// Gap sizes on the current chain : l'axe suit la plage exploree (les points sont separes) ; deux decades au choix.
html = html.replace(/(<select id="scale-live-axis">[\s\S]*?<\/select>)/, '$1<label for="scale-live-span">Range</label><select id="scale-live-span"><option value="explored">Explored range</option><option value="wide">Two decades</option></select>');
html = once(html, 'axis: byId("scale-live-axis"), refresh', 'axis: byId("scale-live-axis"), span: byId("scale-live-span"), refresh');
html = once(html, '  pick.axis.addEventListener("change", draw);\n  pick.refresh.addEventListener("click", () => send("refresh-extremes", {force: true}));', '  pick.axis.addEventListener("change", draw);\n  pick.span.addEventListener("change", draw);\n  pick.refresh.addEventListener("click", () => send("refresh-extremes", {force: true}));');
html = once(html, '    if (x1 - x0 < 2) { const c = (x0 + x1) / 2; x0 = c - 1; x1 = c + 1; }\n    x0 = Math.max(1, x0 - 0.3); x1 += 0.3;',
  '    const near = pick.span.value === "explored" && x1 - x0 < 0.5 && x1 > x0;\n    if (near) { const m = (x1 - x0) * 0.03; x0 -= m; x1 += m; }\n    else { if (x1 - x0 < 2) { const c = (x0 + x1) / 2; x0 = c - 1; x1 = c + 1; } x0 = Math.max(1, x0 - 0.3); x1 += 0.3; }\n    const decade = Math.floor(x0 + 1e-9);');
html = once(html, '    for (const t of nice(x0, x1, 8)) svg +=', '    if (near) for (const t of nice(Math.pow(10, x0 - decade), Math.pow(10, x1 - decade), 7)) svg += \'<text x="\' + X(Math.log10(t) + decade).toFixed(1) + \'" y="\' + (B + 26) + \'" text-anchor="middle" fill="#a5c2c1" font-size="13">\' + String(+t.toFixed(8)) + "</text>";\n    else for (const t of nice(x0, x1, 8)) svg +=');
html = once(html, 'font-size="13">size of the lower prime p</text>\';', 'font-size="13">lower prime p\' + (near ? ", in units of 1e" + decade : "") + "</text>";');
// Noms des verdicts en clair, et « Your » seulement pour les rapports de cet ordinateur.
html = once(html, 'num(p.ln_x) ? p.ln_x.toFixed(2) : "—", "ln x, the height"', 'num(p.ln_x) ? p.ln_x.toFixed(2) : "—", "Height of the tickets, ln p"');
html = once(html, '"Your most unusual ticket, as the best of "', '(p.source === "own" ? "Your most" : "Most") + " unusual ticket, as the best of "');
html = once(html, 'body.innerHTML = summary(p) + records(p) + rarity(p) +', 'body.innerHTML = summary(p) + records(p) + (own ? rarity(p) : rarity(p).replace("Your ticket, against Granville", "The ticket, against Granville").replace("the best of your tickets", "the best of these tickets")) +');
html = once(html, '(packet.source ? " · " + packet.source : "") + (packet.height ?', '(packet.source ? " · " + (packet.source === "own" ? "your reports" : packet.source === "sieve" ? "exact sieve" : "current chain") : "") + (packet.height ?');
html = once(html, 'path.join(" · ").replace(/_/g, " ")', 'path.map(k => words[k] ?? k).filter(Boolean).join(" · ").replace(/_/g, " ")');
html = once(html, '  function collect(packet) {', `  const words = {"nulls.by.registered": "by registration block", "nulls.by.settled": "by settlement block", "nulls.overall": "reports by place and block", "nulls.largest": "largest break", "nulls.breaks": "number of breaks", "nulls.drift": "drift over the chain", "nulls.clustering": "slow and fast periods",
    "merits.stats.run": "longest run above the median", "merits.stats.window": "luckiest stretch", "merits.stats.lag1": "memory from one ticket to the next", "merits.stats.slope": "drift", "lengths.excess": "mean length above the level", "lengths.six": "multiples of 6",
    "shapes.stats.clumpiness": "groups on the map", "shapes.stats.isolation": "most isolated ticket", "shapes.stats.groups": "longest-lived group", "shapes.stats.loops": "longest-lived loop", "spacing.stats.cv": "spread of the spacings", "spacing.stats.short": "short spacings",
    "rhythms.stats.spectrum": "strongest period", "rhythms.stats.spectrum_wheel": "strongest period after the small primes", "rhythms.stats.acf": "autocorrelation", "rhythms.stats.determinism": "recurrence lines against shuffles", "rhythms.stats.determinism_phase": "recurrence lines against the same spectrum", "spirals.stat": "richest diagonal",
    "consecutive.stats.forbidden_pairs": "forbidden pairs of gaps", "consecutive.stats.forbidden_triples": "forbidden triplets of gaps", "consecutive.stats.lag1": "memory from one gap to the next", "consecutive.stats.same_gap": "same gap twice in a row"};
  const views = {"two-orders": "Numerical and chain order", "matrix-live": "Distribution matrix", "disclosure-span": "Disclosure span", "fingerprint-live": "Recurrence fingerprint", delays: "Disclosure delays"};
  function collect(packet) {`);
html = once(html, 'const base = (names[packet.channel] || packet.channel)', 'const base = (packet.channel === "nulls" && views[packet.view] || names[packet.channel] || packet.channel)');
html = once(html, 'path.map(k => words[k] ?? k).filter(Boolean).join(" · ").replace(/_/g, " ")', '(words[packet.channel + "." + path.join(".")] || path.filter(k => k !== "stats").join(" · ").replace(/_/g, " "))');
html = once(html, /        if \(packet\.focused!==true\) window\.pgnAtlasRead\?\.\(atlas\);/, '        if (packet.focused!==true) { window.pgnAtlasLast=atlas; window.pgnAtlasRead?.(atlas); }');
html = once(html, 'consecutive: "Consecutive gaps", champions: "Jumping champions"', 'published: "Published gaps", consecutive: "Gap after gap", champions: "Jumping champions"');
// Le volet devient visible avant que sa vue se dessine : sinon le message d'attente ne s'affichait jamais.
{
  const line = '  panel.querySelectorAll(".pane").forEach(section => { section.hidden = section.id !== "native-"+id; });\n';
  html = once(html, line, "");
  html = once(html, '  byId("route-status").textContent = label + ".";\n', '  byId("route-status").textContent = label + ".";\n' + line);
}
html = html.replace("Predicted champion at the height of your tickets (", "Predicted champion at the height of the tickets (").replace('"#ffd36a", "your tickets")', '"#ffd36a", "the tickets")').replace('"#ffd36a", "The height of your tickets"', '"#ffd36a", "The height of the tickets"');
html = html.replace('"Your data: gaps in each bin"', '"Real gaps in each bin"').replace("Each verdict compares your order with", "Each verdict compares this order with");
html = once(html, 'const origin = origins[source] ||', 'const origin = origins[source] || (p.channel === "champions" || p.channel === "lineup" ? "Computed on this computer by an exact sieve." : "") ||');
html = once(html, '(p.channel === "nulls" && source ? " · " + source : "")', '(p.channel === "nulls" && source ? " · " + ({"two-orders": "Numerical and chain order", "matrix-live": "Distribution matrix", "disclosure-span": "Disclosure span", "fingerprint-live": "Recurrence fingerprint", delays: "Disclosure delays"}[source] || source) : "")');
// The notebook belongs to one chain: what was pinned on another chain is never read.
html = once(html, /  try \{ notes = JSON\.parse\(localStorage\.getItem\("pgn-lens-findings"\) \|\| "\[\]"\); \} catch \{ notes = \[\]; \}\r?\n  if \(!Array\.isArray\(notes\)\) notes = \[\];\r?\n  const keep = [^\n]*\n/, [
  '  let chain = "";',
  '  const shelf = () => "pgn-lens-findings:" + chain;',
  '  function load() {',
  '    try { notes = JSON.parse(localStorage.getItem(shelf()) || "[]"); } catch { notes = []; }',
  '    if (!Array.isArray(notes)) notes = [];',
  '  }',
  '  const keep = () => { if (chain) try { localStorage.setItem(shelf(), JSON.stringify(notes)); } catch { /* the notebook still lives in this page */ } };',
  ''].join("\n"));
html = once(html, '    if (packet?.channel === "lineup") {\n', '    if (packet?.channel === "host" && typeof packet.genesis === "string" && /^[0-9a-f]{64}$/.test(packet.genesis)) {\n      chain = packet.genesis;\n      load();\n      if (shown() === "findings-notebook") drawNotes();\n    }\n    if (packet?.channel === "lineup") {\n');
html = require("./expert.cjs")(html);
for (const word of ["27,637", "Volume I", "frozenKeys", "synthetic", "simulated coverage", "Previous test chain", "previous test chain", "route-context", "reportIndex", "@@"])
  if (html.includes(word)) { const i = html.indexOf(word); console.log("RESTE", word, "…", html.slice(i - 80, i + 80).replace(/\n/g, "⏎")); }
// Robert, 22 Dec 2026: really small dots in "Sizes and extremes", and one notation for large numbers everywhere, 1.5e20.
html = once(html, `cy="' + Y(x.g).toFixed(1) + '" r="4" fill="'`, `cy="' + Y(x.g).toFixed(1) + '" r="1.6" fill="'`);
html = once(html, `cy="' + Y(v) + '" r="2.8" fill="' + colors.data + '"><title>Gap '`, `cy="' + Y(v) + '" r="1.6" fill="' + colors.data + '"><title>Gap '`);
html = once(html, `cy="' + Y(v) + '" r="1.7" fill="' + color + '" opacity=".75"`, `cy="' + Y(v) + '" r="1.1" fill="' + color + '" opacity=".75"`);
html = once(html, 'const power = l => "10" + sup(Number.isInteger(l) ? l : l.toFixed(1));', 'const power = l => Number.isInteger(l) ? "1e" + l : Number((10 ** (l - Math.floor(l))).toFixed(1)) + "e" + Math.floor(l);');
html = once(html, /">10' \+\n\s*"<tspan dy=\\"-8\\" font-size=\\"13\\">" \+ fmt\.format\(t\) \+ "<\/tspan><\/text>";/, `">' + (Number.isInteger(t) ? "1e" + t : Number((10 ** (t - Math.floor(t))).toFixed(1)) + "e" + Math.floor(t)) + "</text>";`);
const digit = c => "⁰¹²³⁴⁵⁶⁷⁸⁹".indexOf(c);
html = html.replace(/(?:(\d(?:\.\d+)?) ?[×·] ?)?\b10([⁰¹²³⁴⁵⁶⁷⁸⁹]+)/g, (m, before, up) => (before || "1") + "e" + [...up].map(digit).join(""));
fs.writeFileSync(to, html);
console.log("ecrit", html.length, "octets ; volets neufs :", missing.join(" "));
