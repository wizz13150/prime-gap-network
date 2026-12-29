// The wheel scrolls the page, a click gives it to a picture or a table, and the folded menu keeps its icons (Alex, 25 Dec 2026).
// node number_lens_wheel_test.cjs <browser> <page> <packets, one call a line> <pictures folder>
const {spawn}=require("node:child_process"),fs=require("node:fs"),os=require("node:os"),path=require("node:path"),{pathToFileURL}=require("node:url");
const [,,browser,page,packets,out]=process.argv,sleep=ms=>new Promise(r=>setTimeout(r,ms));fs.mkdirSync(out,{recursive:true});
(async()=>{const profile=fs.mkdtempSync(path.join(os.tmpdir(),"pgn-mol-")),port=9300+Math.floor(Math.random()*600);
const child=spawn(browser,["--headless=new","--disable-gpu","--no-first-run",`--remote-debugging-port=${port}`,"--remote-allow-origins=*",`--user-data-dir=${profile}`,"--window-size=1300,900","about:blank"],{stdio:"ignore"});
let bad=0;const check=(ok,t)=>{console.log(ok?"ok  ":"RATE",t);if(!ok)bad++};
try{let t;for(let i=0;i<60&&!t;i++){await sleep(250);try{t=(await(await fetch(`http://127.0.0.1:${port}/json`)).json()).find(t=>t.type==="page")}catch{}}
const s=new WebSocket(t.webSocketDebuggerUrl);await new Promise(r=>s.onopen=r);let id=0;const w=new Map(),err=[];
s.onmessage=e=>{const m=JSON.parse(e.data);if(m.method==="Runtime.exceptionThrown")err.push(m.params.exceptionDetails.exception?.description);w.get(m.id)?.(m);w.delete(m.id)};
const send=(method,params={})=>new Promise(r=>{w.set(++id,r);s.send(JSON.stringify({id,method,params}))});
const run=async x=>{const{result:r}=await send("Runtime.evaluate",{expression:x,returnByValue:true,awaitPromise:true});if(r.exceptionDetails)throw Error(JSON.stringify(r.exceptionDetails).slice(0,400));return r.result.value};
const shot=async n=>{const{result:r}=await send("Page.captureScreenshot",{format:"png"});fs.writeFileSync(path.join(out,n+".png"),Buffer.from(r.data,"base64"))};
const mouse=(type,x,y,o={})=>send("Input.dispatchMouseEvent",{type,x,y,...o}),wheel=async(x,y,dy,mod=0)=>{await mouse("mouseWheel",x,y,{deltaX:0,deltaY:dy,modifiers:mod});await sleep(350)},click=async(x,y)=>{await mouse("mousePressed",x,y,{button:"left",clickCount:1});await mouse("mouseReleased",x,y,{button:"left",clickCount:1});await sleep(200)};
await send("Runtime.enable");await send("Page.enable");await send("Page.navigate",{url:pathToFileURL(page).href+"#start"});for(let i=0;i<40;i++){await sleep(400);if(await run(`typeof go==="function"&&document.readyState==="complete"&&!!window.pgnInquiry`))break}await sleep(400);
for(const c of fs.readFileSync(packets,"utf8").split("\n").filter(Boolean))await run(c+";0");
await run(`document.body.append(Object.assign(document.createElement("div"),{style:"height:1200px"}));0`);  // a view that fits the window has nothing to scroll
for(const [view,sel] of [["gap-scale","svg[data-chart]"],["gap-section-live","svg[data-lens]"]]){
 await run(`location.hash="#${view}"`);await sleep(1500);
 const at=await run(`(()=>{const e=[...document.querySelectorAll('.pane:not([hidden]) ${sel}')].find(e=>e.getBoundingClientRect().height>60);if(!e)return null;e.scrollIntoView({block:"start"});const r=e.getBoundingClientRect();return [r.left+r.width/2,r.top+r.height/2,document.documentElement.scrollHeight-innerHeight]})()`);
 if(!at){check(false,view+": pas de graphique "+sel);continue}
 const state=()=>run(`(()=>{const e=document.elementFromPoint(${at[0]},${at[1]})?.closest("svg");return {y:scrollY,held:!!document.querySelector(".has-wheel"),pic:[...document.querySelectorAll('.pane:not([hidden]) ${sel}')].map(e=>e.getAttribute("viewBox")+e.innerHTML.length+e.innerHTML.slice(0,3000)).join("|")}})()`);
 const a=await state();await wheel(at[0],at[1],-120);const b=await state();
 check(b.y<a.y&&b.pic===a.pic,`${view}: molette sur le graphique = la page défile (${a.y} -> ${b.y}), image intacte`);
 await run(`scrollTo(0,${a.y})`);await sleep(100);await click(at[0],at[1]);const c=await state();check(c.held,view+": un clic donne la molette, contour visible");
 await wheel(at[0],at[1],-120);const d=await state();check(d.y===a.y&&d.pic!==c.pic&&d.held,view+": la molette zoome, la page ne bouge pas, le contour reste");await shot("tenu-"+view);
 await send("Input.dispatchKeyEvent",{type:"keyDown",key:"Escape",code:"Escape"});await sleep(100);const e=await state();check(!e.held,view+": Échap rend la molette");
 await wheel(at[0],at[1],-120);const f=await state();check(f.y<a.y&&f.pic===e.pic,view+": la page défile de nouveau");
 await run(`scrollTo(0,${a.y})`);await wheel(at[0],at[1],120,2);const g=await state();check(g.pic!==f.pic&&g.y===a.y,view+": Ctrl + molette zoome sans clic");
}
const tbl=await run(`(async()=>{for(const [k] of routes){go(k);await new Promise(r=>setTimeout(r,120));const e=[...document.querySelectorAll('.pane:not([hidden]) :is(.wb-table,.table-scroll,.viz-scroll)')].find(e=>e.scrollHeight>e.clientHeight+1&&!e.querySelector("svg"));if(e&&document.documentElement.scrollHeight>innerHeight+200){e.scrollIntoView({block:"center"});const r=e.getBoundingClientRect();return [k,r.left+r.width/2,r.top+r.height/2]}}return null})()`);
if(tbl){const st=()=>run(`[scrollY,document.elementFromPoint(${tbl[1]},${tbl[2]}).closest(".wb-table,.table-scroll,.viz-scroll")?.scrollTop]`);const a=await st();await wheel(tbl[1],tbl[2],-100);const b=await st();check(b[0]<a[0],`${tbl[0]}: sur un tableau, la page défile (${a} -> ${b})`);await run(`scrollTo(0,${a[0]})`);await click(tbl[1],tbl[2]);await wheel(tbl[1],tbl[2],100);const c=await st();check(c[1]>0&&c[0]===a[0],`${tbl[0]}: après un clic, le tableau défile (${c})`)}else console.log("--   aucun tableau long dans cet essai");
await run(`location.hash="#merit-series";scrollTo(0,0);0`);await sleep(600);await run(`document.querySelector("[data-rail-fold]").click()`);await sleep(150);
const rail=await run(`(()=>{const b=[...document.querySelectorAll("#lens-rail-list [data-key]")];const r=b.map(e=>e.getBoundingClientRect()),line=r[b.findIndex(e=>e.dataset.key==="line")];return {n:b.length,vis:r.filter(r=>r.width>=30&&r.height>=30).length,x:line.left+10,y:line.top+10,wide:document.querySelector("#lens-rail").offsetWidth}})()`);
check(rail.n>=13&&rail.vis===rail.n&&rail.wide<=48,`menu replié: ${rail.vis} icônes sur ${rail.n}, ${rail.wide} px`);
const fly=()=>run(`document.querySelector("#rail-fly").hidden?"":document.querySelector("#rail-fly").innerText`);
await mouse("mouseMoved",rail.x,rail.y);await sleep(100);check(await fly()==="","menu replié: un passage rapide n'ouvre rien");await sleep(500);const views=await fly();check(views.split("\n").length>2,"menu replié: les vues de la famille au survol : "+views.replace(/\n/g,", "));await shot("menu-replie");
await click(rail.x,rail.y);check(await run(`location.hash!=="#tools"&&location.hash!=="#merit-series"&&scrollY===0`),"menu replié: une icône ouvre une vue de sa famille, en haut");
// A question: no menu and no tab, each step at its top, then an answer (Alex, 25 Dec 2026).
await run(`pgnInquiry.start(1);0`);for(let n=0;n<4;n++){await sleep(700);const q=await run(`({top:scrollY===0,menu:document.querySelector("#lens-rail").offsetWidth,ask:document.querySelector("#inquiry").innerText.length,answer:!!document.querySelector(".ask-answer h2")})`);check(q.top&&!q.menu&&q.ask>60&&q.answer===(n===3),`question, étape ${n+1}: ${JSON.stringify(q)}`);await shot("question-"+(n+1));if(n<3)await run(`document.querySelector("#inquiry .next").click();0`)}
await run(`document.querySelector('#inquiry [data-inquiry="out"]').click();0`);await sleep(300);check(await run(`location.hash==="#start"&&document.querySelector("#inquiry").hidden&&document.querySelector("#lens-rail").offsetWidth>30`),"question quittée: le menu revient");
// The picture first: nothing but the line and its controls above it.
for(const v of ["gap-scale-live","gap-scale","your-gaps","merit-series","residue-maps","gap-lengths","gap-spacing"]){await run(`go("${v}");0`);await sleep(600);const y=await run(`Math.round([...document.querySelectorAll("#native-${v} :is(svg[role=img],svg[data-chart])")].find(e=>e.getBoundingClientRect().height>90)?.getBoundingClientRect().top??9999)`);check(y<150,`${v}: le graphique commence à ${y} px`)}
console.log(err.length?"ERREURS "+err:"aucune erreur de script",bad?"ECHEC "+bad:"PASS")
}finally{child.kill();await sleep(400);try{fs.rmSync(profile,{recursive:true,force:true})}catch{}}process.exit(bad?1:0)})().catch(e=>{console.error(e);process.exit(1)});
