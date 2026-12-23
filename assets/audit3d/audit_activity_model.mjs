// Presentation model only. The native Core reader must authenticate the chain
// anchor before providing a snapshot. This module never validates an audit,
// creates a reward, signs a message, or infers computation from elapsed time.
const HASH=/^[0-9a-f]{64}$/,STATES=new Set(['assigned','committed','passed','failed']);
const ENTITIES=['michael','helel','boshel','kitabel'];
// The activity feed and Atlas are separate verified reads. Keep an arrived
// constellation visible until its detailed marker can take over; never invent
// a passed Atlas verdict to hide the read latency. Bound this visual hold.
export function canCompleteLanding(job,marker,ageSeconds,preview=false,outside=false){
 if(preview||outside||job?.state!=='passed'||job.reportAudited!==true)return true;
 return (marker?.request===job.request&&marker.stage==='audits_passed')||ageSeconds>=8;
}

export function matchesAtlasActivityAnchor(atlas,activity){
 const anchor=activity?.state;
 return !!atlas&&!!anchor&&HASH.test(anchor.genesis)&&HASH.test(anchor.bestblockhash)
    &&Number.isSafeInteger(anchor.height)&&anchor.height>=0
    &&anchor.genesis===atlas.genesis&&anchor.bestblockhash===atlas.bestblockhash
    &&anchor.height===atlas.height;
}

const STAGES = new Set(['assigned', 'pending_audits', 'audits_assigned', 'audits_passed', 'audit_failed']);
// Stages are never derived here: Horizon computes each report's stage with the
// mapping its ticket table uses (ticketStageForReport) and sends it as report_stages.
export function liveAuditMarkers(atlas, activity) {
 if (!matchesAtlasActivityAnchor(atlas, activity)) return [];
 const represented = new Set((atlas.details ?? []).map(row => row.request));
 const position = value => typeof value === 'string' && /^[1-9][0-9]{0,37}$/.test(value);
 const rows = activity.live_audits?.rows ?? [];
 if (!Array.isArray(rows) || rows.length > 64) return [];
 const markers = [];
 for (const row of rows) {
  if (!HASH.test(row.request_id) || represented.has(row.request_id) || typeof row.audited !== 'boolean'
      || !position(row.start) || !position(row.end) || BigInt(row.start) >= BigInt(row.end)
      || !Array.isArray(row.jobs)) continue;
  const stage = atlas.report_stages?.[row.request_id];
  if (!STAGES.has(stage)) continue;
  markers.push({request:row.request_id, start:row.start, end:row.end, stage});
  represented.add(row.request_id);
 }
 return markers;
}

// The ticket table's own stage for each ticket on its page. It is the last word
// for those tickets, so the rail and the table can never show two stages.
function applyTableStages(atlas, markers) {
 for (const row of atlas?.ticket_stages ?? []) {
  if (!HASH.test(row?.request) || !STAGES.has(row.stage)) continue;
  const native = markers.get(row.request);
  // Committed audits keep their lane but wear the table's blue (Alex, 18 Dec 2026).
  const shade = row.shade === 'audits_committed' || row.shade === 'reserved' ? {shade:row.shade} : {};
  if (native) { const {shade:_old, ...rest} = native; markers.set(row.request, {...rest, stage:row.stage, ...shade}); }
  else if (typeof row.start === 'string' && typeof row.end === 'string')
   markers.set(row.request, {request:row.request, start:row.start, end:row.end, stage:row.stage, ...shade});
 }
 return [...markers.values()];
}

// Merge presentation leases into the matching native ticket, once per request.
// The overlay may move a nonterminal marker between pending and checking;
// it cannot replace a native verdict or promote that marker to passed.
export function auditRailMarkers(atlas, activity) {
 const markers = new Map((atlas?.details ?? []).map(row => [row.request, row]));
 if (!matchesAtlasActivityAnchor(atlas, activity)) return applyTableStages(atlas, markers);
 for (const live of liveAuditMarkers({...atlas, details:[]}, activity)) {
  const native = markers.get(live.request);
  if (!native) { markers.set(live.request, live); continue; }
  if (native.start !== live.start || native.end !== live.end) continue;
  if ((native.stage === 'pending_audits' || native.stage === 'audits_assigned') &&
      (live.stage === 'pending_audits' || live.stage === 'audits_assigned'))
   markers.set(live.request, {...native, stage:live.stage});
 }
 for (const marker of verifiedLandingMarkers(atlas, activity))
  if (!markers.has(marker.request)) markers.set(marker.request, marker);
 return applyTableStages(atlas, markers);
}

export function verifiedLandingMarkers(atlas,activity){
 if(atlas?.details_truncated!==true||activity?.schema!=='PGN_AUDIT_ACTIVITY_V1'
    ||!matchesAtlasActivityAnchor(atlas,activity))return [];
 const anchor=activity.state;
 const position=value=>typeof value==='string'&&/^[1-9][0-9]{0,37}$/.test(value);
 if(!position(atlas.start)||!position(atlas.end))return [];
 const lower=BigInt(atlas.start),upper=BigInt(atlas.end);
 const represented=new Set((atlas.details??[]).map(row=>row.request));
 const markers=[];
 for(const report of activity.audits??[]){
  if(report.audited!==true||!HASH.test(report.request_id)||represented.has(report.request_id)
     ||!position(report.start)||!position(report.end))continue;
  if(!report.jobs?.some(job=>job.state==='passed'&&Number.isInteger(job.passed_height)
      &&job.passed_height>0&&job.passed_height<=anchor.height))continue;
  const first=BigInt(report.start),last=BigInt(report.end),center=(first+last)/2n;
  if(first>=last||center<lower||center>=upper)continue;
  represented.add(report.request_id);
  markers.push({request:report.request_id,start:report.start,end:report.end,stage:'audits_passed'});
 }
 return markers;
}
function require(value,message){if(!value)throw Error(message)}
function actorEntity(script){let hash=2166136261;for(const c of script)hash=Math.imul(hash^c.charCodeAt(0),16777619)>>>0;return ENTITIES[hash%4]}
export class AuditActivityModel{
 constructor({maxEvents=24,maxAgeMs=6000,maxGapMs=15000}={}){
  require(Number.isInteger(maxEvents)&&maxEvents>0&&maxEvents<=64,'Bounded event budget required');this.maxEvents=maxEvents;this.maxAgeMs=maxAgeMs;this.maxGapMs=maxGapMs;this.rows=new Map();this.events=[];this.anchor=null;this.visible=false;this.observedAt=null;this.coalesced=0;this.expired=0;
 }
 observe(view,{now,visible=true,capturedAt=now,reset=false,scope='page'}={}){
  require(Number.isFinite(now)&&Number.isFinite(capturedAt)&&capturedAt<=now+100,'Monotonic observation time required');
  const global=view?.schema==='PGN_AUDIT_ACTIVITY_V1';
  require((global||view?.schema==='PGN_WORK_VIEW_V1')&&Array.isArray(view.audits)&&view.audits.length<=100,'Bounded native audit view required');
  const s=view.state;require(s&&HASH.test(s.genesis)&&HASH.test(s.bestblockhash)&&Number.isInteger(s.height)&&s.height>=0,'Native chain identity required');
  if(global){
   scope='global-active';require(view.scope==='global_counts_with_bounded_public_job_rows'&&typeof view.rebase==='boolean'&&typeof view.truncated==='boolean','Explicit global projection contract required');
   require(view.totals&&['active_reports','active_jobs','recent_reports','passed_audits_since_height','selected_active_reports','selected_recent_reports'].every(k=>Number.isSafeInteger(view.totals[k])&&view.totals[k]>=0),'Exact nonnegative global counts required');
  }
  require(scope==='page'||scope==='global-active','Explicit feed coverage required');
  const next=new Map(),requests=new Set();
  const liveSample=view.live_audits;
  if(liveSample!==undefined)require(global&&typeof liveSample.truncated==='boolean'&&Array.isArray(liveSample.rows)&&liveSample.rows.length<=64,'Bounded gateway audit sample required');
  for(const [reports,live] of [[view.audits,false],[liveSample?.rows??[],true]])for(const report of reports){
   require(HASH.test(report.request_id)&&!requests.has(report.request_id)&&typeof report.audited==='boolean'&&Array.isArray(report.jobs)&&report.jobs.length<=2,'Invalid native report identity');requests.add(report.request_id);
   const slots=new Set();
   for(const job of report.jobs){
    require((job.slot===0||job.slot===1)&&!slots.has(job.slot)&&Number.isInteger(job.attempt)&&job.attempt>=0&&STATES.has(job.state)&&typeof job.actor==='string'&&/^[0-9a-f]{2,8192}$/.test(job.actor)&&job.actor.length%2===0,'Invalid native audit job');slots.add(job.slot);
    if(job.passed_height!==undefined)require(Number.isInteger(job.passed_height)&&job.passed_height>0&&job.passed_height<=s.height,'Accepted audit height required');
    if(live){
     const receipt=report.audited&&report.jobs.length===2&&job.state==='passed'&&job.expired===false&&job.lease_deadline===undefined;
     const lease=!report.audited&&(job.state==='assigned'||job.state==='committed')&&Number.isSafeInteger(job.lease_deadline)&&job.lease_deadline>0;
     require((receipt||lease)&&job.passed_height===undefined,'Invalid gateway audit lease or receipt');
    }
    const key=report.request_id+':'+job.slot,row={request:report.request_id,slot:job.slot,attempt:job.attempt,actor:job.actor,state:job.state,issued:Number.isInteger(job.issued)?job.issued:null,passedHeight:job.passed_height??null,expired:job.expired===true,reportAudited:report.audited,entity:actorEntity(job.actor),start:report.start??null,end:report.end??null,live};
    row.revision=[row.attempt,row.actor,row.state,row.expired,live?job.lease_deadline:''].join(':');next.set(key,row);
   }
  }
  const stale=now-capturedAt>this.maxGapMs,changedEpoch=this.anchor&&(this.anchor.genesis!==s.genesis||s.height<this.anchor.height||(s.height===this.anchor.height&&s.bestblockhash!==this.anchor.hash)),gap=this.observedAt!==null&&now-this.observedAt>this.maxGapMs;
  const readerKey=[scope,view.kind??'',view.offset??0,view.limit??100].join(':');
  // At genesis the native cursor is zero on every poll. A second observation
  // of the same anchor can still contain real off-chain transitions.
  const nativeRebase=view.rebase===true&&(!this.anchor||this.anchor.hash!==s.bestblockhash);
  const rebase=reset||nativeRebase||!this.anchor||changedEpoch||gap||!visible||!this.visible||stale||readerKey!==this.readerKey;
  // Re-entering a hidden tab establishes the present. Historical differences
  // are never replayed as a burst of invented current network activity.
  if(rebase)this.events=[];
  else for(const[key,row]of next){
   const prior=this.rows.get(key);if(prior?.revision===row.revision)continue;
   if(prior?.live&&prior.state==='passed'&&!row.live&&row.state==='passed')continue;
   if(!prior&&!row.live&&Math.max(row.issued??0,row.passedHeight??0)<=this.anchor.height)continue;
   const event={...row,before:prior?.state??null,at:now,kind:row.expired?'lease-expired':row.state};
   // A packet disappears from a page when paging/filtering; absence is not a
   // passed result and never generates a return or reward animation.
   if(this.events.length>=this.maxEvents){this.events.shift();this.coalesced++}this.events.push(event);
  }
  this.rows=next;this.anchor={genesis:s.genesis,hash:s.bestblockhash,height:s.height};this.visible=visible;this.observedAt=now;this.scope=scope;this.readerKey=readerKey;this.stale=stale;this.totals=global?{...view.totals}:null;this.truncated=global?view.truncated:null;this.rebased=rebase;this.prune(now);
  return this.snapshot();
 }
 prune(now){const old=this.events.length;this.events=this.events.filter(e=>now-e.at<=this.maxAgeMs);this.expired+=old-this.events.length;}
 take(now,limit=4){require(Number.isInteger(limit)&&limit>=0&&limit<=4,'At most four simultaneous arrivals');this.prune(now);return this.events.splice(0,limit)}
 suspend(){this.visible=false;this.events=[];}
 snapshot(){return{anchor:this.anchor,scope:this.scope,stale:this.stale,rebased:this.rebased,totals:this.totals,truncated:this.truncated,queued:this.events.length,coalesced:this.coalesced,expired:this.expired,active:[...this.rows.values()].filter(r=>!r.expired&&(r.state==='assigned'||r.state==='committed'))}}
}
