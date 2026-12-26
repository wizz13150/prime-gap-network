#pragma once

namespace pgn::ui {

// The help bubble of every local page (Home, News, miner, Number Lens), injected once by its host. A page only writes
// title="…" or <title>, as usual: this takes the words while the pointer is there, so the white bubble of the system
// never comes, and gives them back afterwards. Same look as QToolTip in render/horizon_native_frame.h.
inline constexpr char PageBubble[] = R"JS(
(() => {
    let over = null, taken = [], box = null, wait = 0, x = 0, y = 0, watch = null;
    const vector = e => e instanceof SVGElement ? [...e.children].find(c => c.localName === 'title') : null;
    const words = e => (e.getAttribute('title') ?? vector(e)?.textContent ?? '').trim();
    const take = e => {
        const mark = vector(e);
        if (e.hasAttribute('title')) { taken.push([e, null, e.getAttribute('title')]); e.removeAttribute('title'); }
        if (mark?.textContent) { taken.push([e, mark, mark.textContent]); mark.textContent = ''; }
    };
    const leave = () => {
        clearTimeout(wait); watch?.disconnect(); watch = null;
        for (const [e, mark, text] of taken) {
            if (mark) { if (!mark.textContent) mark.textContent = text; }
            else if (!e.hasAttribute('title')) e.setAttribute('title', text);
        }
        taken = []; over = null; box?.remove(); box = null;
    };
    const place = () => {
        const w = box.offsetWidth, h = box.offsetHeight, below = y + 20;
        box.style.left = Math.max(6, Math.min(x + 12, innerWidth - w - 6)) + 'px';
        box.style.top = (below + h + 6 <= innerHeight ? below : Math.max(6, y - h - 10)) + 'px';
    };
    const show = text => {
        if (!over?.isConnected) return leave();
        if (!box) {
            box = document.createElement('div');
            box.setAttribute('role', 'tooltip');
            box.style.cssText = "all:initial;display:block;position:fixed;margin:0;inset:auto;box-sizing:border-box;max-width:min(420px,calc(100vw - 12px));z-index:2147483647;pointer-events:none;" +
                "background:#061b22;color:#e8fffb;border:1px solid #256573;padding:5px 9px;font:14px/1.35 'Segoe UI',sans-serif;white-space:pre-line;overflow-wrap:anywhere;opacity:0;transition:opacity .12s";
            (over.closest('dialog[open]') || document.body).append(box);
            if (box.showPopover) { box.popover = 'manual'; box.showPopover(); }
            requestAnimationFrame(() => { if (box) box.style.opacity = 1; });
        }
        box.textContent = text;
        place();
    };
    document.addEventListener('pointerover', event => {
        if (event.pointerType === 'touch') return;
        x = event.clientX; y = event.clientY;
        let e = event.target;
        if (over?.isConnected && over.contains(e)) {
            let inner = e;
            while (inner !== over && !words(inner)) inner = inner.parentElement;
            if (inner === over) return;
        }
        leave();
        while (e && !words(e)) e = e.parentElement;
        if (!e) return;
        over = e;
        const text = words(e);
        for (let up = e; up; up = up.parentElement) take(up);
        // The page may change the words while they are read.
        watch = new MutationObserver(() => {
            if (!over?.hasAttribute('title')) return;
            const next = over.getAttribute('title');
            taken = taken.filter(([e]) => e !== over); take(over); watch.takeRecords();
            if (!next.trim()) leave(); else if (box) show(next);
        });
        watch.observe(e, {attributes: true, attributeFilter: ['title']});
        wait = setTimeout(show, 500, text);
    }, true);
    document.addEventListener('pointermove', event => { if (!box) { x = event.clientX; y = event.clientY; } if (over && !over.isConnected) leave(); }, true);
    document.documentElement.addEventListener('pointerleave', leave);
    for (const name of ['pointerdown', 'wheel', 'keydown', 'scroll']) document.addEventListener(name, () => { clearTimeout(wait); box?.remove(); box = null; }, {capture: true, passive: true});
    addEventListener('blur', leave);
})();
)JS";

}
