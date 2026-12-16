// Network / Tickets + audits. Approved v3.2, with block timestamps in seconds.
// Only finalized ledger rows contribute. An absent block is never a zero.
export function rates(blocks) {
    const points = blocks.map(([time, count], i) => ({time, count, height: i + 1}));
    points.sort((a,b) => a.time - b.time || a.height - b.height);
    let hour = 0, twoHours = 0, total = 0, sum = 0;
    for (let i = 0; i < points.length; i++) {
        const p = points[i];
        total += p.count;
        while (p.time - points[hour].time >= 3600) total -= points[hour++].count;
        p.rate = total;
        sum += total;
        while (p.time - points[twoHours].time >= 7200) sum -= points[twoHours++].rate;
        p.average = sum / (i + 1 - twoHours);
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
        p.rows.push(...blocks);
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

export function mountTicketGraph(requestWinner) {
    const series = new BlockSeries();
    const host = document.createElement('section');
    host.id='pgn-ticket-graph';
    host.hidden=true;
    host.innerHTML = `<style>
      #pgn-ticket-graph{position:absolute;inset:0 0 64px;z-index:10;background:#03141b;
        padding:0 26px;box-sizing:border-box;font:13px "Segoe UI",sans-serif;color:#cfe3e6;user-select:none}
      #pgn-ticket-graph:not([hidden]){display:flex;flex-direction:column}
      #pgn-ticket-graph .bar,#pgn-ticket-graph .keys,#pgn-ticket-graph .choices{display:flex;align-items:center;gap:6px}
      #pgn-ticket-graph .bar{justify-content:space-between;flex-wrap:wrap}
      #pgn-ticket-graph .keys{gap:14px}
      #pgn-ticket-graph button{cursor:pointer;background:transparent;border:1px solid #285159;
        border-radius:12px;padding:2px 9px;color:#a6c1c3;font:inherit}
      #pgn-ticket-graph button:hover{border-color:#9fd8cf}
      #pgn-ticket-graph button[aria-pressed=true]{color:#e8fffb;background:#123d3d;border-color:#5fd3a8}
      #pgn-ticket-graph canvas{width:100%;height:0;flex:1;cursor:crosshair;touch-action:none}
      #pgn-ticket-graph output{display:block;color:#e8f4f2;margin:4px 0;padding:3px 10px;line-height:18px;
        background:#0c2a2c;border:1px solid #2c6b66;border-radius:6px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
      @media(max-width:720px){#pgn-ticket-graph{font-size:10px}#pgn-ticket-graph .keys{gap:6px}
        #pgn-ticket-graph button{padding:1px 5px}}
      </style><div class="bar"><div class="keys">
      <span style="color:#5fd3a8">— Tickets settled per hour</span><span style="color:white">━ 2 h average</span>
      <span style="color:#9fb3b6">● Blocks</span></div>
      <div class="choices" aria-label="Period"></div><div class="choices" aria-label="Time zone"></div></div>
      <output></output>
      <canvas role="img" aria-label="Tickets settled per hour, two-hour average and block times"></canvas>`;
    document.body.appendChild(host);
    const canvas=host.querySelector('canvas'), ctx=canvas.getContext('2d');
    const info=host.querySelector('output');
    const [periods,zones]=host.querySelectorAll('.choices');
    let period=7*86400, local=false, from=0, to=1, first=0, last=1;
    let message='Waiting for the verified chain…', hover=null, dragging=null, frame=0;
    let winnerTimer=0, selectedBlock=0;
    const winners=new Map();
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
    function choices(container, items, selected, update) {
        for(const [label,value] of items){
            const button=document.createElement('button');
            button.textContent=label;
            button.type='button';
            button.setAttribute('aria-pressed',String(value===selected));
            button.onclick=()=>{
                for(const other of container.children)other.setAttribute('aria-pressed',String(button===other));
                update(value);
            };
            container.appendChild(button);
        }
    }
    function preset(seconds) {
        period=seconds;
        [from,to]=windowFor(last-(period||last-first),period||last-first,first,last);
        hover=null;
        repaint();
    }
    choices(periods,[['1 h',3600],['24 h',86400],['7 d',604800],['All',0]],period,preset);
    choices(zones,[['UTC',false],['Local',true]],local,value=>{local=value;repaint();});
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
        focusBlock();
        switch(m.action) {
        case 'show': host.hidden=false;message='Waiting for the verified chain…';break;
        case 'hide': host.hidden=true;hover=dragging=null;return;
        case 'loading': message='Reading confirmed blocks…';break;
        case 'unavailable': message='Ticket history unavailable at this chain head';break;
        case 'cached': complete();return;
        case 'blocks':
            try {
                if(series.append(m)){winners.clear();complete();return;}
                message='Reading confirmed blocks · '+(m.offset+m.blocks.length)+' received';
            } catch { message='Incomplete ticket history'; }
            break;
        }
        repaint();
    }
    const left=64, right=39;
    function draw() {
        frame=0;
        const w=canvas.clientWidth, h=canvas.clientHeight, ratio=window.devicePixelRatio || 1;
        if(!w||!h||host.hidden)return;
        if(canvas.width!==Math.round(w*ratio))canvas.width=Math.round(w*ratio);
        if(canvas.height!==Math.round(h*ratio))canvas.height=Math.round(h*ratio);
        ctx.setTransform(ratio,0,0,ratio,0,0);
        ctx.clearRect(0,0,w,h);
        info.textContent=message||hint;
        if(message||w<left+right+25||h<50)return;
        const pts=series.points, start=lower(pts,from), end=lower(pts,Math.floor(to)+1);
        const rail=h-20, bottom=rail-12, top=8, width=w-left-right, duration=to-from;
        const x=t=>left+width*(t-from)/duration;
        let max=0;
        for(let i=start;i<end;i++)max=Math.max(max,pts[i].rate,pts[i].average);
        if(start===end)info.textContent='No block in this interval';
        const step=tickSize(max,Math.floor((bottom-top)/17));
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
        for(let t=Math.ceil(from/dt)*dt;t<=to;t+=dt){
            line(x(t),top,x(t),rail+4,'#143039');
            ctx.fillStyle='#96afb1';ctx.fillText(date(t,style),Math.min(w-right,x(t)),h-2);
        }
        const curve=(name,color,weight)=>{
            ctx.beginPath();ctx.lineWidth=weight;ctx.strokeStyle=color;ctx.lineJoin='round';
            for(let i=start;i<end;i++){
                const p=pts[i];
                ctx.lineTo(x(p.time),y(p[name]));
            }
            ctx.stroke();
        };
        curve('rate','#5fd3a899',1);
        let lastDot=-Infinity;
        for(let i=start;i<end;i++){
            const p=pts[i],px=x(p.time);
            if(px-lastDot<3)continue;
            dot(px,y(p.rate),1.6,'#5fd3a8');
            dot(px,rail,2.6,'#9fb3b6');
            lastDot=px;
        }
        curve('average','#06161b',4.5);
        curve('average','#fff',2.2);
        if(end===start+1)dot(x(pts[start].time),y(pts[start].average),2.2,'#fff');
        if(!hover||start===end||dragging){focusBlock();return;}
        const t=from+Math.max(0,Math.min(1,(hover.x-left)/width))*duration;
        let index=Math.min(end-1,Math.max(start,lower(pts,t)));
        if(index>start&&t-pts[index-1].time<pts[index].time-t)index--;
        const p=pts[index],px=x(p.time),onRail=Math.abs(hover.y-rail)<10;
        line(px,top,px,rail+5,'#8aa7ab');
        dot(px,y(p.rate),3,'#5fd3a8');dot(px,y(p.average),3,'#fff');
        focusBlock(onRail?p.height:0);
        if(onRail)dot(px,rail,4.5,'white');
        info.textContent='Block '+p.height+' · '+date(p.time,'full')+(onRail?
            ' · Tickets settled '+p.count+' · Winner '+(winners.get(p.height)??'…'):
            ' · Rate '+p.rate+' tickets/h · 2 h average '+p.average.toFixed(1)+' tickets/h');
    }
    const custom=(begin,span)=>{
        period=null;
        for(const b of periods.children)b.setAttribute('aria-pressed','false');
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
    canvas.ondblclick=()=>periods.lastElementChild.click();
    new ResizeObserver(repaint).observe(canvas);
    return {get visible(){return !host.hidden;},receive};
}
