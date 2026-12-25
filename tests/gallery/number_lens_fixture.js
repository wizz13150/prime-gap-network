(() => {
  let seed = 7; const random = () => (seed = seed * 48271 % 2147483647) / 2147483647, rows = [];
  for (let i = 0; i < 1300; i++) rows.push([1 + Math.floor(i / 5), i % 5 ? "near" : "gold", "ab".repeat(32), String(150000000000000000000n + BigInt(Math.floor(random() * 9e14)) * 2n + 1n), 2 * Math.round((22.4 + 4.6 * random() ** 1.7) * 46.45 / 2)]);
  let generation = 0;
  window.testRead = extra => window.pgnLensChannel({channel: "published", source: "chain", status: "ready", generation: ++generation, page: 0, pages: 1, meta: {genesis: "ab".repeat(32), height: 260}, rows: rows.concat(extra)});
  // The histogram of the lengths: \`k\` makes another reading of the same bins.
  window.testLengths = k => window.pgnLensChannel({channel: "lengths", source: "chain", status: "ready", schema: "PGN_NUMBER_LENS_LENGTHS_V1", gaps: 1300, ln_x: 46.46, worlds: 400, counts: {published_gaps: 1300},
    bins: Array.from({length: 34}, (_, i) => { const g = 120 * Math.exp(-i / 9); return {from: 1040 + 6 * i, to: 1046 + 6 * i, observed: Math.round(g * (1 + .3 * Math.sin(i * 2.1 + k)) * (1 + .1 * k)), granville: g, cramer: g * .94, low: g * .8, high: g * 1.2}; }),
    residues: [0, 1, 2, 3, 4, 5].map(r => ({residue: r, observed: r % 2 ? 0 : [.44, 0, .28 + .02 * k, 0, .28 - .02 * k][r], granville: r % 2 ? 0 : .33, cramer: .166})), six: {}, excess: {}});
  window.testMoves = () => document.getAnimations().filter(a => a.playState === "running" && !(a instanceof CSSAnimation) && !(a instanceof CSSTransition)).length;
})()
