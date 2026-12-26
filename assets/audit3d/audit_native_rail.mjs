import {mountTicketGraph} from './ticket_rate_graph.mjs';
import {auditRailMarkers,matchesAtlasActivityAnchor} from './audit_activity_model.mjs';
// The verified native Atlas owns ranges, zoom and selection. This renderer
// shares its coordinate space with the articulated scene; no mock table/data.
const rail=document.querySelector('#atlas-rail'),NS='http://www.w3.org/2000/svg';
const states=['assigned','pending_audits','audits_assigned','audits_passed','audit_failed'];
// Colours come from Horizon's ticket-stage presentation, the one the ticket table uses.
const stageColor=stage=>atlas?.stage_palette?.find(entry=>entry.stage===stage)?.color??'#99aeb8';
let atlas=null,jobs=[],previewGeneration=0;
let verifiedActivity=null,markers=[];
// Alex, 19 + 20 Dec 2026: the tip of the arrow aims, the nearest mark is taken from anywhere on the bar, and a
// small bubble beside it enlarges the ticket with two neighbours on each side and gives its number. A ticket
// nobody took is a hole: it is aimed and drawn like the others, never skipped.
const reach=28,bubbleHeight=24,pageTickets=512n;
let pages=new Map(),askedPages=new Map();
let points=[],pointer=null,aimLayer=null,stageOfTicket=new Map();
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
function label(n){const s=n.toString();return '≈ '+s[0]+'.'+s.slice(1,5)+'e'+(s.length-1)}
function ticketLabel(n){
 const {range_origin:origin,ticket_width:width}=atlas;
 if(typeof origin!=='string'||typeof width!=='string'||BigInt(width)<=0n)return '';
 return '#'+((n-BigInt(origin))/BigInt(width)+1n).toString();
}
function redraw(view=atlas&&visualViewport()){
 rail.replaceChildren();movingLayer=axisLayer=aimLayer=null;points=[];if(!atlas||!atlas.start||!atlas.end||!rail.clientWidth)return;renderedViewport=view;
 markers=auditRailMarkers(atlas,verifiedActivity);
 stageOfTicket=new Map((numbered()?markers:[]).filter(item=>item.start&&item.stage).map(item=>[ticketNumberAt(BigInt(item.start)),item.shade??item.stage]));
 const width=rail.clientWidth,svg=make('svg',{width:'100%',height:'100%',viewBox:`0 0 ${width} 58`,overflow:'visible'},rail);
 for(const state of lanes())make('path',{d:`M0 ${y(state)}H${width}`,stroke:'#23424a','stroke-width':1},svg);
 axisLayer=make('g',{},svg);movingLayer=make('g',{},svg);
 // Core details at most 100 tickets. Beyond that the whole rail shows bins, so one
 // picture never mixes two kinds of marks. Bins describe coverage, not unique ticket
 // identities. A click opens the ticket the bubble names; only the wheel changes zoom.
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
  points.push({x,y:y(stage),shade,...node.dataset});
 };
 // Alex 21 Dec 2026: since the bar opens a few tickets before the first missing one, earlier tickets sit left of
 // the view; a mark is drawn only inside the bar, never over its left or right edge.
 for(const {x,stage,shade,data} of marks.values())if(x>=radius&&x<=width-radius)draw(x,stage,data,{},shade);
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
const numbered=()=>typeof atlas.range_origin==='string'&&typeof atlas.ticket_width==='string'&&BigInt(atlas.ticket_width)>0n;
const ticketNumberAt=n=>(n-BigInt(atlas.range_origin))/BigInt(atlas.ticket_width)+1n;
// The one stage of a bin, or null when its tickets differ or some are missing.
function binStage(bin){
 const present=states.filter(state=>BigInt(bin.stages?.[state]?.positions??0)>0n);
 return present.length===1&&BigInt(bin.stages[present[0]].positions)>=BigInt(bin.end)-BigInt(bin.start)?present[0]:null;
}
// What the bar knows of one ticket: its stage (or the shade its table row shows), 'hole' when nobody took it, or
// null until its page arrives. Bins can hide which of their tickets is missing; a page tells them one by one.
function ticketShade(number){
 if(number<1n)return null;
 const known=stageOfTicket.get(number);if(known)return known;
 const page=pages.get((number-1n)/pageTickets),mark=page?.stages[Number((number-1n)%pageTickets)];
 if(mark)return mark==='.'?'hole':states[Number(mark)]??null;
 const at=BigInt(atlas.range_origin)+(number-1n)*BigInt(atlas.ticket_width);
 const bin=atlas.bins?.find(bin=>BigInt(bin.start)<=at&&at<BigInt(bin.end));
 if(!bin)return null;
 return states.some(state=>BigInt(bin.stages?.[state]?.positions??0)>0n)?binStage(bin):'hole';
}
// Ask for the page of a ticket once per block: the old one stays drawn until the new one is here.
function wantPage(number){
 if(number<1n)return;
 const page=(number-1n)/pageTickets;
 if(pages.get(page)?.tip===atlas.bestblockhash||askedPages.get(page)===atlas.bestblockhash)return;
 askedPages.set(page,atlas.bestblockhash);send({action:'near',ticket_number:(page*pageTickets+1n).toString()});
}
function ticketUnder(){
 const view=visualViewport();if(!numbered()||view.bitScale||!rail.clientWidth)return null;
 const parts=BigInt(Math.round(clamp(pointer.x/rail.clientWidth,0,1)*1000000));
 return ticketNumberAt(view.start+(view.end-view.start-1n)*parts/1000000n);
}
function ticketPixel(number,view=visualViewport()){
 const width=BigInt(atlas.ticket_width),at=BigInt(atlas.range_origin)+(number-1n)*width;
 return unit(at+width/2n,view)*rail.clientWidth;
}
// A bin's mark stands for several tickets: the ticket is the one under the arrow, or the nearest known one of the
// mark's own colour. Only a view too wide to separate tickets has no answer, and the bubble then asks to zoom in.
function exactTicket(point){
 if(!numbered())return null;
 if(point.ticketNumber)return BigInt(point.ticketNumber);
 const bin=atlas.bins?.[Number(point.bin)],view=visualViewport();if(!bin)return null;
 const first=ticketNumberAt(BigInt(bin.start)),last=ticketNumberAt(BigInt(bin.end)-1n);
 if(first===last)return first;
 if(view.bitScale)return null;
 const wanted=point.shade??point.stage,under=ticketUnder();
 if(ticketShade(under)===wanted)return under;
 let best=null;const away=n=>n>under?n-under:under-n;
 for(let n=first;n<=last&&n-first<256n;n++)if(ticketShade(n)===wanted&&(best===null||away(n)<away(best)))best=n;
 return best??(under<first?first:under>last?last:under);
}
function aimed(){
 if(!pointer||pressed?.dragging||pendingMoves.length)return null;
 let best=null,least=Infinity;
 for(const point of points){
  // What is right above or below the tip wins over a mark of another row further along the bar.
  const dx=Math.abs(pointer.x-point.x),distance=Math.hypot(3*dx,pointer.y-point.y);
  if(dx<=reach&&distance<least){least=distance;best=point}
 }
 const exact=best&&exactTicket(best),under=ticketUnder();
 if(under!==null){
  wantPage(under);wantPage(under-2n);wantPage(under+2n);
  if(ticketShade(under)==='hole'){
   // The hole under the tip is what is aimed. The magnet keeps a ticket still at work a few pixels around when
   // the tickets are spread out; when they are packed, only with the tip on its very mark.
   const view=visualViewport(),half=Math.abs(ticketPixel(under+1n,view)-ticketPixel(under,view))/2;
   const settled=(best?.shade??best?.stage)==='audits_passed',on=best&&Math.abs(pointer.y-best.y)<=4;
   const hold=settled||(half<2&&!on)?half:Math.max(4,half);
   if(!best||exact===null||exact===under||Math.abs(pointer.x-ticketPixel(exact,view))>hold)
    return {x:ticketPixel(under,view),y:best?.y??y(lanes().includes('audits_passed')?'audits_passed':lanes()[0]),stage:'hole',exact:under};
  }
 }
 return best&&{...best,exact};
}
function aimedName(point){
 if(point.exact!==null)return '#'+point.exact;
 const bin=atlas.bins?.[Number(point.bin)];if(!bin||!numbered())return '';
 return ticketLabel(BigInt(bin.start))+' – '+ticketLabel(BigInt(bin.end)-1n)+' · zoom in';
}
// A hollow ring: the place of a ticket nobody took.
const hollow=(cx,cy,r)=>make('circle',{cx,cy,r,fill:'none',stroke:'#5f8f99','stroke-width':1.1,'stroke-dasharray':'2 1.7','data-hole':''},aimLayer);
function showAim(){
 if(!aimLayer)return;
 aimLayer.replaceChildren();
 const point=atlas&&aimed();if(!point)return;
 const name=aimedName(point);if(!name)return;
 const hole=point.stage==='hole',one=point.exact!==null,shade=hole?'#8fb3bb':stageColor(point.shade??point.stage),bright='#f4fff9';
 const textX=one?80:30,width=textX+name.length*7.7+13;
 // Beside the tip, up and to the right; on the left at the right edge. It stays inside the bar: above it are the dates
 // of the graph, below it the ticket numbers (Alex, 26 Dec 2026).
 const side=point.x+9+width<=rail.clientWidth?1:-1,left=side>0?point.x+9:Math.max(0,point.x-9-width);
 const top=Math.max(0,point.y-3-bubbleHeight),middle=top+bubbleHeight/2,near=side>0?left:left+width,tail=clamp(point.y,top+7,top+bubbleHeight-7);
 const paint=make('defs',{},aimLayer);
 const glass=make('linearGradient',{id:'aim-glass',x1:0,y1:0,x2:0,y2:1},paint);
 make('stop',{offset:0,'stop-color':'#1d5a64'},glass);make('stop',{offset:.5,'stop-color':'#123f4a'},glass);make('stop',{offset:1,'stop-color':'#0b2c36'},glass);
 const halo=make('radialGradient',{id:'aim-halo'},paint);
 make('stop',{offset:.3,'stop-color':shade,'stop-opacity':.55},halo);make('stop',{offset:1,'stop-color':shade,'stop-opacity':0},halo);
 const cast=make('filter',{id:'aim-cast',x:'-20%',y:'-40%',width:'140%',height:'200%'},paint);
 make('feDropShadow',{dx:0,dy:2,stdDeviation:3,'flood-color':'#000','flood-opacity':.65},cast);
 // One shape, no outline: the glass and the short point that comes out of it towards the ticket.
 const body=make('g',{filter:'url(#aim-cast)',fill:'url(#aim-glass)'},aimLayer);
 make('path',{d:`M${near+side*2} ${tail-5}L${point.x+side*3} ${point.y}L${near+side*2} ${tail+5}Z`,fill:'#0f3641'},body);
 make('rect',{x:left,y:top,width,height:bubbleHeight,rx:9,'data-bubble':''},body);
 make('path',{d:`M${left+9} ${top+1.2}H${left+width-9}`,stroke:'#9ff3e0','stroke-opacity':.28,'stroke-width':1,'stroke-linecap':'round'},aimLayer);
 if(hole)hollow(point.x,point.y,4.4);else make('circle',{cx:point.x,cy:point.y,r:4.4,fill:shade,stroke:bright,'stroke-width':1.2},aimLayer);
 const centre=left+(one?42:17);
 // The lens: the ticket large, its neighbours smaller and fainter as they go away.
 if(one)for(const step of [-2,-1,1,2]){
  const number=point.exact+BigInt(step);if(number<1n)continue;
  const far=Math.abs(step)===2,cx=centre+Math.sign(step)*(far?27:15.5),r=far?3:4.2,stage=ticketShade(number);
  if(stage==='hole')hollow(cx,middle,r);
  else make('circle',{cx,cy:middle,r,fill:stage?stageColor(stage):'#2c5963',opacity:far?.7:.92},aimLayer);
 }
 if(hole)hollow(centre,middle,7);else{make('circle',{cx:centre,cy:middle,r:11.5,fill:'url(#aim-halo)'},aimLayer);
  make('circle',{cx:centre,cy:middle,r:6,fill:shade},aimLayer);
  make('ellipse',{cx:centre-1.8,cy:middle-2.2,rx:2.1,ry:1.3,fill:'#fff',opacity:.5},aimLayer)}
 make('text',{x:left+textX,y:middle+4.5,fill:bright,'font-family':'"Segoe UI",system-ui,sans-serif','font-size':13,'font-weight':600},aimLayer).textContent=name;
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
  if(oneTicket)make('text',{x:width/2,y:40,'text-anchor':'middle',class:'atlas-axis','data-ticket-tick':firstTicket},axisLayer).textContent=firstTicket;
  let previousTicket='';
  for(let i=0;i<=divisions;i++){
   const x=width*i/divisions,n=a+(b-a)*BigInt(i)/BigInt(divisions),s=n.toString();
   const anchor=i===0?'start':i===divisions?'end':'middle';
   const ticket=i===divisions?lastTicket:ticketLabel(n);
   make('path',{d:`M${x} 0V32`,stroke:'#27505a','stroke-width':.6},axisLayer);
   if(!oneTicket&&ticket&&ticket!==previousTicket&&(i===divisions||ticket!==lastTicket))
    make('text',{x,y:40,'text-anchor':anchor,class:'atlas-axis','data-ticket-tick':ticket},axisLayer).textContent=ticket;
   previousTicket=ticket;
   const text=make('text',{x,y:firstTicket?55:45,'text-anchor':anchor,class:'atlas-axis'},axisLayer);
   text.textContent='≈ '+s[0]+'.'+s.slice(1,5)+'e'+(s.length-1);
  }
 }
}
function endpoints(value){
 if(value?.__atlas){
  if(atlas&&value.__atlas.genesis!==atlas.genesis){pages=new Map();askedPages=new Map();pendingMoves=[];pressed=null;rail.style.cursor='default'}
  atlas=value.__atlas;
  if(atlas.ticket_pages)pages=new Map(atlas.ticket_pages.map(page=>[(BigInt(page.first)-1n)/pageTickets,page]));
  const acknowledged=atlas.pan_sequence??0;
  panSequence=Math.max(panSequence,acknowledged);
  pendingMoves=pendingMoves.filter(entry=>entry.sequence>acknowledged);
  redraw();window.pgnAuditRailReady=!!atlas.start&&!!atlas.end;
 }
 const result={...value};delete result.__atlas;if(!atlas)return result;
 // No animation while the graph is shown (Alex, 22 Dec 2026): nothing to place on it.
 const actor=document.querySelector('#actor');if(!actor)return result;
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
    period=>send({action:"graph_period",period}),
    (text,ink)=>send({action:"graph_info",text,ink}));
// Under the graph the tools of the animation are hidden: one small icon brings the bar back to its own view (Alex, 20 Dec
// 2026). Same command as "Active area".
const railHome=document.createElement('button');railHome.id='rail-home';railHome.type='button';
railHome.title='Reset the zoom of the bar and the height of the graph';railHome.setAttribute('aria-label',railHome.title);
railHome.innerHTML=`<style>#rail-home{display:none;position:absolute;right:12px;bottom:62px;z-index:11;width:20px;height:20px;padding:3px;
 box-sizing:border-box;border:0;border-radius:5px;background:transparent;color:#7fa9ad;cursor:pointer;opacity:.75}
 #pgn-ticket-graph:not([hidden])~#rail-home{display:block}#rail-home:hover,#rail-home:focus-visible{opacity:1;color:#e8fffb;background:#0d3a40;outline:0}</style>
 <svg viewBox="0 0 14 14" width="14" height="14" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M2.6 5.2A4.8 4.8 0 1 1 2.2 7.6M2.2 2.4v3h3"/></svg>`;
// Alex 22 Dec 2026: it also gives the split between the graph and the table its first place.
railHome.onclick=()=>{send({action:'active',reset_split:true});railHome.blur()};document.body.appendChild(railHome);
const apply=window.pgnAuditApply,project=window.pgnAuditProject,oldPreview=window.pgnAuditPreview,scene=window.pgnAuditScene;
window.pgnAuditLandingMarker=job=>{
 if(!matchesAtlasActivityAnchor(atlas,verifiedActivity))return undefined;
 return markers.find(row=>row.request===job?.request);
};
window.pgnAuditApply=value=>{
 jobs=[...(value.view?.audits??[]),...(value.view?.live_audits?.rows??[])];
 verifiedActivity=value.preview===true?null:value.view;
 const projection=value.projection??{},animated=!ticketGraph.visible;
 if(animated)scene(true);
 if(!projection.__atlas)redraw();
 const projected=endpoints(projection);
 if(animated)apply({...value,projection:projected});
};
window.pgnAuditProject=value=>{
 if(value.__ticketGraph){
  if(value.__ticketGraph.action==='show')scene(false);else if(value.__ticketGraph.action==='hide')scene(true);
  ticketGraph.receive(value.__ticketGraph);
  // Once the graph stands, never before it.
  const {action,done}=value.__ticketGraph;
  if(action==='cached'||action==='unavailable'||(action==='blocks'&&done))setTimeout(()=>{if(ticketGraph.visible)window.pgnAuditPrepare()},1500);
  return;
 }
 const projected=endpoints(value);
 if(!ticketGraph.visible)project(projected);
};
window.pgnAuditPreview=value=>{
 verifiedActivity=null;scene(true);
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
rail.style.cursor='default';
rail.style.zIndex='11'; // the bubble passes in front of the bottom edge of the graph
rail.style.touchAction='none';
rail.style.userSelect='none';
rail.onselectstart=event=>event.preventDefault();
rail.oncontextmenu=event=>event.preventDefault();
// The page is ready when its graph and its bar are: the animation is made only when it is asked for.
window.chrome?.webview?.postMessage(JSON.stringify({event:'ready'}));
rail.onpointerdown=event=>{
 if(pressed||!atlas||(event.button!==0&&event.button!==2)||!rail.clientWidth)return;
 trackPointer(event);
 const mark=aimed()??event.target.dataset??{},{request}=mark,ticketNumber=mark.exact?.toString()??mark.ticketNumber;
 pressed={id:event.pointerId,button:event.button,x:event.clientX,delta:0,dragging:false,request,ticketNumber};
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
 pressed=null;rail.style.cursor='default';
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
  else if(gesture.ticketNumber)send({action:'ticket',ticket_number:gesture.ticketNumber});
 }
};
rail.onlostpointercapture=rail.onpointercancel=event=>{
 if(pressed?.id!==event.pointerId)return;
 pressed=null;rail.style.cursor='default';schedulePan();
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
