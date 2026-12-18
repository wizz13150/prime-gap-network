# Number Lens page: sources

`assets/number-lens.html` is generated. Run `tools/number-lens-page/regenerer.sh` (Node only) after changing a source here.

- `refaire.cjs`: builds the page from the Beta 130 page (git history) and the files below.
- `textes.cjs`, `volets.cjs`, `expert.cjs`: titles, texts for mathematicians, panes.
- `vues.js`: the views drawn from the published gaps, and the common chart (axes, zoom, range bar, exact value, detail, chance model).
- `interaction.js`: the layer shared by every view (value on hover, zoom of pictures, kept settings, selected mark).
- `lessons.js`: the guided lessons. Every expected answer is computed from the gaps of the chain.
- `explore.cjs`: per-view additions to the scripts of the Beta 130 page (barcode, recurrence plot).
- `style.css`, `arrange.js`: look and order of the blocks of every view.

The page tests are `tests/number_lens_tab_test.cjs` (56 views) and the other `number_lens_*` tests.
