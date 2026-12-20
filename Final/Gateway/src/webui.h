// =====================================================================
//  SMS gateway web UI (one page, served from flash on Wi-Fi and Ethernet).
//  Polls /api/latest every 3 s; buttons call /api/cmd?node=<id>&c=<command>.
//  Node panels are built once and only their values are updated, so typed
//  inputs and opened sections stay as they are.
// =====================================================================
#pragma once
#include <pgmspace.h>

static const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Soil Health Gateway</title>
<style>
:root{--bg:#0f172a;--card:#1e293b;--line:#334155;--mut:#94a3b8;--txt:#e2e8f0;--acc:#2563eb}
*{box-sizing:border-box}body{margin:0;font:14px system-ui,sans-serif;background:var(--bg);color:var(--txt)}
.w{max-width:1100px;margin:auto;padding:14px}h1{font-size:1.25rem;margin:0}
h2{font-size:1rem;margin:0 0 8px}h3{font-size:.85rem;margin:12px 0 6px;color:var(--mut)}
.sub{color:var(--mut);font-size:.82rem;margin:4px 0 12px}
.c{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin-bottom:12px}
.g{display:grid;grid-template-columns:repeat(auto-fit,minmax(270px,1fr));gap:12px}.g .c{margin:0}
table{width:100%;border-collapse:collapse}td,th{padding:4px 6px;border-bottom:1px solid var(--line);text-align:left}
th{color:var(--mut);font-size:.72rem;text-transform:uppercase}td.v{text-align:right;white-space:nowrap}
b[data-x]{font-variant-numeric:tabular-nums}.k{color:var(--mut)}.u{color:var(--mut);font-size:.8em}
button{background:var(--acc);color:#fff;border:0;border-radius:6px;padding:6px 10px;margin:2px;cursor:pointer;font-size:.82rem}
button.s{background:#475569}button.d{background:#b91c1c}button:disabled{opacity:.35;cursor:not-allowed}
input,select{background:#0b1222;color:var(--txt);border:1px solid var(--line);border-radius:6px;padding:5px;width:86px}
#tabs button{background:#334155}#tabs button.on{background:var(--acc)}
.b{display:inline-block;padding:2px 8px;border-radius:99px;font-size:.75rem;font-weight:600;vertical-align:middle}
.live{background:#065f46;color:#a7f3d0}.sl{background:#334155}.off{background:#7f1d1d}
.al{padding:8px 10px;border-radius:8px;margin-bottom:6px}.cr{background:#7f1d1d;border:1px solid #ef4444}.wa{background:#451a03;border:1px solid #f59e0b}
details{border:1px solid var(--line);border-radius:8px;padding:6px 10px;margin-bottom:8px}summary{cursor:pointer;font-weight:600;padding:2px 0}
ol{margin:6px 0;padding-left:20px;color:#cbd5e1}li{margin:3px 0}
.note{background:#1e3a8a44;border:1px solid #1e40af;border-radius:8px;padding:8px;margin:8px 0;font-size:.85rem}
.res{font-family:ui-monospace,monospace;font-size:.82rem;margin-top:4px}
.mono{font-family:ui-monospace,monospace;font-size:.72rem;word-break:break-all}
.okc{color:#6ee7b7}.badc{color:#fca5a5}
.big{font-size:2.4rem;font-weight:700;line-height:1}.adv{padding:6px 8px;border-radius:6px;margin:4px 0;background:#1e3a8a55;border:1px solid #3b82f6}
.bar{height:6px;background:#334155;border-radius:3px;overflow:hidden}.bar i{display:block;height:100%;background:#22c55e}
#toast{position:fixed;bottom:16px;left:50%;transform:translateX(-50%);padding:8px 14px;border-radius:8px;display:none;z-index:9}
</style></head><body><div class="w">
<h1>Soil Health Gateway</h1><div class="sub" id="st">connecting…</div>
<div id="al"></div>
<div id="tabs"></div>
<div id="panels"></div>
<div class="c" id="gw"></div>
<div class="c" id="wifi"><h2>Internet Wi-Fi <span class="k" id="wst"></span></h2>
<p class="k" style="margin:0 0 8px">The router the gateway uses to send data to the website. Saved in the gateway and used again after a restart. 2.4 GHz networks only.</p>
<div style="display:flex;flex-wrap:wrap;gap:6px;align-items:center">
<input id="wssid" list="wnets" placeholder="Network name" maxlength="32" style="width:190px" autocomplete="off"><datalist id="wnets"></datalist>
<button class="s" id="wscan" onclick="wscan()">Scan</button>
<input id="wpass" type="password" placeholder="Password" maxlength="63" style="width:170px" autocomplete="new-password">
<label class="k"><input type="checkbox" style="width:auto" onchange="$('wpass').type=this.checked?'text':'password'"> show</label>
<button onclick="wsave()">Save and connect</button>
<button class="d" onclick="wforget()">Forget</button>
</div><div class="k" id="wlist" style="margin-top:6px"></div></div>
<div class="c"><h2>Recent packets</h2><div style="overflow-x:auto"><table id="hist"></table></div></div>
</div><div id="toast"></div>
<script>
const CK=['vs_scale','ph_v7','ph_slope','m1_dry','m1_wet','m2_dry','m2_wet','th_a','th_b','ec_k','ntc_beta','ntc_r0','hp_r','hp_len','hp_cs','leak_th'];
let J=null,P={},sel=localStorage.getItem('sel')||'';
const $=i=>document.getElementById(i);
const esc=s=>String(s==null?'':s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
const fmt=(v,d)=>v==null||!isFinite(v)?'–':Number(v).toFixed(d);
function ago(s){if(s==null||s<0)return 'never';if(s<60)return s+' s';if(s<3600)return Math.floor(s/60)+' min';if(s<86400)return Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min';return Math.floor(s/86400)+' d'}
function toast(t,bad){const e=$('toast');e.textContent=t;e.style.background=bad?'#991b1b':'#065f46';e.style.display='block';clearTimeout(e._t);e._t=setTimeout(()=>e.style.display='none',3500)}
async function get(u){const r=await fetch(u,{cache:'no-store'});return r.json()}
async function cmd(node,c){try{const j=await get('/api/cmd?node='+encodeURIComponent(node)+'&c='+encodeURIComponent(c));toast(j.ok?node+': '+c+' queued':'Error: '+j.err,!j.ok);poll()}catch(e){toast('Gateway not reachable',1)}}
function leakTh(cur,now){const v=prompt('Box leak comb now reads '+now+' mV (dry is high, water pulls it down).\nWater alarm below how many mV? (100-3000)',cur);if(v)gw('leakth?mv='+encodeURIComponent(v))}
async function gw(a){try{const j=await get('/api/'+a);toast(j.ok?'Done':'Error',!j.ok);poll()}catch(e){toast('Gateway not reachable',1)}}
const R=(l,x,u)=>'<tr><td>'+l+'</td><td class="v"><b data-x="'+x+'">–</b> <span class="u">'+(u||'')+'</span></td></tr>';
const T=a=>'<table>'+a.join('')+'</table>';
const B=(c,l,cls,q)=>'<button class="'+(cls||'')+'" data-c="'+c+'"'+(q?' data-q="'+q+'"':'')+'>'+l+'</button>';
const A=(a,l,cls,q)=>'<button class="'+(cls||'')+'" data-a="'+a+'"'+(q?' data-q="'+q+'"':'')+'>'+l+'</button>';
const I=(n,ph,v)=>'<input name="'+n+'" type="number" step="any" placeholder="'+(ph||'')+'"'+(v!=null?' value="'+v+'"':'')+'>';
const X=(x,u)=>'<b data-x="'+x+'">–</b>'+(u?' '+u:'');

function panelHtml(){return `
<div class="c"><div style="display:flex;justify-content:space-between;flex-wrap:wrap;gap:6px">
<h2><span data-t="id"></span> <span class="b" data-t="mode"></span></h2><span class="k" data-t="link"></span></div>
<div data-t="flags"></div>
<div style="margin-top:8px">
<span class="k">Live mode</span> <select name="live_min"><option>5</option><option selected>15</option><option>30</option><option>60</option></select> min
${A('live','Start live mode')}${B('L0','Stop live','s')}
<span class="k" style="margin-left:8px">Interval</span> <select name="int"><option>1</option><option>5</option><option>10</option><option>15</option><option selected>30</option><option>60</option></select> min ${A('int','Set','s')}
${B('HP','Heat pulse','s','Run a heat pulse now? The probe heats for 8 s, the reading takes about 100 s.')}
${B('K','Refresh calibration','s')}${B('R','Reboot','d','Reboot this node?')}${B('CLRQ','Clear queue','s')}
</div>
<div class="note" data-t="sleepnote"></div>
<div class="res k" data-t="queue"></div><div class="res" data-t="result"></div>
</div>
<div class="g" style="margin-bottom:12px">
<div class="c"><h2>Decisions</h2>
<div style="display:flex;gap:18px;align-items:flex-end;flex-wrap:wrap">
<div><div class="k">Crop Quality Index</div><div class="big" data-t="cqi">–</div></div>
<div><div class="k">Soil Structure Index</div><div class="big" style="font-size:1.6rem" data-t="ssi">–</div></div></div>
<div data-t="subs" style="margin-top:8px"></div>
<div data-t="advice"></div>
<p class="k" style="margin:8px 0 4px">Crop <select name="crop" style="width:auto"></select> Soil <select name="tex" style="width:auto"></select> ${A('farm','Save','s')}</p>
<p class="k" style="margin:0">Readings flagged as faulty are left out. Density older than 48 h is not used.</p></div>
<div class="c"><h2>Soil</h2>${T([R('Temperature 10 cm','f:t10:2','°C'),R('Temperature 20 cm','f:t20:2','°C'),R('Needle NTC (~30 cm)','f:tntc:2','°C'),R('Moisture 10 cm (M1)','f:m1:1','%'),R('Moisture 25 cm (M2)','f:m2:1','%'),R('Water content θ','f:theta:3','m³/m³'),R('pH','f:ph:2',''),R('EC at 25 °C','f:ec:0','µS/cm')])}</div>
<div class="c"><h2>Head and power</h2>${T([R('Supply PWR_IN','f:vin:3','V'),R('3V3 rail','r:vdd:3','V'),R('Humidity inside','f:rh_in:1','%'),R('Temperature inside','f:t_in:1','°C'),R('Air pressure','f:p_hpa:1','hPa'),R('Tilt from vertical','f:tilt:1','°'),R('Alignment change','f:align:1','°'),R('Leak comb','r:leak_v:3','V')])}<p class="k" data-t="emode" style="margin:6px 0 0"></p></div>
<div class="c"><h2>Heat pulse <span class="k" data-t="hpage"></span></h2>${T([R('Bulk density','f:hp_rho:3','g/cm³'),R('Heat capacity C','f:hp_C:3','MJ/m³K'),R('Diffusivity','f:hp_alpha:3','mm²/s'),R('Max rise ΔTm','f:hp_dT:3','K'),R('Time of max','f:hp_tm:1','s'),R('Heater power','f:hp_q:1','W/m'),R('Heater resistance','f:heater_r:2','Ω')])}
<h3>Passive method (daily temperature wave, 10 → 20 cm)</h3><div data-t="pas" class="k"></div></div>
<div class="c"><h2>Raw signals <span class="k" data-t="rawage"></span></h2>${T([R('VSENSE (ADC)','r:vsense:4','V'),R('M1 output','r:m1_v:4','V'),R('M2 output','r:m2_v:4','V'),R('pH board Po','r:ph_po:4','V'),R('EC ring resistance','r:ec_rs:1','Ω'),R('NTC divider','r:ntc_v:4','V'),R('NTC resistance','r:ntc_r:0','Ω'),
'<tr><td>DS18B20 #0 / #1</td><td class="v">'+X('r:ds0:2')+' / '+X('r:ds1:2')+' <span class="u">°C</span></td></tr>',
'<tr><td>Gravity x / y / z</td><td class="v">'+X('r:gx:3')+' / '+X('r:gy:3')+' / '+X('r:gz:3')+' <span class="u">g</span></td></tr>'])}</div>
</div>
<div class="c"><h2>Calibration</h2><div class="note" data-t="calnote"></div>

<details><summary>Moisture sensors (M1 10 cm, M2 25 cm)</summary>
<ol><li>Clean and dry the sensor. Hold it in open air, not touching anything (a hand nearby changes the reading). Wait until the output stops changing, then press <b>Capture dry</b>.</li>
<li>Put it in water up to the line on the board (electronics stay dry). Wait until steady, then press <b>Capture wet</b>.</li>
<li>Do both sensors. A calibration belongs to that sensor on that connector: do not swap the cables afterwards.</li></ol>
<table><tr><th></th><th>Output now</th><th>Index now</th><th>Dry (V)</th><th>Wet (V)</th><th></th></tr>
<tr><td>M1</td><td>${X('r:m1_v:4','V')}</td><td>${X('f:m1:1','%')}</td><td>${X('c:m1_dry:4')}</td><td>${X('c:m1_wet:4')}</td><td>${B('CAP m1_dry','Capture dry','lv')}${B('CAP m1_wet','Capture wet','lv')}</td></tr>
<tr><td>M2</td><td>${X('r:m2_v:4','V')}</td><td>${X('f:m2:1','%')}</td><td>${X('c:m2_dry:4')}</td><td>${X('c:m2_wet:4')}</td><td>${B('CAP m2_dry','Capture dry','lv')}${B('CAP m2_wet','Capture wet','lv')}</td></tr></table>
</details>

<details><summary>Water content θ from M2 (bucket test)</summary>
<p class="k">θ = a × (M2 index / 100) + b. Now a = ${X('c:th_a:4')}, b = ${X('c:th_b:4')}. Points captured: ${X('c:th_n:0')}. M2 index now ${X('f:m2:1','%')} → θ ${X('f:theta:3','m³/m³')}.</p>
<ol><li>Calibrate M2 first (above).</li><li>Fill a bucket with soil from the site at a known water content and push M2 in fully.</li>
<li>Measure the real θ of that soil (oven-dry a sample: θ = gravimetric water content × bulk density). Type it and press <b>Add point</b>.</li>
<li>Add water, mix, repeat. At least 2 points, better 3–6 from dry to wet. a and b are fitted and saved after each point.</li></ol>
θ ${I('thp','0.25')} m³/m³ ${A('thp','Add point','lv')}${B('THCLR','Clear points','s lv')}
<h3>Or type a and b</h3>a ${I('th_a')} b ${I('th_b')} ${A('thab','Save a, b','s')}
</details>

<details><summary>pH probe</summary>
<p class="k">Po now ${X('r:ph_po:4','V')} → pH ${X('f:ph:2')}. Stored: Po at pH 7 = ${X('c:ph_v7:4','V')}, slope ${X('c:ph_slope:4','V/pH')} (typical 0.16–0.18).<br>
Captured: pH 4.01 → ${X('c:ph4:4','V')} · pH 7.00 → ${X('c:ph7:4','V')} · pH 10.01 → ${X('c:ph10:4','V')}</p>
<ol><li>Press <b>Clear points</b> before a new calibration.</li><li>Rinse the probe with distilled water and dab it dry.</li>
<li>Put it in pH 7.00 buffer. Wait until Po stops changing (1–2 min), then press <b>pH 7.00</b>.</li>
<li>Rinse, put it in pH 4.01 (or 10.01), wait, press that button. With 2–3 points the offset and slope are fitted and saved. One point only corrects the offset.</li></ol>
${B('PH 4.01','pH 4.01','lv')}${B('PH 7.00','pH 7.00','lv')}${B('PH 10.01','pH 10.01','lv')}${B('PHCLR','Clear points','s lv')}
</details>

<details><summary>EC rings</summary>
<p class="k">Ring resistance now ${X('r:ec_rs:1','Ω')} → EC ${X('f:ec:0','µS/cm')}. Cell constant K = ${X('c:ec_k:4','/cm')}.</p>
<ol><li>Rinse the rings with distilled water.</li><li>Put both rings fully into a standard solution (e.g. 1413 µS/cm). Stir, wait until the resistance is steady.</li>
<li>Type the solution's value at 25 °C and its temperature now, then press <b>Calibrate</b>.</li></ol>
Standard ${I('ec_std','',1413)} µS/cm at 25 °C, solution temperature ${I('ec_t','',25)} °C ${A('ec','Calibrate','lv')}
</details>

<details><summary>Supply voltage (PWR_IN)</summary>
<p class="k">PWR_IN now ${X('f:vin:3','V')} = VSENSE ${X('r:vsense:4','V')} × ${X('c:vs_scale:4')}.</p>
<ol><li>Measure PWR_IN with a multimeter (C1 or JP1 pin 2 to GND).</li><li>Type the meter value and press <b>Calibrate</b>.</li></ol>
Meter ${I('vin','3.80')} V ${A('vin','Calibrate','lv')}
</details>

<details><summary>Soil temperature probes (DS18B20)</summary>
<p class="k">Found ${X('r:ds_n:0')} probe(s). <span data-t="dsmap"></span></p>
<table><tr><th>Bus index</th><th>Temperature</th><th></th></tr>
<tr><td>#0 <span class="k" data-t="ds0l"></span></td><td>${X('r:ds0:2','°C')}</td><td>${B('DS10 0','This is 10 cm','lv')}${B('DS20 0','This is 20 cm','lv')}</td></tr>
<tr><td>#1 <span class="k" data-t="ds1l"></span></td><td>${X('r:ds1:2','°C')}</td><td>${B('DS10 1','This is 10 cm','lv')}${B('DS20 1','This is 20 cm','lv')}</td></tr></table>
<ol><li>Hold one probe tightly in your hand for about 30 s. The index whose temperature rises is that probe.</li><li>Press the button for its depth, then assign the other probe.</li></ol>
</details>

<details><summary>Needle NTC (heat-pulse probe)</summary>
<p class="k">NTC ${X('r:ntc_v:4','V')}, ${X('r:ntc_r:0','Ω')} → ${X('f:tntc:2','°C')}. DS18B20 10 cm ${X('f:t10:2')} / 20 cm ${X('f:t20:2','°C')}. β = ${X('c:ntc_beta:0')}, R25 = ${X('c:ntc_r0:0','Ω')}.</p>
<ol><li>Put the needle and a DS18B20 probe (or a thermometer) together in a cup of water. Stir and wait 2 min.</li>
<li>Type the reference temperature and press <b>Match NTC</b>: R25 is corrected so the NTC reads the same.</li></ol>
Reference ${I('ntc_ref','25.0')} °C ${A('ntcref','Match NTC','lv')}
<h3>Or type β and R25</h3>β ${I('ntc_beta','3950')} R25 ${I('ntc_r0','10000')} Ω ${A('ntc','Save','s')}
</details>

<details><summary>Tilt and alignment (ADXL345)</summary>
<p class="k">Gravity ${X('r:gx:3')} / ${X('r:gy:3')} / ${X('r:gz:3')} g. Tilt from vertical ${X('f:tilt:1','°')} (warning 10°, knocked over 45°). Alignment change since install ${X('f:align:1','°')} (warning 5°, critical 15°). <span data-t="tiltref"></span></p>
<ol><li>The node saves its install baseline by itself 10 minutes after power-on, if none is saved yet.</li><li>After moving the node to a new place, stand it as it should stay and press <b>Save install baseline</b>.</li></ol>
${B('Z','Save install baseline','lv','Save the current position as the install baseline?')}
</details>

<details><summary>Heat-pulse probe</summary>
<p class="k">Needle spacing r = ${X('c:hp_r:5','m')}, heated length ${X('c:hp_len:4','m')}, solids heat capacity c<sub>s</sub> = ${X('c:hp_cs:3')} MJ/m³K per g/cm³. Last heater resistance ${X('f:heater_r:2','Ω')} (about 7.8 Ω expected).</p>
<ol><li>Run one heat pulse to check the heater and NTC.</li>
<li>Agar calibration: put the probe in agar-gelled water (C = 4.18 MJ/m³K), wait until the temperatures are steady, press <b>Agar calibration</b>. The spacing r is corrected and saved (about 100 s).</li>
<li>Leave at least 15 min between pulses.</li></ol>
${B('AGAR','Agar calibration','lv','Probe in agar-gelled water? This heats for 8 s and takes about 100 s.')}${B('HP','Run heat pulse','lv','Run a heat pulse now?')}
<h3>Or type the values</h3>r ${I('hp_r','0.006')} m, length ${I('hp_len','0.035')} m, c<sub>s</sub> ${I('hp_cs','0.80')} ${A('hpset','Save','s')}
</details>

<details><summary>Advanced</summary>
<p>Set any value: <select name="key" style="width:auto">${CK.map(k=>'<option>'+k+'</option>').join('')}</select> ${I('val')} ${A('set','Set','s')}</p>
<p>Rename node: <input name="nid" style="width:80px" maxlength="7" placeholder="N02"> ${A('id','Rename','s','Rename this node? It shows up as a new node on this page.')}</p>
</details>
</div>`}

function inp(id,n){return P[id].querySelector('[name="'+n+'"]').value.trim()}
function num(id,n,label){const v=inp(id,n);if(v===''||!isFinite(+v)){toast('Type '+label+' first',1);return null}return v}
function node(id){return J&&J.nodes.find(n=>n.id==id)}
async function act(id,a){
 let v,w;
 switch(a){
 case 'live':return cmd(id,'L'+inp(id,'live_min'));
 case 'int':return cmd(id,'I'+inp(id,'int'));
 case 'thp':if((v=num(id,'thp','θ'))!=null)cmd(id,'THP '+v);return;
 case 'thab':if((v=num(id,'th_a','a'))!=null&&(w=num(id,'th_b','b'))!=null){await cmd(id,'SET th_a '+v);cmd(id,'SET th_b '+w)}return;
 case 'ec':if((v=num(id,'ec_std','the standard'))!=null&&(w=num(id,'ec_t','the temperature'))!=null)cmd(id,'EC '+v+' '+w);return;
 case 'vin':if((v=num(id,'vin','the meter voltage'))!=null)cmd(id,'VIN '+v);return;
 case 'ntcref':{if((v=num(id,'ntc_ref','the reference temperature'))==null)return;const n=node(id);
  if(!n||!n.raw||!n.cal||n.raw.ntc_r==null){toast('No NTC reading yet',1);return}
  const r0=n.raw.ntc_r/Math.exp(n.cal.ntc_beta*(1/(+v+273.15)-1/298.15));return cmd(id,'SET ntc_r0 '+r0.toFixed(0))}
 case 'ntc':v=inp(id,'ntc_beta');w=inp(id,'ntc_r0');if(v)await cmd(id,'SET ntc_beta '+v);if(w)cmd(id,'SET ntc_r0 '+w);if(!v&&!w)toast('Type β or R25',1);return;
 case 'hpset':{let any=0;for(const k of ['hp_r','hp_len','hp_cs']){const x=inp(id,k);if(x){any=1;await cmd(id,'SET '+k+' '+x)}}if(!any)toast('Type a value',1);return}
 case 'set':if((v=num(id,'val','a value'))!=null)cmd(id,'SET '+inp(id,'key')+' '+v);return;
 case 'farm':try{const j=await get('/api/farm?node='+encodeURIComponent(id)+'&crop='+inp(id,'crop')+'&tex='+inp(id,'tex'));toast(j.ok?'Saved':'Error',!j.ok);P[id].dataset.farm='';poll()}catch(e){toast('Gateway not reachable',1)}return;
 case 'id':v=inp(id,'nid');if(/^[A-Za-z0-9]{1,7}$/.test(v))cmd(id,'ID '+v);else toast('1-7 letters/digits',1);return;
 }
}
function build(id){
 const p=document.createElement('div');p.innerHTML=panelHtml();$('panels').appendChild(p);P[id]=p;
 p.addEventListener('click',e=>{const b=e.target.closest('button');if(!b||b.disabled)return;
  if(b.dataset.q&&!confirm(b.dataset.q))return;
  if(b.dataset.c)cmd(id,b.dataset.c);else if(b.dataset.a)act(id,b.dataset.a)});
}
function upd(n){
 if(!P[n.id])build(n.id);
 const p=P[n.id];p.style.display=sel==n.id?'':'none';
 const src={f:n.f||{},r:n.raw||{},c:n.cal||{}};
 p.querySelectorAll('[data-x]').forEach(e=>{const[s,k,d]=e.dataset.x.split(':');const v=src[s][k];e.textContent=(k=='ec_rs'&&v!=null&&v<0)?'open':fmt(v,+d)});
 const t=k=>p.querySelector('[data-t="'+k+'"]');
 const live=n.live>0;
 t('id').textContent=n.id;
 const m=t('mode');m.textContent=live?'LIVE '+Math.floor(n.live/60)+':'+String(n.live%60).padStart(2,'0')+' left':(n.offline?'OFFLINE':'sleeping');m.className='b '+(live?'live':n.offline?'off':'sl');
 t('link').textContent='heard '+ago(n.age)+' ago · '+n.rssi+' dBm / '+fmt(n.snr,1)+' dB · #'+n.seq+' · rx '+n.rx+' · missed '+n.missed+' · every '+n.interval+' min';
 t('flags').innerHTML='Status: <span class="'+(n.bad?'badc':'okc')+'">'+esc(n.ftext)+'</span>';
 const sn=t('sleepnote');sn.style.display=live?'none':'';
 sn.textContent='The node sleeps between readings, so commands are delivered at its next wake (every '+n.interval+' min). For calibration press Start live mode: at its next wake the node stays awake and sends readings every 5 s. Live mode also starts by itself for 10 min after the node is powered on or reset.';
 t('queue').textContent=n.q.length?'Waiting for the node: '+n.q.map(x=>x.c).join(' · '):'';
 t('result').innerHTML=n.result?'Node replied: <b>'+esc(n.result)+'</b>':'';
 t('calnote').textContent=live?'Live: values refresh every 5 s. Wait until a value is steady before you capture it.':'Calibration buttons work in live mode only (start it above). Typed values (Save / Set) can be sent at any time.';
 p.querySelectorAll('button.lv').forEach(b=>b.disabled=!live);
 t('hpage').textContent=n.hp_age!=null?'('+ago(n.hp_age)+' ago)':'(none yet)';
 t('rawage').textContent=n.raw_age!=null?'('+ago(n.raw_age)+' ago)':'';
 const r=n.raw||{},c=n.cal||{};
 t('dsmap').textContent=c.ds_set?'Both depths assigned.':'Not assigned yet: the firmware uses bus order (#0 = 10 cm).';
 t('ds0l').textContent=r.ds_i10==0?'(10 cm)':r.ds_i20==0?'(20 cm)':'';
 t('ds1l').textContent=r.ds_i10==1?'(10 cm)':r.ds_i20==1?'(20 cm)':'';
 t('tiltref').textContent=c.tilt_ref?'Install baseline saved.':'No install baseline yet (saved automatically 10 min after power-on).';
 // decisions
 const cq=t('cqi');cq.textContent=n.cqi==null?'–':Math.round(n.cqi);cq.style.color=n.cqi==null?'':n.cqi>=70?'#6ee7b7':n.cqi>=40?'#fcd34d':'#fca5a5';
 t('ssi').textContent=n.ssi==null?'–':fmt(n.ssi,2);
 const SN={theta:'Water',ph:'pH',ec:'EC',temp:'Temperature',ssi:'Structure'};
 t('subs').innerHTML=Object.keys(SN).map(k=>{const v=n.sub[k];return '<div style="display:flex;gap:8px;align-items:center;font-size:.8rem"><span style="width:84px" class="k">'+SN[k]+'</span><div class="bar" style="flex:1"><i style="width:'+(v==null?0:v*100)+'%"></i></div><span style="width:36px;text-align:right">'+(v==null?'left out':fmt(v,2))+'</span></div>'}).join('');
 const adv=J.alarms.filter(a=>a.t.startsWith(n.id+': ')&&/Irrigate|machinery|Compaction/.test(a.t));
 t('advice').innerHTML=adv.map(a=>'<div class="adv">'+esc(a.t.slice(n.id.length+2))+'</div>').join('')+(n.rho_rise!=null?'<div class="k" style="font-size:.8rem">Density since last month: '+(n.rho_rise>=0?'+':'')+fmt(n.rho_rise,3)+' g/cm³</div>':'');
 if(p.dataset.farm!==n.crop+'/'+n.tex){p.dataset.farm=n.crop+'/'+n.tex;
  p.querySelector('[name="crop"]').innerHTML=J.crops.map((x,i)=>'<option value="'+i+'"'+(i==n.crop?' selected':'')+'>'+esc(x)+'</option>').join('');
  p.querySelector('[name="tex"]').innerHTML=J.textures.map((x,i)=>'<option value="'+i+'"'+(i==n.tex?' selected':'')+'>'+esc(x)+'</option>').join('')}
 // interval list shows the node's real interval (not a fixed default)
 const is=p.querySelector('[name="int"]');
 if(p.dataset.int!=n.interval&&document.activeElement!==is){p.dataset.int=n.interval;
  if(![...is.options].some(o=>o.value==n.interval))is.add(new Option(n.interval));is.value=String(n.interval)}
 const ps=n.pas;t('pas').innerHTML=ps.ok?'Diffusivity α '+fmt(ps.alpha,3)+' mm²/s from a peak delay of '+fmt(ps.lag_h,1)+' h (amplitude method '+fmt(ps.alpha_amp,3)+'). Daily swing '+fmt(ps.amp1,2)+' / '+fmt(ps.amp2,2)+' °C.':
  'Collecting: '+ps.n+' samples over '+fmt(ps.span_h,1)+' h (needs about 20 h with a daily temperature swing).';
 const EM=['OFF','SURVIVAL','NORMAL','FULL'];t('emode').textContent=r.emode!=null?'Energy mode: '+EM[r.emode]:'';
}
// website upload: off / waiting for network / last result
function webStatus(c){
 if(!c||!c.host)return ' · Website: off';
 let s=' · Website '+c.host+': ';
 if(!c.online)s+='no internet (Wi-Fi)';
 else if(c.code>=200&&c.code<300)s+='OK';
 else if(c.code==401)s+='key rejected';
 else if(c.code)s+='HTTP '+c.code;
 else s+=c.sent||c.failed?'cannot connect':'waiting';
 s+=' (sent '+c.sent+(c.last_ok?', last '+c.last_ok:'')+')';
 if(c.outbox)s+=', '+Math.ceil(c.outbox/1024)+' kB waiting on SD';
 return s;
}
function render(){
 const g=J.gw;
 $('st').textContent=J.now+' · LoRa '+(g.lora?'OK':'FAIL')+' · SD '+(g.sd?'OK':'FAIL')+' · Ethernet '+(g.eth||'down')+' · Wi-Fi '+g.ap+' · packets '+g.rx+' (CRC errors '+g.bad+')'+webStatus(g.cloud);
 $('al').innerHTML=J.alarms.map(a=>'<div class="al '+(a.c?'cr':'wa')+'">'+esc(a.t)+'</div>').join('')+(J.crit&&!J.silenced?'<button class="d" onclick="gw(\'silence\')">Silence alarm</button>':'');
 if(!J.nodes.find(n=>n.id==sel))sel=J.nodes.length?J.nodes[0].id:'';
 $('tabs').innerHTML=J.nodes.length?J.nodes.map(n=>'<button class="'+(n.id==sel?'on':'')+'" onclick="pick(\''+esc(n.id)+'\')">'+esc(n.id)+(n.live>0?' ●':'')+(n.bad?' !':'')+'</button>').join(''):
  '<div class="c k">No nodes heard yet. Power a node: it sends its first reading at once and then stays in live mode for 10 min (if its supply is in FULL energy mode).</div>';
 J.nodes.forEach(upd);
 wifiStatus(g.wifi);
 for(const id in P)if(!J.nodes.find(n=>n.id==id))P[id].style.display='none';
 $('gw').innerHTML='<h2>Gateway box</h2>'+T([
  '<tr><td>5 V supply</td><td class="v">'+fmt(g.v5,2)+' V</td></tr>',
  '<tr><td>Humidity / temperature</td><td class="v">'+fmt(g.rh,1)+' % / '+fmt(g.t,1)+' °C</td></tr>',
  '<tr><td>Air pressure</td><td class="v">'+fmt(g.p,1)+' hPa</td></tr>',
  '<tr><td>Tilt</td><td class="v">'+fmt(g.tilt,1)+'° '+(g.tiltref?'':'(no reference)')+'</td></tr>',
  '<tr><td>Leak</td><td class="v '+(g.leak?'badc':'okc')+'">'+(g.leak?'WATER':'dry')+' ('+fmt(g.leak_mv,0)+' mV, water below '+g.leak_th+' mV)</td></tr>',
  '<tr><td>RTC</td><td class="v">'+(g.rtc?'OK':'missing')+'</td></tr>'])+
  '<p><button class="s" onclick="if(confirm(\'Save the current box position as 0°?\'))gw(\'zero\')">Zero box tilt</button>'+
  '<button class="s" onclick="leakTh('+g.leak_th+','+fmt(g.leak_mv,0)+')">Leak threshold</button>'+
  '<button class="s" onclick="location.href=\'/api/latest\'">JSON</button>'+(g.files?'<button class="s" onclick="location.href=\'/files\'">SD files</button>':'')+'</p>';
 $('hist').innerHTML='<tr><th>Time</th><th>Node</th><th>Seq</th><th>Type</th><th>RSSI</th><th>SNR</th><th>Flags</th><th>Raw</th></tr>'+
  (J.hist.length?J.hist.map(h=>'<tr><td>'+h.t+'</td><td>'+esc(h.n)+'</td><td>'+h.s+'</td><td>'+esc(h.r)+'</td><td>'+h.rssi+'</td><td>'+fmt(h.snr,1)+'</td><td>'+esc(h.f)+'</td><td class="mono">'+esc(h.raw)+'</td></tr>').join(''):'<tr><td colspan="8" class="k">No packets yet</td></tr>');
}
// ---- Internet Wi-Fi card (built once; only the status line follows the polls)
let wfill=false;
function wifiStatus(w){
 if(!w)return;
 if(!wfill&&w.ssid){$('wssid').value=w.ssid;wfill=true}
 const st={connected:'connected to '+esc(w.ssid)+(w.ip?' · '+w.ip+' · '+w.rssi+' dBm':''),connecting:'connecting to '+esc(w.ssid)+'… (if this stays, check the password)',
  'not found':esc(w.ssid)+' not found (out of range or 5 GHz only?)',failed:'could not join '+esc(w.ssid)+': wrong password?',off:'not set'}[w.state]||w.state;
 $('wst').innerHTML='· <span class="'+(w.state=='connected'?'okc':w.state=='off'?'':'badc')+'">'+st+'</span>';
}
async function wscan(){
 const b=$('wscan');b.disabled=true;b.textContent='Scanning…';
 try{let j;for(let i=0;i<20;i++){j=await get('/api/wifiscan');if(!j.busy)break;await new Promise(r=>setTimeout(r,800))}
  const n=(j&&j.nets)||[];
  $('wnets').innerHTML=n.map(x=>'<option value="'+esc(x.ssid)+'">').join('');
  $('wlist').innerHTML=n.length?'Found: '+n.map(x=>'<a href="#" style="color:#93c5fd" onclick="$(\'wssid\').value=this.dataset.s;$(\'wpass\').focus();return false" data-s="'+esc(x.ssid)+'">'+esc(x.ssid)+'</a> <span class="u">'+x.rssi+' dBm'+(x.open?', open':'')+'</span>').join(' · '):'No networks found';
 }catch(e){toast('Gateway not reachable',1)}
 b.disabled=false;b.textContent='Scan';
}
async function wsave(){
 const s=$('wssid').value.trim(),p=$('wpass').value;
 if(!s){toast('Enter the network name',1);return}
 try{const j=await get('/api/wifi?ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p));
  toast(j.ok?'Saved, connecting to '+s:'Error: '+j.err,!j.ok);if(j.ok)$('wpass').value='';poll()}catch(e){toast('Gateway not reachable',1)}
}
async function wforget(){
 if(!confirm('Remove the saved router? The gateway stops sending data to the website until a new one is set.'))return;
 try{const j=await get('/api/wifi?forget=1');toast(j.ok?'Router removed':'Error',!j.ok);$('wssid').value='';wfill=true;poll()}catch(e){toast('Gateway not reachable',1)}
}
function pick(id){sel=id;localStorage.setItem('sel',id);render()}
async function poll(){try{J=await get('/api/latest');render()}catch(e){$('st').textContent='Gateway not reachable, retrying…'}}
poll();setInterval(poll,3000);
</script></body></html>)HTML";
