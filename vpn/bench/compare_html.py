"""Build an offline view of the validated matched results."""
from compare_report import summarize
import argparse
import csv
import json
import sys

parser = argparse.ArgumentParser()
parser.add_argument("--aegis", action="store_true", help="label a strict AEGIS-128L supervised run")
args = parser.parse_args()
rows = list(summarize(csv.DictReader(sys.stdin)))
template = """<!doctype html>
<html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fortis VPN · matched Linux trials</title>
<style>
body{font:16px/1.55 system-ui;color:#1c2c39;background:#f4f6f6;margin:0}
main{max-width:1080px;margin:auto;padding:4vw}
small,label{font-weight:650;color:#236359;letter-spacing:.04em}
h1{letter-spacing:-.045em;font-size:clamp(30px,5vw,48px);line-height:1.1;margin:16px 0}
p{max-width:80ch}select{display:block;font:inherit;padding:10px;margin:8px 0 18px;max-width:100%;background:white;border:1px solid #a5bcbc;border-radius:6px}
#charts{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,400px),1fr));gap:14px}
section{background:white;border:1px solid #d5dfde;border-radius:10px;padding:18px}
h2{font-size:18px;margin:0 0 12px}.row{display:grid;grid-template-columns:150px 1fr 70px;align-items:center;font-size:14px;margin:11px 0}
.row div{background:#eff3f3;height:11px}i{display:block;height:100%;background:#4b6784}
b,td{font-variant-numeric:tabular-nums;text-align:right}th,td{padding:9px;white-space:nowrap;border-bottom:1px solid #d2dddd}
th:first-child,td:first-child{text-align:left}table{border-collapse:collapse;width:100%;font-size:14px}
#detail{overflow:auto}footer{font-size:14px;color:#455869}
</style>
<main>
<small>FORTISNET &nbsp; / &nbsp; VPN LAB &nbsp; / &nbsp; __PROFILE__</small>
<h1>FortisWire and kernel WireGuard</h1>
<p>One Linux ARM64 VM, two local endpoints, three trials per workload. FortisWire uses two supervised workers with automatic batching. Historical Balanced and single-packet trials use in-process endpoints.</p>
<label for="test">Select a workload</label>
<select id="test">
<option value="burst-mixed-64">Mixed · 64 packets in flight</option>
<option value="burst-mixed-16">Mixed · 16 packets in flight</option>
<option value="burst-64-64">64 bytes · 64 packets in flight</option>
<option value="burst-1400-64">1,400 bytes · 64 packets in flight</option>
<option value="rtt-64-1">64 bytes · single round trip</option>
<option value="paced-mixed-16">100 Mb/s · evenly paced bursts</option>
<option value="trains-mixed-64">100 Mb/s · 4,096-packet trains</option>
</select>
<p id="note" aria-live="polite"></p><div id="charts"></div>
<h3>Trial ranges and latency</h3><div id="detail"></div>
<footer><p>Bars show medians. Ranges span the three trials. Throughput counts inner IPv4 bytes. Mixed traffic repeats 64, 128, 256, 512, 1,024 and 1,400 bytes. Burst direction alternates. Loopback counters can count grouped headers once. Physical link and Internet usage can differ.</p>
<p>CPU estimates include both endpoints, the generator and kernel work, using guest ticks less background load. RAM is the change in container memory after setup and traffic. It includes runtime overhead and can omit shared kernel memory. Use dedicated hosts for production sizing.</p></footer>
</main>
<script>
const rows=__DATA__;
const names={fortiswire:'FortisWire',wireguard:'WireGuard',balanced:'Fortis Balanced',aes128:'Fortis AES-128',chacha:'Fortis ChaCha'};
const select=document.getElementById('test');
function draw(){
 const data=rows.filter(r=>[r.case,r.size,r.width].join('-')===select.value);
 const kind=data[0].case,lat=kind==='rtt'?'Round trip':'Burst completion';
 const cpu=kind==='burst'||kind==='trains';
 const charts=[['gbps','Throughput · Gb/s',3],['delta_mib','Container RAM increase · MiB',2],
 ['p50_us',lat+' · p50 µs',1],['p99_us',lat+' · p99 µs',1]];
 if(data.every(r=>Number.isFinite(r.lo_extra_pct)))charts.push(['lo_extra_pct','Extra loopback bytes per 100 inner bytes',2]);
 if(cpu)charts.push(['net_cores','Estimated CPU · busy cores',2],['net_cores_per_gbps','Estimated cores per Gb/s',2]);
 document.getElementById('note').textContent=(kind==='rtt'?'Each sample covers two sequential transfers in opposite directions. ': 'Latency covers a whole burst, excluding pacing waits. ')+(cpu?'CPU estimates use guest-wide counters.':'CPU bars omitted because guest ticks undercounted short periods of activity.');
 document.getElementById('charts').innerHTML=charts.map(([k,title,d])=>{
 const max=Math.max(...data.map(r=>r[k]));
 return '<section><h2>'+title+'</h2>'+data.map(r=>'<div class="row">'+names[r.mode]+'<div><i style="width:'+100*r[k]/max+'%;background:'+((r.mode==='balanced'||r.mode==='fortiswire')?'#007769':r.mode==='wireguard'?'#405673':'#90a3b3')+'"></i></div><b>'+r[k].toFixed(d)+'</b></div>').join('')+'</section>';
 }).join('');
 document.getElementById('detail').innerHTML='<table><tr><th>Mode</th><th>Gb/s range</th><th>Packets/s</th><th>p95 µs</th><th>p99 µs range</th><th>Δ MiB range</th></tr>'+data.map(r=>'<tr><td>'+names[r.mode]+'</td><td>'+r.gbps_min.toFixed(3)+' – '+r.gbps_max.toFixed(3)+'</td><td>'+Math.round(r.pps).toLocaleString('en-GB')+'</td><td>'+r.p95_us.toFixed(1)+'</td><td>'+r.p99_us_min.toFixed(1)+' – '+r.p99_us_max.toFixed(1)+'</td><td>'+r.delta_mib_min.toFixed(2)+' – '+r.delta_mib_max.toFixed(2)+'</td></tr>').join('')+'</table>';
}
select.addEventListener('change',draw); draw();
</script></html>"""
if args.aegis and {r["mode"] for r in rows} != {"wireguard", "fortiswire"}:
    parser.error("AEGIS requires a supervised comparison")
template = template.replace("__PROFILE__", "AEGIS-128L · LOOPBACK" if args.aegis else "LINUX")
print(template.replace("__DATA__", json.dumps(rows, separators=(",", ":"))))
