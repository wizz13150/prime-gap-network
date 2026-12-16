// R22. Stop the actual boot scripts at the parser boundaries that used to
// expose the standalone chrome. Only DOM state and CSS are observed, no network.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const html = fs.readFileSync(process.argv[2], 'utf8');
const head = html.slice(0, html.indexOf('</head>'));
const first = html.indexOf('<main class="shell">');
const payload = html.indexOf('{"groups":');
const end = html.indexOf('</script>', payload);
const body = html.slice(first, payload);
const lines = html.slice(end).split('\n');
const routes = lines.findIndex(line => line.startsWith('const routes = new Map('));
const rail = lines.findIndex(line => line.includes('const shell = document.querySelector("main.shell"), list = byId("lens-rail-list")'));
const done = lines.findIndex(line => line.includes('shell.classList.add("railed")'));
assert(first>0 && payload>first && routes>0 && done>rail && rail>routes);
const init = lines.slice(0, routes+1).join('\n').replace(/^.*?<script>/, '');
const nav = lines.find(line=>line.startsWith('const esc = '))+';'+lines.slice(rail-1,done+1).join('\n') + '\n})();';
const scripts = [...head.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m=>m[1]);
const css = [...head.matchAll(/<style>([\s\S]*?)<\/style>/g)].map(m=>m[1]).join('\n');
function rule(selector, property, value) {
    return [...css.replace(/\/\*[\s\S]*?\*\//g,'').matchAll(/([^{}]+)\{([^{}]+)\}/g)].some(
        ([,sel,decl]) => sel.split(',').map(s=>s.trim()).includes(selector)
            && decl.split(';').some(s=>s.trim().replace(/\s/g,'')===property+':'+value));
}
assert(body.includes('<header class="mast">') && body.includes('<nav class="subnav"'));
function sequence(hosted, omitBoot) {
    const node = () => {
        const classes = new Set();
        return {classList:{add:name=>classes.add(name), remove:name=>classes.delete(name),
            contains:name=>classes.has(name)},innerHTML:''};
    };
    const root=node(), shell=node(), page=node(), listeners=[];
    const elements={};
    for (const [,id] of body.matchAll(/\bid="([^"]+)"/g))elements[id]=node();
    const document = {documentElement:root, body:page, readyState:'loading',
        addEventListener(event,fn){if(event==='DOMContentLoaded')listeners.push(fn);},
        querySelector:s=>s==='main.shell'?shell:null, getElementById:id=>elements[id] || null};
    const window = hosted ? {chrome:{webview:{postMessage(){},addEventListener(){}}}} : {};
    const frames = {};
    function capture(key) {
        const hidden=root.classList.contains('pgn-boot')&&rule('.pgn-boot main.shell','visibility','hidden');
        const host=page.classList.contains('hosted'), railed=shell.classList.contains('railed');
        frames[key]={hidden, title:!hidden&&!(host&&rule('.hosted .mast','display','none')),
            topTabs:!hidden&&!(railed&&rule('.shell.railed>nav.subnav','display','none')),
            legacyTabs:!hidden&&!(railed&&rule('.shell.railed #view-tabs','display','none')),
            rail:!hidden&&railed&&elements['lens-rail-list'].innerHTML.includes('data-key="start"')};
    }
    if (!omitBoot)for (const script of scripts)new Function('window','document',script)(window,document);
    capture('firstMarkup');
    // Keep the entire data script outstanding until after this second observation.
    capture('waiting');
    elements['lens-data']={textContent:html.slice(payload,end)};
    new Function('document','window','history','location','capture',
        init+'\ncapture("hostReady");\n'+nav)(document,window,{}, {hash:''},capture);
    capture('railReady');
    document.readyState='interactive';
    for (const listener of listeners)listener();
    capture('parsed');
    return frames;
}
console.log(JSON.stringify({embedded:sequence(true,false), standalone:sequence(false,false), prior:sequence(true,true)}));
