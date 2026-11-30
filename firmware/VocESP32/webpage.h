// The meter's own web page (http://voc-meter.local). Reads /api/voc every few seconds.
#pragma once
static const char PAGE_HTML[] PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>VOC Meter</title>
<style>
body{margin:0;background:#000;color:#fff;font:16px -apple-system,Segoe UI,Roboto,sans-serif}
main{max-width:560px;margin:0 auto;padding:20px}
h1{font-size:20px;margin:0 0 14px}
.card{background:#1c1c1e;border-radius:16px;padding:18px;margin-bottom:14px}
.big{font-size:64px;font-weight:600;line-height:1}
.big small{font-size:28px}
.row{display:flex;justify-content:space-between;align-items:flex-end;gap:12px}
.grey{color:#8e8e93}.small{font-size:13px}
.lvl{font-size:22px;font-weight:700;text-align:right}
canvas{width:100%;height:160px;display:block}
button{background:#0a84ff;color:#fff;border:0;border-radius:20px;padding:10px 18px;font-size:15px;font-weight:600;cursor:pointer}
button.grey{background:#3a3a3c}
input{width:64px;background:#2c2c2e;color:#fff;border:0;border-radius:8px;padding:8px;font-size:15px}
label{margin-right:14px}
#stale{color:#ffcc00;display:none}
</style></head><body><main>
<h1>VOC Meter</h1>
<div class="card" id="main">
 <div class="row">
  <div><div class="big" id="ratio">--<small> x</small></div><div id="sub">clean air</div></div>
  <div><div class="lvl" id="lvl">...</div><div id="idx" style="text-align:right">VOC index ...</div></div>
 </div>
 <div class="small grey" id="status" style="margin-top:10px"></div>
 <div class="small" id="stale">Your saved baseline looks out of date. Set clean air again when the room is aired out.</div>
</div>
<div class="card"><div class="row"><b>Last 3 hours</b><span class="small grey" id="gl"></span></div><canvas id="g"></canvas></div>
<div class="card">
 <b>Clean air baseline</b>
 <p class="small grey">With nothing printing, the room aired out and the meter on for at least an hour, press Set clean air (or hold the BOOT button for 3 seconds). It averages the next 10 minutes.</p>
 <button id="cal">Set clean air</button> <button class="grey" id="auto">Use automatic baseline</button>
 <p class="small grey" id="bl"></p>
</div>
<div class="card">
 <b>Alert levels</b> <span class="small grey">(times clean air)</span><p>
 <label>Yellow at <input id="y" type="number" step="0.1" min="1.1"></label>
 <label>Red at <input id="r" type="number" step="0.1" min="1.2"></label>
 <button id="save">Save</button></p>
</div>
<p class="small grey">Data for other devices: <a style="color:#0a84ff" href="/api/voc">/api/voc</a></p>
</main><script>
const C={0:'#30d158',1:'#ffcc00',2:'#ff453a'},W={0:'Good',1:'Elevated',2:'High'};
let d=null,edited=false;
function dur(s){return s>=3600?Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min':s>=60?Math.ceil(s/60)+' min':s+' s'}
function draw(){
 const c=document.getElementById('g'),k=devicePixelRatio||1,w=c.clientWidth,h=c.clientHeight;
 c.width=w*k;c.height=h*k;const g=c.getContext('2d');g.scale(k,k);g.clearRect(0,0,w,h);
 if(!d)return;const R=d.base,a=R?d.histR:d.histI;
 const Y=v=>R?h-6-(Math.log2(Math.min(8,Math.max(.5,v)))+1)/4*(h-12):h-6-Math.min(500,Math.max(0,v))/500*(h-12);
 const lines=R?[[1,'#48484a','1x'],[d.yellow,'#7a6400',d.yellow+'x'],[d.red,'#7a2420',d.red+'x']]:[[100,'#48484a','100']];
 g.font='11px sans-serif';
 for(const[v,col,t]of lines){g.strokeStyle=col;g.setLineDash([3,3]);g.beginPath();g.moveTo(30,Y(v));g.lineTo(w,Y(v));g.stroke();g.fillStyle='#8e8e93';g.fillText(t,2,Y(v)+4)}
 g.setLineDash([]);g.lineWidth=2;
 for(let i=1;i<a.length;i++){const x0=30+(w-30)*(i-1+360-a.length)/359,x1=30+(w-30)*(i+360-a.length)/359,v=a[i];
  const lv=R?(v>=d.red?2:v>=d.yellow?1:0):(v>250?2:v>150?1:0);g.strokeStyle=C[lv];g.beginPath();g.moveTo(x0,Y(a[i-1]));g.lineTo(x1,Y(v));g.stroke()}
 document.getElementById('gl').textContent=R?'times clean air':'VOC index';
}
async function load(){
 try{d=await (await fetch('/api/voc?hist=1')).json()}catch(e){return}
 const col=C[d.level];
 document.getElementById('ratio').innerHTML=(d.base?(d.ratio>=10?d.ratio.toFixed(0):d.ratio.toFixed(1)):'--')+'<small> x</small>';
 document.getElementById('ratio').style.color=d.base?col:'#8e8e93';
 document.getElementById('sub').textContent=d.base?'clean air':'learning clean air';
 document.getElementById('lvl').textContent=d.sensor?W[d.level]:'Sensor not found';
 document.getElementById('lvl').style.color=d.sensor?col:'#ff453a';
 document.getElementById('idx').textContent='VOC index '+(d.index||'...');
 let s=d.calib?'Calibrating... '+dur(d.calibLeft)+' left':d.warmLeft?'Warming up, '+dur(d.warmLeft)+' left':'';
 document.getElementById('status').textContent=s;
 document.getElementById('stale').style.display=d.stale?'block':'none';
 document.getElementById('cal').textContent=d.calib?'Cancel':'Set clean air';
 document.getElementById('bl').textContent=!d.base?'No baseline yet: it picks the cleanest stretch automatically after the warm-up.':
   (d.manual?'Baseline set by you':'Automatic baseline (cleanest air this week)')+(d.baseAge>=0?', '+(d.baseAge<86400?'today':Math.floor(d.baseAge/86400)+' days ago'):'');
 if(!edited){document.getElementById('y').value=d.yellow;document.getElementById('r').value=d.red}
 draw();
}
async function post(u){await fetch(u,{method:'POST'});edited=false;load()}
document.getElementById('cal').onclick=()=>{if(d&&d.calib)post('/api/calibrate?action=cancel');else if(confirm('Start the 10-minute clean air calibration? Nothing should be printing and the room should be aired out.'))post('/api/calibrate?action=start')};
document.getElementById('auto').onclick=()=>post('/api/calibrate?action=auto');
document.getElementById('save').onclick=()=>post('/api/settings?yellow='+document.getElementById('y').value+'&red='+document.getElementById('r').value);
for(const id of['y','r'])document.getElementById(id).oninput=()=>edited=true;
addEventListener('resize',draw);load();setInterval(load,3000);
</script></body></html>)HTML";
