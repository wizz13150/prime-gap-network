import assert from 'node:assert/strict';
import {BlockSeries, rates, tickSize, windowFor, mountTicketGraph} from '../assets/audit3d/ticket_rate_graph.mjs';

// Approved v3.2 formulas, deliberately recomputed from scratch for each block.
function reference(rows) {
    const points=rows.map(([time,count],i)=>({time,count,height:i+1})).sort((a,b)=>a.time-b.time);
    points.forEach((p,i)=>{
        const earlier=points.slice(0,i+1);
        p.rate=earlier.filter(b=>p.time-b.time<3600).reduce((n,b)=>n+b.count,0);
        const window=earlier.filter(b=>p.time-b.time<7200);
        p.average=window.reduce((n,b)=>n+b.rate,0)/window.length;
    });
    return points;
}
const sample=[[1,4],[3601,0],[3600,2],[3601,5],[7201,0],[10801,1200]];
for(const rows of [[],[[1,0]],sample,Array.from({length:400},(_,i)=>[1000+i*13+(i%3)*51,i%7])])
    assert.deepEqual(rates(rows), reference(rows));
assert.equal(rates(sample)[2].rate,2);
assert.equal(rates(sample)[4].average,3.75);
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

// Exercise the actual canvas entry point in a small DOM, including the zero
// case, a true multi-ticket block, a zoom, and a failed subsequent read.
const ticks=[], frames=[];
function element(){
    return {children:[],style:{},setAttribute(name,value){this[name]=value;},
        appendChild(el){this.children.push(el);},click(){this.onclick();},
        get lastElementChild(){return this.children.at(-1);}};
}
const info={textContent:''}, told=[], canvas=element();
const context=new Proxy({fillText(label){ticks.push(label);},measureText:text=>({width:6*text.length})},{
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
    text=>{info.textContent=text;told.push(text);});
function paint(){while(frames.length)frames.shift()();}
graph.receive({action:'show'});
graph.receive({action:'blocks',...chunk,height:2,blocks:[[1700003600,3],[1700000000,0]],done:true});
paint();
assert.ok(graph.visible && ticks.includes('0/h') && ticks.includes('3/h'));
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
assert.match(info.textContent,/Block 2 .*Rate .*2 h average/);
graph.receive({action:'unavailable'});
paint();
assert.match(info.textContent,/unavailable/);
graph.receive({action:'hide'});
assert.equal(graph.visible,false);
// The tab hears each line once, not at every frame.
assert.ok(told.every((text,i)=>!i||text!==told[i-1]));
console.log('PASS ticket graph formulas, units, branch replacement, hover and controls');
