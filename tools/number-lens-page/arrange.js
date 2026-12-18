// Un seul agencement pour toutes les vues : titre, phrase, lecture, commandes, verdict, tuiles, graphiques, notes.
(() => {
  const arrange = pane => {
    // Le verdict passe avant ses tuiles.
    for (const tiles of pane.querySelectorAll(".tokens")) {
      const next = tiles.nextElementSibling;
      if (next?.matches("p.live, p.truth")) next.after(tiles);
    }
    // Une figure unique : ses tuiles sortent du cadre et se placent au-dessus, comme partout ailleurs.
    const plates = [...pane.querySelectorAll(".plate")], first = plates[0];
    if (!first?.querySelector(".viz-scroll") || plates.some((p, i) => i && p.querySelector(".tokens"))) return;
    if ([...pane.querySelectorAll(".tokens")].some(t => !t.closest(".plate"))) return;
    for (let tiles = first.querySelector(":scope > h3 + .tokens"); tiles;) {
      const after = tiles.nextElementSibling;
      first.before(tiles);
      tiles = after?.matches(".tokens") ? after : null;
    }
  };
  for (const pane of document.querySelectorAll('[id^="native-"].pane')) {
    new MutationObserver(() => arrange(pane)).observe(pane, {childList: true, subtree: true});
    arrange(pane);
  }
})();
