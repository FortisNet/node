R"FOBS(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Diagnostics • FortisNet Node</title>
<style>
:root{color-scheme:dark;font:15px/1.5 system-ui;background:#060d13;color:#eef9ff;--accent:#49dec6;--muted:#a0b9c8;--border:#253847}
*{box-sizing:border-box}body{margin:0}main{max-width:1220px;margin:auto;padding:25px clamp(15px,4vw,52px)}
header,nav,.row{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}
header{padding-bottom:20px;border-bottom:1px solid var(--border)}a{color:var(--accent);text-underline-offset:4px}
nav{justify-content:start}nav a{text-decoration:none;color:var(--muted)}nav [aria-current]{color:white;border-bottom:2px solid var(--accent)}
h1{letter-spacing:-.04em;font-weight:560;font-size:clamp(30px,4vw,46px);margin:22px 0 4px}
h2{font-size:20px;font-weight:520;margin:22px 0 10px}p,small,footer,output{color:var(--muted)}
select,button{color:inherit;background:#10202d;border:1px solid #435868;border-radius:7px;padding:9px 12px;font:inherit}
button{cursor:pointer}button:disabled{opacity:.5;cursor:default}#controls{margin:18px 0}
.grid{display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(min(300px,100%),1fr))}
article{background:#0d1b26;border:1px solid var(--border);border-radius:13px;padding:16px;min-width:0}
h3{font-size:14px;font-weight:500;margin:0}strong{font-size:23px;font-weight:550;font-variant-numeric:tabular-nums}
small{font-size:13px}svg{display:block;width:100%;height:72px;cursor:crosshair;margin:12px 0}
output{font-size:12px;font-variant-numeric:tabular-nums}footer{padding:24px 0}#warning{color:#ffc582}
:focus-visible{outline:2px solid var(--accent);outline-offset:2px}
</style>
<main><header><a href="/dashboard">← Node dashboard</a><nav><a href="/dashboard/host">Host</a><a href="/dashboard/vpn">VPN</a><a id="api" href="/observations.json">JSON ↗</a></nav></header>
<h1 id="heading"></h1>
<details style="margin:14px 0"><summary style="cursor:pointer;color:var(--accent)">Recorder health</summary>
<p id="recorder">Waiting for the recorder…</p>
<small>Coverage is since recorder start. Retry and error counts can survive restarts. History dates refer to five-minute rows. Page writes exclude checkpoints, retention and filesystem overhead.</small></details><div id="status" role="status">Loading host observations…</div>
<nav id="controls"><select id="step" aria-label="Sample interval"><option value="5">5 seconds</option><option value="60">1 minute</option><option value="300">5 minutes</option><option value="3600">1 hour</option><option value="86400">1 day</option></select><button id="older">← Older</button><button id="newer">Newer →</button><button id="pause">Pause</button></nav>
<p id="warning"></p><div id="charts"></div>
<footer>Times are UTC. 100 basis points (bp) equal 1%. Each card shows the last recorded interval and the highest value in view. Point to a chart or use the arrow keys. Gaps are unknown. Rates and gauges use sample averages. Events are totals per interval. CPU excludes wait and steal. NIC rates include management traffic. TCP and UDP counters refer to the host stack and do not inspect customer packets. Overlapping errors are not additive.</footer></main>
<script>
'use strict';
const $=id=>document.getElementById(id),vpn=location.pathname.endsWith('/vpn');
document.querySelector('nav a[href="'+location.pathname+'"]').setAttribute('aria-current','page');
$('heading').textContent=vpn?'VPN diagnostics':'Host diagnostics';
const groups=[
 ['Sessions and capacity',[[29,'Connected tunnels'],[36,'Peak tunnels'],[44,'Paid'],[45,'Free'],[46,'Dedicated'],[47,'Unclassified'],[48,'Handshakes pending'],[32,'Admission limit'],[33,'Drain flag'],[53,'Gateway worker CPU','%'],[54,'Opened'],[55,'Replaced'],[56,'Retired'],[57,'Adapter activation failures'],[58,'Session I/O failures']]],
 ['Monitor',[[43,'Exit ready flag'],[30,'Round trip','ms'],[49,'Probe bursts'],[50,'Unanswered probes'],[-1,'Probe loss','%']]],
 ['Worker and monitor',[[73,"TUN RX bytes"],[74,"TUN TX bytes"],[75,"TUN RX packets"],[76,"TUN TX packets"],[83,"Minimum limit"],[84,"Ready seconds"],[85,"Drain seconds"],[86,"Known exit seconds"],[91,"RTT \u226410 ms"],[92,"RTT 11\u201325 ms"],[93,"RTT 26\u201350 ms"],[94,"RTT 51\u2013100 ms"],[95,"RTT 101\u2013250 ms"],[96,"RTT above 250 ms"],[97,"RTT change ms"],[102,"Worker peak KiB"],[103,"Handshake failures"],[104,"Handshake mean ms"],[107,"Worker age seconds"],[108,"Signed checkpoint age seconds"],[109,"Inbound policy rejects"],[110,"Outbound policy rejects"],[111,"Oversized packets"],[112,"Authorization ended"],[113,"Peer requested close"],[114,"Handshake \u226450 ms"],[115,"Handshake 51\u2013100 ms"],[116,"Handshake 101\u2013250 ms"],[117,"Handshake 251\u2013500 ms"],[118,"Handshake 501\u20131000 ms"],[119,"Handshake above 1 second"]]],
 ['Host and collector',[[59,"CPU busy (bp)"],[60,"CPU steal (bp)"],[61,"Soft IRQ (bp)"],[62,"CPU pressure 10s (bp)"],[63,"RAM pressure 10s (bp)"],[64,"I/O pressure 10s (bp)"],[65,"Tracked connections"],[66,"Conntrack limit"],[67,"File handles"],[68,"Handle ceiling"],[69,"Socket pages"],[70,"TCP timeouts"],[71,"Kernel backlog drops"],[72,"Softnet budget hits"],[77,"Peak RX kbps"],[78,"Peak TX kbps"],[79,"Peak RX pps"],[80,"Peak TX pps"],[81,"Peak core %"],[82,"Peak RAM %"],[87,"Missed seconds"],[88,"Counter resets"],[89,"Failed writes"],[90,"Recorder starts"],[98,"Disk free MiB"],[99,"Read time ms"],[100,"Write time ms"],[101,"Uptime seconds"],[105,"Sample CPU \u00b5s"],[106,"Clock offset \u00b5s"]]],
 ['Processor and memory',[[1,'CPU','%'],[52,'Busiest core','%'],[34,'Peak CPU','%'],[2,'CPU steal','%'],[35,'Peak steal','%'],[3,'I/O wait','%'],[4,'Memory used','%'],[5,'Memory available','MiB'],[42,'Physical memory','MiB'],[6,'Swap used','MiB'],[27,'Out-of-memory kills'],[41,'Runnable tasks'],[40,'Context switches']]],
 ['Host network',[[7,'Inbound','kbps'],[8,'Outbound','kbps'],[9,'Receive rate','pps'],[10,'Send rate','pps'],[11,'RX errors'],[12,'TX errors'],[13,'RX drops'],[14,'TX drops']]],
 ['UDP',[[20,'Received datagrams'],[21,'Sent datagrams'],[22,'Input errors'],[23,'No listener'],[24,'Receive buffer errors'],[25,'Send buffer errors'],[26,'Checksum errors']]],
 ['TCP',[[37,'Received segments'],[38,'Sent segments'],[39,'Established sockets'],[15,'Retransmitted segments'],[16,'Failed opens'],[17,'Established resets'],[18,'Listen drops'],[19,'Listen overflows']]]];
const stamp=t=>new Date(t*1000).toISOString().slice(0,19).replace('T',' '),fmt=n=>n==null?'—':n.toLocaleString('en',{maximumFractionDigits:2});
const pages={5:13,60:49,300:73,3600:7,86400:2};
let age=0,step=5,paused=false,request=0;
function chart(grid,[key,title,unit=''],rows,color){
 const vals=rows.map(r=>key===-1?(r[49]>0&&r[50]!=null?100*r[50]/(3*r[49]):null):r[key]);
 const nums=vals.filter(Number.isFinite),peak=nums.length?Math.max(...nums):null,span=Math.max(step,rows.at(-1)[0]-rows[0][0]);
 let path='',prev=0,dots='';
 const x=i=>300*(rows[i][0]-rows[0][0])/span;
 vals.forEach((v,i)=>{
  if(v==null)return;
  const y=68-63*v/Math.max(peak,1);
  path+=(rows[i][0]-prev===step?'L':'M')+x(i)+' '+y;
  if(rows[i][0]-prev!==step)dots+='<circle cx="'+x(i)+'" cy="'+y+'" r="2" fill="'+color+'"/>';
  prev=rows[i][0];
 });
 const card=document.createElement('article');
 card.innerHTML='<div class="row"><h3>'+title+'</h3><strong>'+fmt(vals.at(-1))+' <small>'+unit+'</small></strong></div><svg viewBox="0 0 300 72" preserveAspectRatio="none" tabindex="0" aria-label="'+title+' history"><path stroke="#233a48" d="M0 5H300M0 36H300M0 68H300"/><path stroke="'+color+'" stroke-width="1.8" fill="none" d="'+path+'"/>'+dots+'<line y2="72" stroke="#fff" opacity="0"/></svg><output></output>';
 let i=rows.length-1;
 const svg=card.querySelector('svg'),out=card.querySelector('output'),line=card.querySelector('line');
 function reset(){line.setAttribute('opacity',0);out.textContent=nums.length?'Peak '+fmt(peak)+' '+unit+'   ·   '+nums.length+' readings':'No reading'}
 function move(j){i=Math.max(0,Math.min(j,rows.length-1));line.setAttribute('x1',x(i));line.setAttribute('x2',x(i));line.setAttribute('opacity',.75);out.textContent=stamp(rows[i][0])+'  ·  '+fmt(vals[i])+' '+unit}
 svg.onpointermove=e=>{const b=svg.getBoundingClientRect(),px=(e.clientX-b.left)*300/b.width;move(rows.reduce((a,_,j)=>Math.abs(x(j)-px)<Math.abs(x(a)-px)?j:a,0))};
 svg.onpointerleave=svg.onblur=reset;
 svg.onkeydown=e=>{if(['ArrowLeft','ArrowRight'].includes(e.key)){e.preventDefault();move(i+(e.key==='ArrowLeft'?-1:1))}};
 reset();grid.append(card);
}
function draw(rows){
 $('charts').replaceChildren();
 if(!rows.length){$('status').textContent='No observations in this period.';return}
 const last=rows.at(-1),delayed=!age && Date.now()/1000-last[0]>step*2+20;
 $('status').textContent=stamp(rows[0][0])+' – '+stamp(last[0])+' UTC'+(delayed?' · Delayed':'')+' · '+rows.length+' intervals';
 const alerts=[];
 if(vpn){
  if(last[28]===0)alerts.push('VPN disabled at last reading.');
  else if(last[43]!==1)alerts.push('No recent successful exit check.');
  if(last[33]===1)alerts.push('Gateway draining.');
  if(last[50]>0)alerts.push('Missed probes.');
  alerts.push('Tunnels can include standbys. Class counts describe current associations, not unique people. Missing classes stay blank.');
 }
 if(last[35]>=2)alerts.push('Elevated CPU steal.');
 if(last[4]>=85)alerts.push('Low available memory.');
 if([13,14,18,19,24,25,27].some(k=>last[k]>0))alerts.push('Review drops or resource pressure.');
 $('warning').textContent=alerts.join(' ');
 for(const [idx,[title,items]] of groups.entries()){
  if(idx<3&&(!vpn||!rows.some(r=>r[28]===1)))continue;
  const h=document.createElement('h2'),grid=document.createElement('div');
  h.textContent=title;grid.className='grid';$('charts').append(h,grid);
  for(const item of items)chart(grid,item,rows,['#5ce8ca','#ffbf73','#84bcff','#bea2ff','#84bcff','#5ce8ca','#ffbf73','#bea2ff'][idx]);
 }
}
async function health(seq){
 let text='Recorder health unavailable.';
 try{
  const response=await fetch('/observations.json?health=1',{cache:'no-store',signal:AbortSignal.timeout(8000)});
  const h=await response.json();
  if(response.ok&&h.version===1){
   const date=t=>t?new Date(t*1000).toISOString().slice(0,19).replace('T',' ')+' UTC':'—';
   const mb=n=>(n/1e6).toFixed(2)+' MB';
   const coverage=h.samples+h.missing?(100*h.samples/(h.samples+h.missing)).toFixed(2)+'%':'—';
   const state=h.holdover?'Recording using elapsed time':!h.trusted?'Uncertain clock · recording separately':Math.abs(Date.now()/1000-h.time)>120?'Delayed':'Clock synchronized';
   text=[state+' · '+date(h.time),h.corrections+' clock corrections',h.expiryPaused?'History expiry paused':'Normal retention',
    (h.isolated??0)+' isolated samples',
    mb(h.bytes)+' of '+mb(h.budget)+' · '+h.pages+' pages',
    date(h.oldest)+' to '+date(h.newest),coverage+' coverage · '+h.missing+' missing samples',
    h.errors+' errors · '+h.retried+' successful retries · '+h.pending+' pending · '+h.discarded+' discarded',
    h.recovered+' damaged or future pages repaired',
    h.dailyPageBytes>=0?mb(h.dailyPageBytes)+' estimated page writes per day':'Estimating daily writes'].join(' · ');
  }
 }catch{}
 if(seq===request)$('recorder').textContent=text;
}
async function load(clear=false){
 const seq=++request;
 void health(seq);
 if(clear){$('charts').replaceChildren();$('warning').textContent='';$('status').textContent='Loading…'}
 $('newer').disabled=!age;$('older').disabled=age>=pages[step]-2;
 const url=n=>'/observations.json?step='+step+'&page='+n;
 $('api').href=url(age);
 try{
  const sets=await Promise.all([age+1,age].map(async n=>{
   const res=await fetch(url(n),{cache:'no-store',signal:AbortSignal.timeout(8000)});
   if(!res.ok)throw Error();
   return res.json();
  }));
  if(seq!==request)return;
  if(sets[0].generation+1!==sets[1].generation||sets.some(s=>s.version!==1||s.step!==step||!Array.isArray(s.points)||s.points.length>120||!s.points.every(r=>Array.isArray(r)&&(r.length===52||r.length===59||r.length===120)&&Number.isSafeInteger(r[0])&&r.every(v=>v===null||Number.isFinite(v)))))throw Error();
  draw(sets.flatMap(s=>s.points));
 }catch{if(seq===request)$('status').textContent='Report unavailable. Any visible charts are from the last successful refresh.'}
}
$('step').onchange=e=>{step=Number(e.target.value);age=0;load(true)};
$('older').onclick=()=>{age++;load(true)};
$('newer').onclick=()=>{age--;load(true)};
$('pause').onclick=()=>{paused=!paused;$('pause').textContent=paused?'Resume':'Pause';if(!paused)load()};
setInterval(()=>{if(!document.hidden&&!paused&&!age&&!$('charts').contains(document.activeElement))load()},10000);
load();
</script></html>)FOBS"
