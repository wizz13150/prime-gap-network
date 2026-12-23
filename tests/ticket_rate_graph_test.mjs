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
// Alex 22 Dec 2026: a block whose Gold beat the best merit of the chain wears the colour of that merit in the
// ranking, over the gold blocks and whatever its neighbours; the line names the merit when the pointer is on it.
{
    const blocks=Array.from({length:600},(_,i)=>[1700000000+i*60,1]).reverse();
    graph.receive({action:'blocks',tip:'R',height:600,extend:false,offset:0,blocks,done:true});
    graph.receive({action:'period',seconds:0});
    const drawn=()=>{dots.length=0;canvas.onpointerleave();paint();return dots.filter(d=>d.r===2.6||d.r===3.2);};
    assert.ok(drawn().every(d=>d.fill==='#ffd700'),'without records every block is gold');
    graph.receive({action:'records',records:[[300,'35.86','#ff6474'],[301,'36.10','#ff9aa5'],[2,'31.00','red'],['x','1','#ffffff']]});
    const all=drawn(), gold=all.filter(d=>d.r===2.6), record=all.filter(d=>d.r===3.2);
    assert.ok(gold.length<600&&gold.every(d=>d.fill==='#ffd700'),'the ordinary blocks stay gold, three pixels apart');
    assert.deepEqual(record.map(d=>d.fill),['#ff6474','#ff9aa5'],'each record is drawn, neighbours included, a colour that is not one is refused');
    assert.ok(all.indexOf(record[0])>all.indexOf(gold.at(-1)),'the records are drawn over the gold blocks');
    assert.ok(record[1].x-record[0].x<3,'two records closer than three pixels are both drawn');
    assert.match(info.textContent,/^Block 600 /);assert.doesNotMatch(info.textContent,/Best merit/);assert.ok(!info.ink);
    canvas.onpointermove({offsetX:Math.round(record[0].x),offsetY:80});paint();
    assert.match(info.textContent,/^Block 300 .*Winner .* · Best merit 35\.86$/);assert.equal(info.ink,'#ff6474');
    canvas.onpointermove({offsetX:Math.round(record[0].x),offsetY:30});paint();
    assert.match(info.textContent,/^Block 300 .*2 h average .* · Best merit 35\.86$/);
    graph.receive({action:'records',records:[]});
    assert.ok(drawn().every(d=>d.fill==='#ffd700'),'a list without records gives the gold back');
}
graph.receive({action:'unavailable'});
paint();
assert.match(info.textContent,/unavailable/);
graph.receive({action:'hide'});
assert.equal(graph.visible,false);
// The tab hears each line once, not at every frame.
assert.ok(told.every((text,i)=>!i||text!==told[i-1]));
console.log('PASS ticket graph formulas, units, branch replacement, hover, controls and best-merit blocks');
