// Volets des vues redessinees sur les vraies donnees. La mise en page est la meme pour toutes :
// titre, phrase, aide repliee, barre d'outils, contenu.
const label = (id, text) => `<label for="${id}">${text}</label>`;
const select = (id, text, options, chosen, cls = "") =>
  `${label(id, text)}<select id="${id}"${cls ? ` class="${cls}"` : ""}>${options.map(([v, t]) => `<option value="${v}"${v === chosen ? " selected" : ""}>${t}</option>`).join("")}</select>`;
const source = key => select(key + "-source", "Data", [["chain", "Published on the chain"], ["own", "Your reports"]], "chain", "src-pick");
const numbers = list => list.map(v => [String(v), String(v)]);
const again = '<button type="button" data-ask="refresh-extremes">Refresh</button>';
const reports = '<button type="button" data-ask="refresh-disclosures">Refresh</button>';
const csv = '<button type="button" data-export="published-csv">Export CSV</button>';

const tools = {
  "range-atlas": source("range-atlas") + again,
  "folded-territory": select("fold-by", "Colour", [["merit", "Best merit"], ["gaps", "Published gaps"], ["revealed", "Revealed report"], ["block", "Block of registration"], ["delay", "Blocks until audits settled"]], "merit") +
    select("fold-cols", "Tickets per row", numbers([8, 10, 12, 15, 16, 20, 24, 30, 31, 32, 33, 36]), "32") + reports,
  "disclosure-span-v2": reports,
  "ticket-microscope": source("ticket-microscope") + label("micro-ticket", "Ticket") + '<select id="micro-ticket"></select><button type="button" data-step="-1" aria-label="Previous ticket">←</button><button type="button" data-step="1" aria-label="Next ticket">→</button>' + again,
  "fixture-records": source("fixture-records") + select("history-by", "Record of", [["merit", "Merit"], ["length", "Length"]], "merit") + again,
  "gap-section": source("gap-section") + label("proof-gap", "Gap") + '<select id="proof-gap"></select>' + again,
  "exact-records": source("exact-records") + select("records-kind", "Show", [["all", "All gaps"], ["gold", "Gold gaps"], ["near", "Near misses"]], "all") + label("records-find", "Find") + '<input id="records-find" type="search" placeholder="Prime, gap or ticket" autocomplete="off">' + '<span class="rec-pair">' + label("records-merit", "Merit from") + '<input id="records-merit" type="number" min="0" step="any" placeholder="any" style="width:6.5rem">' + '</span>' + '<span class="rec-pair">' + label("records-block-a", "Block from") + '<input id="records-block-a" type="number" min="0" step="any" placeholder="any" style="width:6.5rem">' + label("records-block-b", "to") + '<input id="records-block-b" type="number" min="0" step="any" placeholder="any" style="width:6.5rem">' + '</span>' + '<span class="rec-pair">' + label("records-ticket-a", "Ticket from") + '<input id="records-ticket-a" type="number" min="0" step="any" placeholder="any" style="width:6.5rem">' + label("records-ticket-b", "to") + '<input id="records-ticket-b" type="number" min="0" step="any" placeholder="any" style="width:6.5rem">' + '</span>' + csv + '<button type="button" data-export="published-json">Export JSON</button>' + again,
  "gap-scale": source("gap-scale") + select("scale-axis", "Gap axis", [["log", "Logarithmic"], ["linear", "Linear"]], "log") + select("scale-at", "Table at", [["0", "The primes of the chain"], ["10", "10¹⁰"], ["15", "10¹⁵"], ["25", "10²⁵"], ["30", "10³⁰"]], "30") + again,
  "close-pairs": source("close-pairs") + label("pairs-min", "Gaps of at least") + '<input id="pairs-min" type="number" min="0" step="any" placeholder="any length" style="width:7.5rem">' + select("pairs-order", "Show", [["close", "The closest first"], ["far", "The furthest apart first"]], "close") + again,
  "first-known": select("first-mode", "Show", [["prefix", "Exhaustive sieve to 2,000,000"], ["chain", "Gaps found by miners"]], "prefix") + source("first-known") + '<button type="button" data-export="firsts-csv">Export the sieve CSV</button>' + again,
  "fold": source("fold") + select("lag-series", "Series", [["merit", "Best merit"], ["count", "Number of gaps"], ["delay", "Blocks until audits settled"], ["registered", "Block of registration"]], "merit") + select("lag-k", "Lag", numbers(Array.from({length: 23}, (_, i) => i + 2)), "8") + again,
  "gap-heatmap": source("gap-heatmap") + select("heat-cols", "Stretches", numbers([6, 8, 10, 12, 16]), "8") + again,
  "pattern-lab": source("pattern-lab") + select("pattern-bins", "Stretches", numbers([8, 12, 16, 24, 32]), "16") + again,
  "two-orders-v2": reports,
  "cap": '<button type="button" data-ask="refresh-declared">Refresh</button>',
  "merit-tail": source("merit-tail") + again,
  "cap-v2": source("cap-v2") + again,
  "delays-v2": reports,
  "residue-flows": source("residue-flows") + select("flow-q", "Modulus", numbers([6, 8, 10, 12, 30]), "12") + again,
  "residue-ring": source("residue-ring") + select("wheel-q", "Modulus", numbers([6, 10, 12, 30, 42, 60, 210]), "30") + select("wheel-side", "Residue of", [["start", "The first prime"], ["end", "The next prime"]], "start") + again,
  "field-test": source("field-test") + again,
  "method": source("method") + again,
  "production": reports,
  "provenance": csv + again,
  "data-access": "",
};

const card = (title, body) => `<section class="aside"><h3>${title}</h3>${body}</section>`;
const buttons = list => `<div class="tools">${list.map(([k, t]) => `<button type="button" data-export="${k}">${t}</button>`).join("")}</div>`;
const link = (url, text) => `<a target="_blank" rel="noopener noreferrer" href="${url}">${text}</a>`;

// Cartes d'export : seulement des donnees que Horizon a lues ou calculees.
const exportsBody = `<div class="export-grid">` +
  card("Published gaps", `<p id="card-gaps">Reading the blocks of the chain…</p>` + buttons([["published-csv", "Gaps CSV"], ["published-json", "Gaps JSON"]])) +
  card("Revealed reports", `<p id="live-source-card">Reading the chain…</p>` + buttons([["disclosures-csv", "Reports CSV"], ["disclosures-json", "Reports JSON"]])) +
  card("Your gaps", `<p id="card-own">Reading your reports…</p>` + buttons([["own-gaps-csv", "Your gaps CSV"]])) +
  card("Exact sieve", `<p>The first prime of each gap length, proved by a sieve of every integer to 2,000,000.</p>` + buttons([["firsts-csv", "First occurrences CSV"]])) +
  card("Findings", `<p>The verdicts you pinned in the Surprise board.</p><p><a class="action" href="#findings-notebook">Open the notebook</a></p>`) +
  card("Corpus of revealed reports", `<p id="corpus-card">A full node can build it from its own chain. Nothing is downloaded.</p><div class="tools" id="corpus-tools" hidden><button type="button" id="corpus-build" hidden>Build from my chain</button><button type="button" id="corpus-cancel" hidden>Cancel</button><button type="button" id="corpus-folder" hidden>Open folder</button><button type="button" id="corpus-delete" hidden>Delete</button></div><p class="meta" id="corpus-meta" hidden></p>`) +
  `</div><section class="plate references"><h3>References</h3><p>` + [
    ["https://doi.org/10.4064/aa-2-1-23-46", "Cramér 1936, random primes"], ["https://arxiv.org/abs/1908.08613", "Banks, Ford and Tao, large prime gaps and probabilistic models"],
    ["https://arxiv.org/html/2002.02115", "Kourbatov and Wolf, first occurrences of gaps"], ["https://cs.uwaterloo.ca/journals/JIS/VOL16/Kourbatov/kourbatov3.html", "Kourbatov 2013, maximal gaps between prime k-tuples"],
    ["https://arxiv.org/abs/1401.6959", "Kourbatov 2014, Gumbel limit in Cramér's model"], ["https://arxiv.org/abs/1506.03042", "Kourbatov, bounds implied by Firoozbakht's conjecture"],
    ["https://www.mdpi.com/2227-7390/7/8/691", "Visser, conjectures of Firoozbakht, Nicholson and Farhadian"], ["https://primegap-list-project.github.io/drtrnicely-format-legacy/", "Prime Gap List, records and definitions"],
    ["https://primegap-list-project.github.io/fully-analyzed/", "Prime Gap List, ranges searched exhaustively"], ["https://doi.org/10.1111/j.2517-6161.1995.tb02031.x", "Benjamini and Hochberg 1995, many tests at once"],
  ].map(([u, t]) => link(u, t)).join(" · ") + `</p></section>`;

const start = `<div class="start-steps">
<div class="plate start-step"><h3>The best gap so far</h3><div id="start-gap"></div><a class="action" href="#gap-section-live">Look inside it</a></div>
<div class="plate start-step"><h3>Your gaps</h3><div id="start-own"></div><a class="action" href="#your-gaps">Your gaps at a glance</a></div>
<div class="plate start-step"><h3>Is it surprising?</h3><div id="start-tests"></div><a class="action" href="#field-test">The six checks</a></div>
</div>
<div class="plate start-lessons"><h3>Learn by doing</h3><p>Short guided lessons on the real data of this chain: you zoom, click and read, and the page checks your answers against the published gaps.</p><button type="button" class="action" data-open-lessons>Open the lessons</button></div>
<h3>Eight questions</h3>
<div class="start-questions" id="start-questions"></div>`;

module.exports = {tools, exportsBody, start};
