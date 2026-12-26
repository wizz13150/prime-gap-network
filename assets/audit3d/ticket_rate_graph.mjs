// Network / Tickets + audits. Approved v3.2, with block timestamps in seconds.
// Only finalized ledger rows contribute. An absent block is never a zero.
// Seconds of blocks behind each point of a curve. Two points further apart share none of them: no line joins them.
const Window = {rate: 3600, average: 14400};
export function rates(blocks) {
    const points = blocks.map(([time, count], i) => ({time, count, height: i + 1}));
    points.sort((a,b) => a.time - b.time || a.height - b.height);
    // The average is taken over time, from one block to another: the tickets settled between them, divided by the time between
    // them. An average of the points gave more weight to the moments when blocks follow each other. Four hours: tickets settle with
    // the blocks, and on the real chain two hours moved twice as much for the same level (Alex, 25 Dec 2026).
    let hour = 0, first = 0, total = 0, sum = 0;
    for (let i = 0; i < points.length; i++) {
        const p = points[i];
        total += p.count;
        while (p.time - points[hour].time >= Window.rate) total -= points[hour++].count;
        p.rate = total;
        sum += i ? p.count : 0;
        while (first < i && p.time - points[first + 1].time >= Window.average) sum -= points[++first].count;
        p.average = sum * 3600 / Math.max(3600, p.time - points[first].time);
    }
    return points;
}

// The native reader validates the chain anchor and the previous hash of an
// extension. Commit a new data set only when all its chunks are present.
export class BlockSeries {
    blocks = [];
    points = [];
    append({tip, height, extend, offset, blocks, done}) {
        if (offset === 0) this.pending = {tip, height, extend, rows: []};
        const p = this.pending;
        if (!p || p.tip !== tip || p.height !== height || p.extend !== extend ||
            offset !== p.rows.length) throw Error('Discontinuous block series');
        for (const block of blocks) p.rows.push(block);  // a spread is limited by the number of arguments
        if (!done) return false;
        if (height !== p.rows.length + (extend ? this.blocks.length : 0))
            throw Error('Incomplete block series');
        const next = p.rows.reverse();
        this.blocks = extend ? this.blocks.concat(next) : next;
        this.tip = tip;
        this.points = rates(this.blocks);
        this.pending = null;
        return true;
    }
}

// What the cards compute, read at regular times: [seconds, tickets per hour, or null where nothing was read]. It never waits
// for a block (Alex, 25 Dec 2026: the green curve must be as steady as the cards, and it went from 7 to 70 with the blocks).
export function workPoints(rows) {
    return (rows??[]).filter(row=>Array.isArray(row)&&Number.isFinite(row[0])&&(row[1]===null||Number.isFinite(row[1])&&row[1]>=0))
        .map(([time,rate])=>({time,rate})).sort((a,b)=>a.time-b.time);
}
// The reading nearest to a time; none further than ten minutes away, none where nothing was read.
export function workAt(points, time) {
    const i=lower(points,time), near=[points[i-1],points[i]].filter(p=>p&&p.rate!==null&&Math.abs(p.time-time)<=600);
    return near.length?near.reduce((a,b)=>Math.abs(b.time-time)<Math.abs(a.time-time)?b:a).rate:null;
}

export function tickSize(range, divisions) {
    const raw = Math.max(1,range / Math.max(1,divisions));
    const scale = 10 ** Math.floor(Math.log10(raw));
    return scale * [1,2,5,10].find(v => scale*v >= raw);
}

export function windowFor(from, length, first, last) {
    const span = Math.max(1,Math.min(last-first,length));
    const left = Math.max(first,Math.min(last-span,from));
    return [left,left+span];
}

function lower(points, t) {
    let a=0, b=points.length;
    while (a<b) {
        const m=Math.floor((a+b)/2);
        if (points[m].time<t) a=m+1;
        else b=m;
    }
    return a;
}

// choosePeriod tells the tab which period button to light: its seconds, 0 for All, null after a zoom or a pan.
// tell gives the tab the line it shows beside the legend and the buttons (Alex, 20 Dec 2026: one line, not two).
export function mountTicketGraph(requestWinner, choosePeriod, tell) {
    const series = new BlockSeries();
    const host = document.createElement('section');
    host.id='pgn-ticket-graph';
    host.hidden=true;
    host.innerHTML = `<style>
      #pgn-ticket-graph{position:absolute;inset:0 0 64px;z-index:10;background:#03141b;
        padding:0 6px;box-sizing:border-box;font:13px "Segoe UI",sans-serif;color:#cfe3e6;user-select:none}
      #pgn-ticket-graph:not([hidden]){display:flex;flex-direction:column}
      #pgn-ticket-graph canvas{width:100%;height:0;flex:1;cursor:crosshair;touch-action:none}
      @media(max-width:720px){#pgn-ticket-graph{font-size:10px}}
      </style>
      <canvas role="img" aria-label="Tickets computed per hour, four-hour average of the tickets settled, and block times"></canvas>`;
    document.body.appendChild(host);
    const canvas=host.querySelector('canvas'), ctx=canvas.getContext('2d');
    let told='';
    // ink: the colour of the best merit the line ends with, when it names one.
    const say=(text,ink='')=>{if(text!==told)tell?.(told=text,ink);};
    let period=7*86400, local=false, from=0, to=1, first=0, last=1;
    let message='Waiting for the verified chain…', hover=null, dragging=null, frame=0;
    let winnerTimer=0, selectedBlock=0;
    // What the legend's switches hide: computed, average, blocks. The scale follows what is shown.
    let hidden=new Set();
    const winners=new Map();
    // Blocks whose Gold beat the best merit of the chain when it was found: height -> merit as shown and its colour
    // in the ranking. The tab sends the whole list; a light node sends none and every block stays gold.
    const records=new Map();
    function focusBlock(height=0) {
        if(height===selectedBlock)return;
        selectedBlock=height;
        clearTimeout(winnerTimer);
        if(!height||!requestWinner||winners.has(height))return;
        const tip=series.tip;
        winnerTimer=setTimeout(()=>{
            if(!host.hidden&&!message&&tip===series.tip&&height===selectedBlock)requestWinner(height,tip);
        },300);
    }
    const hint='Hover the chart or a block · Wheel to zoom · Drag to pan · Double-click for all';
    function preset(seconds) {
        period=seconds;
        [from,to]=windowFor(last-(period||last-first),period||last-first,first,last);
        hover=null;
        repaint();
    }
    function date(t, style) {
        const d=new Date(t*1000);
        const part=name=>d[(local?'get':'getUTC')+name]();
        const pad=n=>String(n).padStart(2,'0');
        const day=pad(part('Date'))+'/'+pad(part('Month')+1);
        const hm=pad(part('Hours'))+':'+pad(part('Minutes'));
        if(style==='full')return day+'/'+part('FullYear')+' '+hm+':'+pad(part('Seconds'))+(local?' local':' UTC');
        if(style==='short')return hm+':'+pad(part('Seconds'));
        if(style==='days')return day;
        if(style==='years')return day+'/'+part('FullYear');
        return style==='hours'?hm:day+' '+hm;
    }
    // A new block arrives (Alex, 24 Dec 2026, choice 25A): time slides one step to the left, the new piece of the
    // curves is drawn at the right edge, then the dot of the block opens. The line above the chart names it at once.
    const Slide=600, Piece=[300,800], Opens=[800,1150], Rings=[800,1600];
    let arrival=null, work=[];
    const part=(at,[a,b])=>Math.max(0,Math.min(1,(at-a)/(b-a))), soft=u=>u*u*(3-2*u);
    function arrives(known,oldLast,before) {
        const calm=window.matchMedia?.('(prefers-reduced-motion: reduce)').matches;
        arrival=known&&last>oldLast&&last<=to&&!dragging&&!host.hidden&&!document.hidden&&!calm?
            {since:performance.now(),known,oldLast,before,painted:-Infinity}:null;
    }
    function repaint(){
        if(!frame&&!host.hidden)frame=requestAnimationFrame(draw);
    }
    function complete() {
        const points=series.points;
        message=points.length?'':'No confirmed blocks yet';
        if(points.length){
            first=points[0].time;
            last=points.at(-1).time;
            if(first===last)first--;
            if(period!==null)preset(period);
            else [from,to]=windowFor(from,to-from,first,last);
        }
        repaint();
    }
    function receive(m) {
        if(m.action==='winner'){
            if(m.tip===series.tip){
                winners.set(m.height,m.label||'Unavailable');
                if(winners.size>128)winners.delete(winners.keys().next().value);
                repaint();
            }
            return;
        }
        if(m.action==='records'){
            records.clear();
            for(const [height,merit,color] of m.records??[])
                if(Number.isInteger(height)&&/^#[0-9a-f]{6}$/i.test(color))records.set(height,{merit:String(merit),color});
            repaint();
            return;
        }
        if(m.action==='work'){
            work=workPoints(m.points);
            repaint();
            return;
        }
        focusBlock();
        switch(m.action) {
        case 'show': arrival=null;host.hidden=false;told='';message='Waiting for the verified chain…';break;
        case 'hide': host.hidden=true;hover=dragging=null;return;
        // The period and time-zone buttons are the wallet's, on the tab's line.
        case 'period': preset(m.seconds);return;
        case 'zone': local=!!m.local;repaint();return;
        case 'curves': hidden=new Set(m.hidden);repaint();return;
        case 'loading': message='Reading confirmed blocks…';break;
        case 'unavailable': message='Ticket history unavailable at this chain head';break;
        case 'cached': complete();return;
        case 'blocks':
            try {
                const known=message?0:series.points.length, oldLast=last, before=[from,to];
                if(series.append(m)){
                    winners.clear();complete();
                    arrives(m.extend?known:0,oldLast,before);
                    return;
                }
                message='Reading confirmed blocks · '+(m.offset+m.blocks.length)+' received';
            } catch { message='Incomplete ticket history'; }
            break;
        }
        repaint();
    }
    const view=()=>[from,to];
    // Alex 19 Dec 2026: the graph uses the whole width, like the scene below it; only the rate labels keep room.
    const left=40, right=6;
    function draw() {
        frame=0;
        const w=canvas.clientWidth, h=canvas.clientHeight, ratio=window.devicePixelRatio || 1;
        if(!w||!h||host.hidden)return;
        const wide=Math.round(w*ratio), tall=Math.round(h*ratio), sized=canvas.width!==wide||canvas.height!==tall;
        const age=arrival?performance.now()-arrival.since:Infinity;
        const idle=message||w<left+right+25||h<50;
        if(age>=Rings[1])arrival=null;
        else if(!idle){
            // Thirty images a second are enough. An image that is not drawn again keeps the one before it: wiped first,
            // the chart was empty one image out of two and flickered (Alex, 25 Dec 2026).
            frame=requestAnimationFrame(draw);
            if(!sized&&age-arrival.painted<30)return;
            arrival.painted=age;
        }
        if(canvas.width!==wide)canvas.width=wide;
        if(canvas.height!==tall)canvas.height=tall;
        ctx.setTransform(ratio,0,0,ratio,0,0);
        ctx.clearRect(0,0,w,h);
        if(idle){say(message||hint);return;}
        const slid=soft(part(age,[0,Slide])), pts=series.points;
        const [from,to]=arrival?arrival.before.map((t,i)=>t+(view()[i]-t)*slid):view();
        const start=lower(pts,from), end=lower(pts,Math.floor(view()[1])+1);
        const shown=name=>!hidden.has(name), rail=h-20, bottom=shown('blocks')?rail-12:rail, top=8, width=w-left-right, duration=to-from;
        const x=t=>left+width*(t-from)/duration;
        let max=0;
        if(shown('average'))for(let i=start;i<end;i++)max=Math.max(max,pts[i].average);
        // One reading on each side of the view, so that the curve reaches both edges.
        const seen=shown('computed')?work.slice(Math.max(0,lower(work,from)-1),lower(work,to)+1):[];
        for(const p of seen)max=Math.max(max,p.rate??0);
        const step=Math.max(1,tickSize(max,Math.floor((bottom-top)/17)));  // whole tickets
        const ceiling=Math.max(step,Math.ceil(max/step)*step);
        const y=n=>bottom-(bottom-top)*n/ceiling;
        const line=(x1,y1,x2,y2,c)=>{
            ctx.strokeStyle=c;ctx.lineWidth=1;
            ctx.beginPath();ctx.moveTo(x1,y1);ctx.lineTo(x2,y2);ctx.stroke();
        };
        const dot=(x,y,r,c)=>{
            ctx.fillStyle=c;
            ctx.beginPath();ctx.arc(x,y,r,0,2*Math.PI);ctx.fill();
        };
        ctx.font='11px "Segoe UI",sans-serif';
        ctx.textAlign='right';
        for(let n=0;n<=ceiling;n+=step){
            line(left,y(n),w-right,y(n),'#143039');
            ctx.fillStyle='#8aa7ab';ctx.fillText(n+'/h',left-6,y(n)+4,left-8);
        }
        const divisions=Math.max(1,Math.floor(width/(duration>=86400?89:65)));
        const dt=[1,2,5,10,15,30,60,120,300,600,900,1800,3600,7200,10800,21600,43200,86400,172800,
                  604800,1209600,2592000].find(v=>v*divisions>=duration)??tickSize(duration,divisions);
        ctx.textAlign='center';
        const style=dt<60?'short':duration<86400?'hours':duration>31536000?'years':dt>=86400?'days':'fullHour';
        let said=-Infinity;
        for(let t=Math.ceil(from/dt)*dt;t<=to;t+=dt){
            line(x(t),top,x(t),rail+4,'#143039');
            const label=date(t,style), half=ctx.measureText(label).width/2;
            ctx.fillStyle='#96afb1';// The bar's reset icon (#rail-home, 20 px at 12 px from the right) sits over the bottom right corner (Alex 21 Dec 2026):
            // a time label never goes under it, nor over the one before it: its line stays, without words.
            const at=Math.max(left+half,Math.min(w-36-half,x(t)));
            if(at-half<said+8)continue;
            ctx.fillText(label,at,h-2);said=at+half;
        }
        // The curves up to the end of the piece being drawn.
        const drawn=soft(part(age,Piece)), edge=arrival?x(arrival.oldLast)+(x(last)-x(arrival.oldLast))*drawn:w;
        const opened=soft(part(age,Opens)), fresh=p=>!!arrival&&p.height>arrival.known;
        ctx.save();
        if(arrival){ctx.beginPath();ctx.rect(0,0,edge+1,h);ctx.clip();}
        const curve=(name,color,weight)=>{
            ctx.beginPath();ctx.lineWidth=weight;ctx.strokeStyle=color;ctx.lineJoin='round';
            for(let i=start;i<end;i++){
                const p=pts[i];
                if(i>start&&p.time-pts[i-1].time>=Window[name])ctx.moveTo(x(p.time),y(p[name]));
                else ctx.lineTo(x(p.time),y(p[name]));
            }
            ctx.stroke();
        };
        ctx.save();ctx.beginPath();ctx.rect(left,0,width,h);ctx.clip();
        ctx.beginPath();ctx.lineWidth=1.8;ctx.strokeStyle='#5fd3a8';ctx.lineJoin='round';
        ctx.lineCap='round';
        let joined=false;
        for(const p of seen){
            if(p.rate===null){joined=false;continue;}
            // A reading alone between two holes is a dot: a round cap on a line of no length.
            if(!joined)ctx.moveTo(x(p.time),y(p.rate));
            ctx.lineTo(x(p.time),y(p.rate));
            joined=true;
        }
        ctx.stroke();ctx.restore();
        let lastDot=-Infinity;
        if(shown('blocks'))for(let i=start;i<end;i++){
            const p=pts[i],px=x(p.time);
            if(px-lastDot<3)continue;
            if(!fresh(p))dot(px,rail,2.6,'#ffd700');// The app's Gold: a block is a Gold's (Alex, 22 Dec 2026), never the grey of a ticket being searched (Robert).
            lastDot=px;
        }
        // The records over the ordinary blocks, each one drawn whatever its neighbours.
        if(records.size&&shown('blocks'))for(let i=start;i<end;i++){
            const record=records.get(pts[i].height);
            if(record&&!fresh(pts[i]))dot(x(pts[i].time),rail,3.2,record.color);
        }
        if(shown('average')){
            curve('average','#06161b',4.5);
            curve('average','#fff',2.2);
        }
        ctx.restore();
        if(arrival&&opened>0&&shown('blocks'))for(let i=start;i<end;i++)if(fresh(pts[i])){
            const px=x(pts[i].time), color=records.get(pts[i].height)?.color??'#ffd700', ring=part(age,Rings);
            dot(px,rail,(records.has(pts[i].height)?3.2:2.6)*opened,color);
            ctx.globalAlpha=.7*(1-ring);
            ctx.strokeStyle=color;ctx.lineWidth=1.4;
            ctx.beginPath();ctx.arc(px,rail,4+ring*12,0,2*Math.PI);ctx.stroke();
            ctx.globalAlpha=1;
        }
        if(end===start+1&&shown('average'))dot(x(pts[start].time),y(pts[start].average),2.2,'#fff');
        if(start===end||dragging){focusBlock();say(start===end?'No block in this interval':hint);return;}
        // Alex 20 Dec 2026: away from the chart, the newest point of the view is shown instead of nothing.
        let index=end-1;
        if(hover){
            const t=from+Math.max(0,Math.min(1,(hover.x-left)/width))*duration;
            index=Math.min(end-1,Math.max(start,lower(pts,t)));
            if(index>start&&t-pts[index-1].time<pts[index].time-t)index--;
        }
        const p=pts[index],computed=shown('computed')?workAt(work,p.time):null,px=x(p.time),onRail=!!hover&&shown('blocks')&&Math.abs(hover.y-rail)<10;
        if(drawn===1||!arrival||hover){
            line(px,top,px,rail+5,'#8aa7ab');
            if(computed!==null)dot(px,y(computed),3,'#5fd3a8');
            if(shown('average'))dot(px,y(p.average),3,'#fff');
        }
        focusBlock(onRail?p.height:0);
        if(onRail)dot(px,rail,4.5,'white');
        const record=records.get(p.height);
        say('Block '+p.height+' · '+date(p.time,'full')+(onRail?
            ' · Tickets settled '+p.count+' · Winner '+(winners.get(p.height)??'…'):
            (computed===null?'':' · Computed '+computed.toFixed(1)+' tickets/h')+(shown('average')?' · Settled, 4 h average '+p.average.toFixed(1)+' tickets/h':''))+
            (record?' · Best merit '+record.merit:''),record?.color);
    }
    const custom=(begin,span)=>{
        if(period!==null)choosePeriod?.(null);
        period=null;
        [from,to]=windowFor(begin,span,first,last);
        repaint();
    };
    canvas.onwheel=e=>{
        if(message)return;
        e.preventDefault();
        const u=Math.max(0,Math.min(1,(e.offsetX-left)/Math.max(1,canvas.clientWidth-left-right)));
        const span=Math.min(last-first,Math.max(1,(to-from)*Math.exp(Math.max(-1,Math.min(1,e.deltaY*.002)))));
        custom(from+u*(to-from-span),span);
    };
    canvas.onpointerdown=e=>{
        if(e.button!==0||message)return;
        canvas.setPointerCapture(e.pointerId);
        dragging={x:e.clientX,from,span:to-from};
    };
    canvas.onpointermove=e=>{
        hover={x:e.offsetX,y:e.offsetY};
        if(dragging)custom(dragging.from+(dragging.x-e.clientX)*dragging.span/
            Math.max(1,canvas.clientWidth-left-right),dragging.span);
        else repaint();
    };
    canvas.onpointerleave=()=>{hover=null;repaint();};
    canvas.onlostpointercapture=canvas.onpointercancel=()=>{dragging=null;repaint();};
    canvas.ondblclick=()=>{preset(0);choosePeriod?.(0);};
    new ResizeObserver(repaint).observe(canvas);
    return {get visible(){return !host.hidden;},receive};
}
