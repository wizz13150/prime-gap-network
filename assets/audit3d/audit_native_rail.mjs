import {mountTicketGraph} from './ticket_rate_graph.mjs';
import {auditRailMarkers,matchesAtlasActivityAnchor} from './audit_activity_model.mjs';
// The verified native Atlas owns ranges, zoom and selection. This renderer
// shares its coordinate space with the articulated scene; no mock table/data.
const rail=document.querySelector('#atlas-rail'),actor=document.querySelector('#actor'),NS='http://www.w3.org/2000/svg';
const states=['assigned','pending_audits','audits_assigned','audits_passed','audit_failed'];
// Colours come from Horizon's ticket-stage presentation, the one the ticket table uses.
const stageColor=stage=>atlas?.stage_palette?.find(entry=>entry.stage===stage)?.color??'#99aeb8';
let atlas=null,jobs=[],previewGeneration=0;
let verifiedActivity=null,markers=[];
// Alex 19 + 20 Dec 2026: a hand could not aim at one ticket. The pointer is a cross, and the nearest mark within
// 28 px along the bar (16 px across it) is taken, ringed and named.
let points=[],pointer=null,aimLayer=null;
const reach={along:28,across:16};
let movingLayer=null,axisLayer=null,renderedViewport=null,pressed=null,panFrame=0,panSequence=0,pendingMoves=[];
const send=value=>window.chrome?.webview?.postMessage(JSON.stringify({event:'atlas',...value}));
const U=1n<<40n;
function bit(n){if(n<=0n)return 0n;let k=BigInt(n.toString(2).length-1),base=1n<<k;return k*U+(n-base)*U/base}
function integerAtBit(coordinate){
 const value=coordinate<0n?0n:coordinate;
 const base=1n<<(value/U);
 return base+base*(value%U)/U;
}
const clamp=(number,low,high)=>Math.max(low,Math.min(high,number));
const viewportOf=map=>({start:BigInt(map.start),end:BigInt(map.end),bitScale:map.bit_scale});
const axisPosition=(n,bitScale)=>bitScale?bit(n):n;
function unit(n,view=viewportOf(atlas)){
 const a=axisPosition(view.start,view.bitScale),b=axisPosition(view.end,view.bitScale);
 return b>a?Number((axisPosition(n,view.bitScale)-a)*1000000n/(b-a))/1000000:0;
}
function pan(view,delta){
 const origin=BigInt(atlas.range_origin),limit=BigInt(atlas.range_limit);
 const move=BigInt(delta);
 let {start,end,bitScale}=view;
 if(bitScale){
  const a=bit(start),b=bit(end),shift=(b-a)*move/1000000n;
  start=integerAtBit(a+shift);end=integerAtBit(b+shift);
 }else{
  const shift=(end-start)*move/1000000n;
  start+=shift;end+=shift;
 }
 const span=end-start<1n?1n:end-start>limit-origin?limit-origin:end-start;
 start=start<origin?origin:start+span>limit?limit-span:start;
 end=start+span;
 return {start,end,bitScale:(end-1n).toString(2).length-start.toString(2).length>1};
}
function settledViewport(){return pendingMoves.reduce((view,entry)=>pan(view,entry.delta),viewportOf(atlas))}
function visualViewport(){
 const view=settledViewport();
 return pressed?.dragging?pan(view,pressed.delta):view;
}
function reprojectPan(){
 if(!atlas||!movingLayer)return;
 const base=renderedViewport,view=visualViewport(),width=rail.clientWidth;
 if(base.bitScale!==view.bitScale){redraw(view);return}
 const shift=unit(base.start,view)*width,scale=unit(base.end,view)-unit(base.start,view);
 // Preserve the verified SVG. A single horizontal transform moves the marks with the
 // pointer each frame while Core prepares the new range after release. Graduations
 // keep their place on screen and only their values follow the range.
 if(shift||scale!==1)movingLayer.setAttribute('transform','translate('+shift+' 0) scale('+scale+' 1)');
 else movingLayer.removeAttribute('transform');
 drawAxis(view,width);
}
function schedulePan(){
 if(panFrame)return;
 panFrame=requestAnimationFrame(()=>{
  panFrame=0;reprojectPan();if(atlas&&!ticketGraph.visible)project(endpoints({}));
 });
}
function lanes(){return states.filter(s=>atlas.totals[s]?.tickets>0||
 markers.some(row=>row.stage===s)||s==='audits_assigned'||s==='audits_passed')}
function y(state){const list=lanes();return 4+(Math.max(0,list.indexOf(state))+.5)*27/list.length}
function make(name,attrs,parent){const n=document.createElementNS(NS,name);for(const[k,v]of Object.entries(attrs))n.setAttribute(k,String(v));parent?.append(n);return n}
function label(n){const s=n.toString();return '≈ '+s[0]+'.'+s.slice(1,5)+' × 10^'+(s.length-1).toString()}
function ticketLabel(n){
 const {range_origin:origin,ticket_width:width}=atlas;
 if(typeof origin!=='string'||typeof width!=='string'||BigInt(width)<=0n)return '';
 return '#'+((n-BigInt(origin))/BigInt(width)+1n).toString();
}
function redraw(view=atlas&&visualViewport()){
 rail.replaceChildren();movingLayer=axisLayer=aimLayer=null;points=[];if(!atlas||!atlas.start||!atlas.end||!rail.clientWidth)return;renderedViewport=view;
 markers=auditRailMarkers(atlas,verifiedActivity);
 const width=rail.clientWidth,svg=make('svg',{width:'100%',height:'100%',viewBox:`0 0 ${width} 58`},rail);
 for(const state of lanes())make('path',{d:`M0 ${y(state)}H${width}`,stroke:'#23424a','stroke-width':1},svg);
 axisLayer=make('g',{},svg);movingLayer=make('g',{},svg);
 // Core details at most 100 tickets. Beyond that the whole rail shows bins, so one
 // picture never mixes two kinds of marks. Bins describe coverage, not unique ticket
 // identities. Bin clicks inspect their exact ticket candidates; only the wheel changes zoom.
 const binned=atlas.details_truncated&&atlas.bins?.length>0,marks=new Map();
 const middle=({start,end})=>(BigInt(start)+BigInt(end))/2n,place=n=>unit(n,view)*width;
 const mark=(x,stage,data,shade)=>{
  const key=stage+(shade??'')+x.toFixed(2);
  if(!marks.has(key))marks.set(key,{x,stage,shade,data:{...data,'data-stage':stage}});
 };
 const amount=(bin,state)=>BigInt(bin.stages?.[state]?.positions??0);
 // Linear bins hold whole tickets: a bin that misses one is drawn faint.
 const whole=bin=>view.bitScale||states.reduce((sum,state)=>sum+amount(bin,state),0n)>=BigInt(bin.end)-BigInt(bin.start);
 if(binned)atlas.bins.forEach((bin,i)=>{
  for(const state of states)if(amount(bin,state)>0n)mark(place(middle(bin)),state,{'data-bin':i,opacity:whole(bin)?1:.4});
 });
 const identity=item=>({'data-request':item.request,'data-ticket-number':ticketLabel(BigInt(item.start)).slice(1)});
 // Bins already hold every detailed ticket; only the live overlay is added to them.
 const detailed=new Set(binned?atlas.details:[]);
 for(const item of markers){
  if(detailed.has(item))continue;
  const n=middle(item),bin=binned&&atlas.bins.find(bin=>BigInt(bin.start)<=n&&n<BigInt(bin.end));
  mark(place(bin?middle(bin):n),item.stage,identity(item),item.shade);
 }
 // One size for every mark, narrow enough that two neighbours never merge and a
 // missing ticket stays visible; crowded marks keep their height.
 let gap=Infinity;
 for(const state of states){
  const line=[...marks.values()].filter(({x,stage})=>stage===state&&x>=0&&x<=width).map(({x})=>x).sort((p,q)=>p-q);
  for(let i=1;i<line.length;i++)gap=Math.min(gap,line[i]-line[i-1]);
 }
 const radius=clamp(gap*.42,1,3.2);
 const draw=(x,stage,data,attributes,shade)=>{
  const node=make('ellipse',{cx:x,cy:y(stage),rx:radius,ry:Math.max(radius,2.6),fill:stageColor(shade??stage),...attributes,...data},movingLayer);
  points.push({x,y:y(stage),...node.dataset});
 };
 for(const {x,stage,shade,data} of marks.values())draw(x,stage,data,{},shade);
 const chosen=atlas.selected_ticket,selected=markers.find(item=>item.request===atlas.selected)??
  (chosen?.start&&chosen.end&&chosen.request===atlas.selected?chosen:null);
 if(selected){
  const n=middle(selected),bin=atlas.bins?.find(bin=>BigInt(bin.start)<=n&&n<BigInt(bin.end));
  const stage=selected.stage??states.find(state=>bin&&amount(bin,state)>0n);
  if(stage)draw(place(n),stage,{...identity(selected),'data-stage':stage},{rx:4.1,ry:4.1,stroke:'#f4fff9','stroke-width':1.4},selected.shade);
 }
 aimLayer=make('g',{'pointer-events':'none'},svg);
 reprojectPan();showAim();
 rail.dataset.detailCount=String(atlas.details?.length??0);rail.dataset.totalVisible=String(atlas.visible_assignments??0);
}
function aimed(){
 if(!pointer||pressed?.dragging||pendingMoves.length)return null;
 let best=null,least=Infinity;
 for(const point of points){
  const dx=Math.abs(pointer.x-point.x),dy=Math.abs(pointer.y-point.y),distance=Math.hypot(dx,dy);
  if(dx<=reach.along&&dy<=reach.across&&distance<least){least=distance;best=point}
 }
 return best;
}
function aimedName(point){
 if(point.ticketNumber)return '#'+point.ticketNumber;
 const bin=atlas.bins?.[Number(point.bin)];if(!bin)return '';
 const first=ticketLabel(BigInt(bin.start)),last=ticketLabel(BigInt(bin.end)-1n);
 return first===last?first:first+' – '+last;
}
function showAim(){
 if(!aimLayer)return;
 aimLayer.replaceChildren();
 const point=atlas&&aimed();if(!point)return;
 make('ellipse',{cx:point.x,cy:point.y,rx:5.2,ry:5.2,fill:'none',stroke:'#f4fff9','stroke-width':1.3},aimLayer);
 const name=aimedName(point);if(!name)return;
 // The name sits under the marks, over the graduations: the neighbours stay visible.
 const size=name.length*6.4+8,left=clamp(point.x-size/2,0,Math.max(0,rail.clientWidth-size));
 make('rect',{x:left,y:30,width:size,height:14,rx:4,fill:'#07222b',stroke:'#3d7480','stroke-width':.8},aimLayer);
 make('text',{x:left+size/2,y:40.5,'text-anchor':'middle',fill:'#e7f9f1','font-size':11},aimLayer).textContent=name;
}
function trackPointer(event){
 const bounds=rail.getBoundingClientRect();pointer={x:event.clientX-bounds.left,y:event.clientY-bounds.top};
}
function drawAxis(view,width){
 axisLayer.replaceChildren();
 const {start:a,end:b,bitScale}=view;
 const firstTicket=ticketLabel(a),lastTicket=ticketLabel(b-1n);
 if(bitScale){const lo=a.toString(2).length-1,hi=(b-1n).toString(2).length-1;
  const spacing=Math.max(1,Math.ceil((hi-lo+1)*32/width));
  let nextLabelX=0;
  for(let k=lo;k<=hi;k++){const n=(1n<<BigInt(k))<a?a:1n<<BigInt(k),x=unit(n,view)*width;
   make('path',{d:`M${x} 0V31`,stroke:'#27505a','stroke-width':.6},axisLayer);
   if((k-lo)%spacing)continue;
   const caption=(k+1)+'b',minSpacing=caption.length*7+3;
   const labelX=Math.max(0,Math.min(x,width-minSpacing));
   if(labelX<nextLabelX)continue;
   nextLabelX=labelX+minSpacing;
   const text=make('text',{x:labelX,y:42,'text-anchor':'start',class:'atlas-axis'},axisLayer);
   text.textContent=caption;
   make('title',{},text).textContent=label(n)+' '+ticketLabel(n);
  }
  if(firstTicket)make('text',{x:0,y:55,class:'atlas-axis','data-ticket-tick':firstTicket},axisLayer).textContent=firstTicket;
  if(lastTicket&&lastTicket!==firstTicket)make('text',{x:width,y:55,'text-anchor':'end',class:'atlas-axis','data-ticket-tick':lastTicket},axisLayer).textContent=lastTicket;
 }else{
  const divisions=width>=480?4:width>=240?2:1;
  const oneTicket=firstTicket&&firstTicket===lastTicket;
  if(oneTicket)make('text',{x:width/2,y:37,'text-anchor':'middle',class:'atlas-axis','data-ticket-tick':firstTicket},axisLayer).textContent=firstTicket;
  let previousTicket='';
  for(let i=0;i<=divisions;i++){
   const x=width*i/divisions,n=a+(b-a)*BigInt(i)/BigInt(divisions),s=n.toString();
   const anchor=i===0?'start':i===divisions?'end':'middle';
   const ticket=i===divisions?lastTicket:ticketLabel(n);
   make('path',{d:`M${x} 0V32`,stroke:'#27505a','stroke-width':.6},axisLayer);
   if(!oneTicket&&ticket&&ticket!==previousTicket&&(i===divisions||ticket!==lastTicket))
    make('text',{x,y:37,'text-anchor':anchor,class:'atlas-axis','data-ticket-tick':ticket},axisLayer).textContent=ticket;
   previousTicket=ticket;
   const text=make('text',{x,y:firstTicket?55:45,'text-anchor':anchor,class:'atlas-axis'},axisLayer);
   text.textContent='≈ '+s[0]+'.'+s.slice(1,5)+' × 10';make('tspan',{'baseline-shift':'super','font-size':8},text).textContent=String(s.length-1);
  }
 }
}
function endpoints(value){
 if(value?.__atlas){
  if(atlas&&value.__atlas.genesis!==atlas.genesis){pendingMoves=[];pressed=null;rail.style.cursor='crosshair'}
  atlas=value.__atlas;
  const acknowledged=atlas.pan_sequence??0;
  panSequence=Math.max(panSequence,acknowledged);
  pendingMoves=pendingMoves.filter(entry=>entry.sequence>acknowledged);
  redraw();window.pgnAuditRailReady=!!atlas.start&&!!atlas.end;
 }
 const result={...value};delete result.__atlas;if(!atlas)return result;
 const a=rail.getBoundingClientRect(),b=actor.getBoundingClientRect(),view=visualViewport();
 for(const row of [...(atlas.details??[]).map(r=>({...r,request_id:r.request})),...jobs]){
  if(!row.start||!row.end)continue;
  const u=unit((BigInt(row.start)+BigInt(row.end))/2n,view),x=(a.left-b.left+Math.max(0,Math.min(1,u))*a.width)/b.width;
  const point=state=>({x,y:(a.top-b.top+y(state))/b.height});
  result[row.request_id]={source:point('pending_audits'),target:point('audits_passed'),outside:u<0||u>1};
 }
 return result;
}
const ticketGraph=mountTicketGraph((height,tip)=>send({action:"graph_winner",height,tip}),
    period=>send({action:"graph_period",period}));
const apply=window.pgnAuditApply,project=window.pgnAuditProject,oldPreview=window.pgnAuditPreview;
window.pgnAuditLandingMarker=job=>{
 if(!matchesAtlasActivityAnchor(atlas,verifiedActivity))return undefined;
 return markers.find(row=>row.request===job?.request);
};
window.pgnAuditApply=value=>{
 jobs=[...(value.view?.audits??[]),...(value.view?.live_audits?.rows??[])];
 verifiedActivity=value.preview===true?null:value.view;
 const projection=value.projection??{};
 if(!projection.__atlas)redraw();
 const projected=endpoints(projection);
 if(!ticketGraph.visible)apply({...value,projection:projected});
};
window.pgnAuditProject=value=>{
 if(value.__ticketGraph){
  if(value.__ticketGraph.action==='show')window.pgnAuditSuspend();
  ticketGraph.receive(value.__ticketGraph);
  return;
 }
 const projected=endpoints(value);
 if(!ticketGraph.visible)project(projected);
};
window.pgnAuditPreview=value=>{
 verifiedActivity=null;
 if(!value?.__atlas)redraw();
 endpoints(value);const details=atlas?.details??[];if(!details.length){oldPreview(endpoints(value));return}
 const generation=++previewGeneration,picked=[details[Math.floor(details.length*.25)],details[Math.floor(details.length*.72)]];
 const id=n=>n.toString(16).padStart(64,'0');let height=1;
 const actorScript=index=>{for(let n=1;n<200;n++){const s='0014'+n.toString(16).padStart(2,'0');let h=2166136261;for(const c of s)h=Math.imul(h^c.charCodeAt(0),16777619)>>>0;if(h%4===index)return s}return '001401'};
 const snapshot=state=>({schema:'PGN_AUDIT_ACTIVITY_V1',state:{genesis:atlas.genesis,bestblockhash:id(++height),height},scope:'global_counts_with_bounded_public_job_rows',rebase:false,truncated:false,
  totals:{active_reports:2,active_jobs:4,recent_reports:0,passed_audits_since_height:state==='passed'?4:0,selected_active_reports:2,selected_recent_reports:0},
  audits:picked.map((p,i)=>({request_id:p.request,start:p.start,end:p.end,audited:state==='passed',jobs:[0,1].map(slot=>({slot,attempt:0,state,actor:actorScript(i*2+slot),issued:3,...(state==='passed'?{passed_height:height}:{})}))}))});
 const empty=snapshot('assigned');empty.audits=[];window.pgnAuditApply({view:empty,projection:value,reset:true,preview:true});
 window.pgnAuditApply({view:snapshot('assigned'),projection:value,reset:false,preview:true});window.__auditNetwork.previewStarted=performance.now();
 setTimeout(()=>{if(generation!==previewGeneration)return;window.pgnAuditApply({view:snapshot('passed'),projection:value,reset:false,preview:true});window.__auditNetwork.previewStarted=performance.now()},14000);
};
const suspend=window.pgnAuditSuspend;window.pgnAuditSuspend=()=>{previewGeneration++;suspend()};
new ResizeObserver(()=>{redraw();if(atlas&&!ticketGraph.visible)project(endpoints({}))}).observe(rail);
rail.style.cursor='crosshair';
rail.style.touchAction='none';
rail.style.userSelect='none';
rail.onselectstart=event=>event.preventDefault();
rail.oncontextmenu=event=>event.preventDefault();
rail.onpointerdown=event=>{
 if(pressed||!atlas||(event.button!==0&&event.button!==2)||!rail.clientWidth)return;
 trackPointer(event);
 const hit=event.target.dataset??{},{request,bin,stage,ticketNumber}=hit.request||hit.bin!==undefined?hit:aimed()??{};
 pressed={id:event.pointerId,button:event.button,x:event.clientX,delta:0,dragging:false,request,bin,stage,ticketNumber};
 rail.setPointerCapture(event.pointerId);
};
function samplePan(event){
 const distance=pressed.x-event.clientX;
 if(Math.abs(distance)>4)pressed.dragging=true;
 pressed.delta=Math.round(clamp(distance/rail.clientWidth,-1,1)*1000000);
}
rail.onpointerleave=()=>{pointer=null;showAim()};
rail.onpointermove=event=>{
 trackPointer(event);
 if(!pressed){showAim();return}
 if(pressed.id!==event.pointerId)return;
 samplePan(event);
 if(pressed.dragging){rail.style.cursor='grabbing';showAim();schedulePan()}
};
rail.onpointerup=event=>{
 if(pressed?.id!==event.pointerId||pressed.button!==event.button)return;
 samplePan(event);
 const gesture=pressed;
 pressed=null;rail.style.cursor='crosshair';
 if(gesture.dragging){
  const view=settledViewport(),next=pan(view,gesture.delta);
  if(next.start!==view.start||next.end!==view.end){
   const sequence=++panSequence;
   pendingMoves.push({sequence,delta:gesture.delta});
   send({action:'shift',delta_ppm:gesture.delta,pan_sequence:sequence});
  }
  schedulePan();
 }else if(gesture.button===0){
  if(gesture.request)send({action:'inspect',request:gesture.request,ticket_number:gesture.ticketNumber});
  else if(gesture.bin!==undefined)send({action:'bin',index:Number(gesture.bin),stage:gesture.stage});
 }
};
rail.onlostpointercapture=rail.onpointercancel=event=>{
 if(pressed?.id!==event.pointerId)return;
 pressed=null;rail.style.cursor='crosshair';schedulePan();
};
rail.onwheel=event=>{
 event.preventDefault();if(pressed||!atlas)return;
 const bounds=rail.getBoundingClientRect();
 if(!bounds.width||!event.deltaY)return;
 send({action:'zoom',steps:event.deltaY<0?1:-1,x_ppm:Math.round(clamp((event.clientX-bounds.left)/bounds.width,0,1)*1000000)});
};
for(const button of document.querySelectorAll('.atlas-tools button'))button.onclick=()=>{
 if(button.dataset.action==='preview'){window.chrome?.webview?.postMessage(JSON.stringify({event:'preview'}));return}
 send({action:button.dataset.action,steps:Number(button.dataset.steps??0)});
};
