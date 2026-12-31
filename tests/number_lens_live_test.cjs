// Exécute les cinq abonnements et rendus JavaScript du document embarqué.
// Aucun navigateur, profil, transport ou document extérieur.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const file = process.argv[2] || path.resolve(__dirname,"../assets/number-lens.html");
assert(fs.statSync(file).size < 7_000_000);
const html = fs.readFileSync(file, "utf8");
const first = html.indexOf("// Anatomy of a gap · live (task NL");
const last = html.indexOf("</script>", html.indexOf("// Provenance · live (task NL",first));
assert(first>0 && last>first);
const scripts = html.slice(html.lastIndexOf("<script>", first)+8, last).split("</script><script>");
assert.equal(scripts.length,5);
// The page writes every number and place with these shared functions, declared before its views.
const shared = html.slice(html.indexOf("window.pgnPlace = "), html.indexOf("const payload = JSON.parse"));
assert(shared.includes("window.pgnNumber = "));
const ids = ["section","records-live","scale-live","ring-live"];
const lower = "150338268368908818019";
const upper = "150338268368908819321";
const error = "Source no longer available";

function read(source) {
    const els = new Map(), sent = [], forwarded = [], exceptions = [];
    function getElementById(id) {
        if (!html.includes('id="' + id + '"')) return null;
        if (!els.has(id)) els.set(id, {id, dataset:{}, value:"", hidden:false, textContent:"", innerHTML:"",
            addEventListener(key, func) { this[key]=func; }, querySelectorAll: () => [], querySelector: () => null,
            children:[], isConnected:true, closest: () => null, classList:{toggle(){},add(){},remove(){},contains:()=>false}});
        return els.get(id);
    }
    const window = {addEventListener(){}, pgnLensRole:source==="chain"?"full_node":"light_miner",
                    chrome:{webview:{postMessage:s=>sent.push(JSON.parse(s))}},
                    pgnLensChannel:p=>{forwarded.push(p);return true;}};
    new Function("window",shared)(window);
    for (const script of scripts) new Function("window","document","console",script)(
        window, {getElementById}, {error:e=>exceptions.push(String(e))});
    for (const [view,show] of [["gap-section-live","Section"],["exact-records-live","RecordsLive"],
                               ["gap-scale-live","ScaleLive"],["residue-ring-live","RingLive"],
                               ["provenance-live","Provenance"]]) {
        assert(html.includes('if (id === "'+view+'") window.pgn'+show+'Show?.()'));
        assert(els.has("native-"+view));
        window["pgn"+show+"Show"]();
    }
    assert.deepEqual(sent,Array.from({length:5},()=>({event:"refresh-extremes"})));
    function push(packet) {
        assert.equal(window.pgnLensChannel(packet),true);
        assert.equal(forwarded.at(-1),packet);
        assert.deepEqual(exceptions,[]);
    }
    function present() {
        push({channel:"merits",source,status:"ready",tickets:1,points:[[1,28.0245]],gaps:[1302],lowers:[lower]});
        push({channel:"residues",source,status:"ready",pairs:42,maps:[{q:7,cells:[[1,2,1,42]]}]});
    }
    function body(key) {return els.get(key+"-body").innerHTML;}
    push({channel:"host",role:window.pgnLensRole});
    present();
    for (const id of ids) {
        assert.equal(els.get(id+"-source").value,source);
        assert(body(id).length>0,id);
    }
    assert(body("section").includes(lower) && body("section").includes(upper));
    assert(body("records-live").includes(lower) && body("records-live").includes(upper));
    assert(body("scale-live").includes("<svg"));
    assert(body("ring-live").includes("42") && body("ring-live").includes("1 → 3"));
    assert(body("prov-live").includes(source==="own"?"read from its own files":"published in the blocks"));
    const previous = ids.map(body);
    push({channel:"extremes",source:source==="chain"?"own":"chain",status:"unavailable",error:"Other source"});
    assert.deepEqual(ids.map(body),previous);
    push({channel:"extremes",source,status:"loading"});
    assert.deepEqual(ids.map(body),previous);
    // Example from LensHost::readChainExtremes/readOwnExtremes. An error
    // terminates this source refresh without a new merits or residues packet.
    push({channel:"extremes",source,status:"unavailable",error});
    assert(body("prov-live").includes(error));
    const stale = ids.filter(id=>body(id).length || !els.get(id+"-banner").textContent.includes(error));
    present();
    assert.deepEqual(ids.map(body),previous);
    return stale;
}
const results = {chain:read("chain"),own:read("own")};
console.log(JSON.stringify(results));
assert.deepEqual(results,{chain:[],own:[]});
