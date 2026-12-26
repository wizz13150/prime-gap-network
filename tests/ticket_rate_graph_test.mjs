import assert from 'node:assert/strict';
import {BlockSeries, rates, tickSize, windowFor, workAt, workPoints, mountTicketGraph} from '../assets/audit3d/ticket_rate_graph.mjs';

// The formulas, deliberately recomputed from scratch for each block.
function reference(rows) {
    const points=rows.map(([time,count],i)=>({time,count,height:i+1})).sort((a,b)=>a.time-b.time);
    points.forEach((p,i)=>{
        const earlier=points.slice(0,i+1);
        p.rate=earlier.filter(b=>p.time-b.time<3600).reduce((n,b)=>n+b.count,0);
        // From the last block at least four hours older, or the first of the chain.
        const from=Math.max(0,earlier.findLastIndex(b=>p.time-b.time>=14400));
        p.average=earlier.slice(from+1).reduce((n,b)=>n+b.count,0)*3600/Math.max(3600,p.time-earlier[from].time);
    });
    return points;
}
const sample=[[1,4],[3601,0],[3600,2],[3601,5],[7201,0],[10801,1200]];
for(const rows of [[],[[1,0]],sample,Array.from({length:400},(_,i)=>[1000+i*13+(i%3)*51,i%7])])
    assert.deepEqual(rates(rows), reference(rows));
assert.equal(rates(sample)[2].rate,2);
assert.equal(rates(sample)[4].average,3.5);
// Steady work gives a steady line, however the blocks come: twenty tickets an hour, blocks one after the other or far apart.
{let time=0;const steady=Array.from({length:300},(_,i)=>{const wait=180*(1+i%7);time+=wait;return [time,wait/180];});
 for(const p of rates(steady).slice(60))assert(Math.abs(p.average-20)<1e-9);}
assert.equal(tickSize(1200,3),500);
assert.equal(tickSize(0,4),1);
assert.deepEqual(windowFor(-800,100,10,1100),[10,110]);
assert.deepEqual(windowFor(1050,100,10,1100),[1000,1100]);

const data=new BlockSeries();
const chunk={tip:'A',height:3,extend:false,offset:0,blocks:[[3,3],[2,2]],done:false};
assert.equal(data.append(chunk),false);
assert.deepEqual(data.points,[]);
assert.throws(()=>data.append({...chunk,offset:1,blocks:[[1,1]],done:true}));
assert.equal(data.append({...chunk,offset:2,blocks:[[1,1]],done:true}),true);
data.append({...chunk,tip:'B',height:4,extend:true,blocks:[[4,0]],done:true});
assert.deepEqual(data.blocks,[[1,1],[2,2],[3,3],[4,0]]);
data.append({...chunk,tip:'C',height:1,blocks:[[7,9]],done:true});
assert.deepEqual(data.blocks,[[7,9]]);
// One message as long as five years of blocks: no limit of the browser on the number of arguments is met.
const years=Array.from({length:300000},(_,i)=>[1000+(300000-i)*600,i%5]);
assert.equal(data.append({tip:'D',height:years.length,extend:false,offset:0,blocks:years,done:true}),true);
assert.equal(data.points.length,years.length);

// Exercise the actual canvas entry point in a small DOM, including the zero
// case, a true multi-ticket block, a zoom, and a failed subsequent read.
const ticks=[], frames=[], dots=[];
function element(){
    return {children:[],style:{},setAttribute(name,value){this[name]=value;},
        appendChild(el){this.children.push(el);},click(){this.onclick();},
        get lastElementChild(){return this.children.at(-1);}};
}
const info={textContent:''}, told=[], canvas=element();
const context=new Proxy({fillText(label){ticks.push(label);},measureText:text=>({width:6*text.length}),
    arc(x,y,r){assert.ok(Number.isFinite(x)&&Number.isFinite(y));dots.push({x,r,fill:this.fillStyle});}},{
    get(target,key){return target[key]??((...args)=>{for(const n of args)assert.ok(Number.isFinite(n));});}
});
Object.assign(canvas,{clientWidth:960,clientHeight:100,getContext:()=>context});
const host={...element(),querySelector:()=>canvas,querySelectorAll:()=>[]};
globalThis.document={body:element(),createElement:tag=>tag==='section'?host:element()};
globalThis.window={devicePixelRatio:1};
globalThis.ResizeObserver=class{observe(){}};
globalThis.requestAnimationFrame=cb=>frames.push(cb);
let winnerRequest;
const chosen=[];
const graph=mountTicketGraph((height,tip)=>{winnerRequest=[height,tip];},period=>chosen.push(period),
    (text,ink)=>{info.textContent=text;info.ink=ink;told.push(text);});
function paint(){while(frames.length)frames.shift()();}
graph.receive({action:'show'});
graph.receive({action:'blocks',...chunk,height:2,blocks:[[1700003600,3],[1700000000,0]],done:true});
paint();
assert.ok(graph.visible && ticks.includes('0/h') && ticks.includes('2/h'),'the scale follows the curves drawn, in whole tickets');
canvas.onpointermove({offsetX:925,offsetY:80});
paint();
assert.match(info.textContent,/Block 2 .*UTC.*Tickets settled 3/);
await new Promise(resolve=>setTimeout(resolve,350));
assert.deepEqual(winnerRequest,[2,'A']);
graph.receive({action:'winner',tip:'B',height:2,label:'Other fork'});
paint();
assert.doesNotMatch(info.textContent,/Other fork/);
graph.receive({action:'winner',tip:'A',height:2,label:'Miner One'});
paint();
assert.match(info.textContent,/Winner Miner One/);
// The period and time-zone buttons are the tab's (Qt): a zoom unlights them, a double-click lights All.
canvas.onwheel({offsetX:800,deltaY:-200,preventDefault(){}});
canvas.onwheel({offsetX:800,deltaY:-200,preventDefault(){}});
canvas.ondblclick();
assert.deepEqual(chosen,[null,0]);
graph.receive({action:'zone',local:true});
graph.receive({action:'period',seconds:3600});
canvas.onpointermove({offsetX:925,offsetY:80});
paint();
assert.match(info.textContent,/Block 2 .*local/);
// Alex 20 Dec 2026: off the chart, the newest point stays shown instead of nothing.
canvas.onpointerleave();paint();
assert.match(info.textContent,/Block 2 .*Settled, 4 h average/);assert.doesNotMatch(info.textContent,/Computed/);
// Alex 22 Dec 2026: a block whose Gold beat the best merit of the chain wears the colour of that merit in the
// ranking, over the gold blocks and whatever its neighbours; the line names the merit when the pointer is on it.
{
    const blocks=Array.from({length:600},(_,i)=>[1700000000+i*60,1]).reverse();
    graph.receive({action:'blocks',tip:'R',height:600,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});
    const drawn=()=>{dots.length=0;canvas.onpointerleave();paint();return dots.filter(d=>d.r===2.6||d.r===3.2);};
    assert.ok(drawn().every(d=>d.fill==='#ffd700'),'without records every block is gold');
    graph.receive({action:'records',records:[[300,'35.86, gap 1666','#ff6474'],[301,'36.10','#ff9aa5'],[2,'31.00','red'],['x','1','#ffffff']]});
    const all=drawn(), gold=all.filter(d=>d.r===2.6), record=all.filter(d=>d.r===3.2);
    assert.ok(gold.length<600&&gold.every(d=>d.fill==='#ffd700'),'the ordinary blocks stay gold, three pixels apart');
    assert.deepEqual(record.map(d=>d.fill),['#ff6474','#ff9aa5'],'each record is drawn, neighbours included, a colour that is not one is refused');
    assert.ok(all.indexOf(record[0])>all.indexOf(gold.at(-1)),'the records are drawn over the gold blocks');
    assert.ok(record[1].x-record[0].x<3,'two records closer than three pixels are both drawn');
    assert.match(info.textContent,/^Block 600 /);assert.doesNotMatch(info.textContent,/Best merit/);assert.ok(!info.ink);
    canvas.onpointermove({offsetX:Math.round(record[0].x),offsetY:80});paint();
    assert.match(info.textContent,/^Block 300 .*Winner .* · Best merit 35\.86, gap 1666$/);assert.equal(info.ink,'#ff6474');
    canvas.onpointermove({offsetX:Math.round(record[0].x),offsetY:30});paint();
    assert.match(info.textContent,/^Block 300 .*4 h average .* · Best merit 35\.86, gap 1666$/);
    graph.receive({action:'records',records:[]});
    assert.ok(drawn().every(d=>d.fill==='#ffd700'),'a list without records gives the gold back');
}
// Alex 25 Dec 2026: the green curve is what the cards compute. Steady cards give a level line however the blocks fall, a
// hole in the readings is never bridged, and the line under the band says the reading of that moment.
{
    assert.deepEqual(workPoints([[600,2],[0,1],['x',1],[300,null],[900,-1],[1200,NaN]]),[{time:0,rate:1},{time:300,rate:null},{time:600,rate:2}]);
    assert.deepEqual(workPoints(undefined),[]);
    const read=workPoints([[0,40],[300,41],[600,null],[5000,42]]);
    assert.equal(workAt(read,140),40);assert.equal(workAt(read,160),41);assert.equal(workAt(read,890),null,'where nothing was read, nothing is said');
    assert.equal(workAt(read,2000),null,'nothing is said far from a reading');assert.equal(workAt([],5),null);
    const from=1700000000, lines=[], own=context.lineTo, started=context.moveTo;
    // Fifty-five minutes without a block, then thirty-four tickets at once.
    const blocks=[[from,5],[from+600,6],[from+3900,3],[from+4200,34],[from+7200,20]].reverse();
    graph.receive({action:'blocks',tip:'W',height:5,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});
    const green=()=>{lines.length=0;context.moveTo=(x,y)=>lines.push(['M',context.strokeStyle,x,y]);context.lineTo=(x,y)=>lines.push(['L',context.strokeStyle,x,y]);
        canvas.onpointerleave();paint();context.lineTo=own;context.moveTo=started;return lines.filter(l=>l[1]==='#5fd3a8');};
    // Each piece begins with a line of no length: its round cap draws a reading left alone between two holes.
    const drawn=l=>l.filter((one,i)=>!(one[0]==='L'&&l[i-1]?.[0]==='M'&&one[2]===l[i-1][2]&&one[3]===l[i-1][3]));
    assert.equal(green().length,0,'no reading, no green curve');
    const rows=Array.from({length:25},(_,i)=>[from+i*300,40]);
    graph.receive({action:'work',points:rows});
    const level=drawn(green());
    assert.equal(level.length,25);assert.equal(new Set(level.map(l=>l[3])).size,1,'steady cards draw a level line');
    assert.match(info.textContent,/^Block 5 .* · Computed 40\.0 tickets\/h · Settled, 4 h average /);
    rows[10]=[rows[10][0],null];graph.receive({action:'work',points:rows});
    assert.equal(green().filter(l=>l[0]==='M').length,2,'a hole in the readings is not bridged');
    rows[12]=[rows[12][0],null];graph.receive({action:'work',points:rows});
    const alone=green().filter(l=>l[0]==='M').length;assert.equal(alone,3);assert.equal(green().filter(l=>l[0]==='L').length,23,'a reading alone is drawn as a dot');
    graph.receive({action:'work',points:[]});
    assert.equal(green().length,0);
}
// Alex 24 Dec 2026 (25A): a new block slides the time one step, its piece of curve is drawn, then its dot opens. The line
// names it at the first image; the last image is the one a plain painting gives; at rest nothing is asked for.
{
    let now=1e6;
    const clock=performance.now;
    performance.now=()=>now;
    const step=()=>{const next=frames.splice(0);dots.length=0;next.forEach(f=>f());return [...dots];};
    const blocks=Array.from({length:30},(_,i)=>[1700000000+i*600,2]).reverse();
    graph.receive({action:'blocks',tip:'N',height:30,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});
    canvas.onpointerleave();step();
    assert.equal(frames.length,0,'the first reading moves nothing');
    const add=(height,time)=>graph.receive({action:'blocks',tip:'N'+height,height,extend:true,offset:0,blocks:[[time,3]],done:true});
    add(31,1700000000+30*600);
    const first=step();
    assert.match(info.textContent,/^Block 31 /,'the new block is named at once');
    assert.equal(first.filter(d=>d.r===2.6).length,30,'the dot of the new block is not open yet');
    now+=10;assert.equal(step().length,0,'no more than thirty images a second');
    now+=400;const middle=step();
    assert.ok(middle.length&&middle.filter(d=>d.r===2.6).every((d,i)=>d.x<first.filter(d=>d.r===2.6)[i].x+1e-9),'the points slide to the left');
    now+=550;assert.ok(step().some(d=>d.fill==='#ffd700'&&d.r>0&&d.r<2.6),'the dot of the block opens');
    now+=900;const last=step();
    assert.equal(frames.length,0,'the movement ends');
    canvas.onpointerleave();
    assert.deepEqual(step(),last,'the last image is the plain one');
    window.matchMedia=()=>({matches:true});
    add(32,1700000000+31*600);const calm=step();
    assert.equal(frames.length,0,'nothing moves when Windows asks for less animation');
    assert.equal(calm.filter(d=>d.r===2.6).length,32);
    delete window.matchMedia;
    graph.receive({action:'hide'});
    add(33,1700000000+32*600);
    assert.equal(frames.length,0,'a hidden graph paints nothing');
    graph.receive({action:'show'});graph.receive({action:'cached'});step();
    assert.equal(frames.length,0,'coming back to the graph moves nothing');
    performance.now=clock;
}
// Alex 25 Dec 2026: "le graphe qui clignote", on a fast screen. The chart is never wiped without being drawn at once, and it
// is drawn as often on a screen of 60 images a second as on one of 240.
for(const hertz of [60,100,144,240]){
    let now=5e6,wipes=0;
    const clock=performance.now,wipe=context.clearRect;
    performance.now=()=>now;
    context.clearRect=(...area)=>{wipes++;dots.length=0;return wipe?.apply(context,area);};
    const blocks=Array.from({length:30},(_,i)=>[1700000000+i*600,2]).reverse(),name='H'+hertz;
    graph.receive({action:'blocks',tip:name,height:30,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});
    canvas.onpointerleave();frames.splice(0).forEach(f=>f());
    graph.receive({action:'blocks',tip:name+'+',height:31,extend:true,offset:0,blocks:[[1700000000+30*600,3]],done:true});
    wipes=0;let images=0,empty=0;
    for(;frames.length&&images<2000;images++){
        const before=wipes;frames.splice(0).forEach(f=>f());
        if(wipes>before&&!dots.length)empty++;
        now+=1000/hertz;
    }
    assert.ok(images>=1.5*hertz,'the movement lasts the same time on every screen');
    assert.equal(empty,0,hertz+' Hz: an image of the chart is empty');
    assert.ok(wipes>20&&wipes<=1.7*34,hertz+' Hz: the chart is drawn '+wipes+' times');
    console.log(hertz+' Hz:',images,'images of the screen,',wipes,'drawings, none empty');
    performance.now=clock;context.clearRect=wipe;
}
// The legend's switches (Alex, 26 Dec 2026): what is off is neither drawn, nor read, nor counted by the scale.
{
    const blocks=Array.from({length:12},(_,i)=>[1700000000+i*600,2]).reverse();
    graph.receive({action:'blocks',tip:'curves',height:12,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});canvas.onpointerleave();
    const see=hidden=>{graph.receive({action:'curves',hidden});dots.length=0;frames.splice(0).forEach(f=>f());return dots.filter(d=>d.fill==='#ffd700').length;};
    assert.ok(see([])>0);assert.match(info.textContent,/Settled, 4 h average/);
    assert.equal(see(['blocks']),0,'hidden blocks are drawn');
    see(['average']);assert.doesNotMatch(info.textContent,/Settled/,'a hidden curve is still read');
    assert.ok(see([])>0);assert.match(info.textContent,/Settled, 4 h average/);
}
graph.receive({action:'unavailable'});
paint();
assert.match(info.textContent,/unavailable/);
graph.receive({action:'hide'});
assert.equal(graph.visible,false);
// The tab hears each line once, not at every frame.
assert.ok(told.every((text,i)=>!i||text!==told[i-1]));
console.log('PASS ticket graph formulas, units, branch replacement, hover, controls and best-merit blocks');
