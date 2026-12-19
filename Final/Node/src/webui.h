// =====================================================================
//  SMS node web UI (served by the node itself, own Wi-Fi access point).
//  Only while the node is in live mode: after power-on / reset (10 min),
//  or when live mode is started from the gateway. While this page is open
//  the node stays awake; "Sleep now" lets it go back to its normal cycle.
//  Polls /api/state every 2 s; buttons call /api/cmd?c=<command>.
// =====================================================================
#pragma once
#include <pgmspace.h>

static const char NODE_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>SMS Node</title>
<style>
:root{--bg:#0f172a;--card:#1e293b;--line:#334155;--mut:#94a3b8;--txt:#e2e8f0;--acc:#2563eb}
*{box-sizing:border-box}body{margin:0;font:14px system-ui,sans-serif;background:var(--bg);color:var(--txt)}
.w{max-width:1100px;margin:auto;padding:14px}h1{font-size:1.25rem;margin:0}
h2{font-size:1rem;margin:0 0 8px}h3{font-size:.85rem;margin:12px 0 6px;color:var(--mut)}
.sub{color:var(--mut);font-size:.82rem;margin:4px 0 12px}
.c{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin-bottom:12px}
.g{display:grid;grid-template-columns:repeat(auto-fit,minmax(270px,1fr));gap:12px;margin-bottom:12px}.g .c{margin:0}
table{width:100%;border-collapse:collapse}td,th{padding:4px 6px;border-bottom:1px solid var(--line);text-align:left}
th{color:var(--mut);font-size:.72rem;text-transform:uppercase}td.v{text-align:right;white-space:nowrap}
b[data-x]{font-variant-numeric:tabular-nums}.k{color:var(--mut)}.u{color:var(--mut);font-size:.8em}
button{background:var(--acc);color:#fff;border:0;border-radius:6px;padding:6px 10px;margin:2px;cursor:pointer;font-size:.82rem}
button.s{background:#475569}button.d{background:#b91c1c}button:disabled{opacity:.35;cursor:not-allowed}
input,select{background:#0b1222;color:var(--txt);border:1px solid var(--line);border-radius:6px;padding:5px;width:86px}
.b{display:inline-block;padding:2px 8px;border-radius:99px;font-size:.75rem;font-weight:600;vertical-align:middle}
.live{background:#065f46;color:#a7f3d0}.off{background:#7f1d1d}.busy{background:#92400e;color:#fde68a}
details{border:1px solid var(--line);border-radius:8px;padding:6px 10px;margin-bottom:8px}summary{cursor:pointer;font-weight:600;padding:2px 0}
ol{margin:6px 0;padding-left:20px;color:#cbd5e1}li{margin:3px 0}
.note{background:#1e3a8a44;border:1px solid #1e40af;border-radius:8px;padding:8px;margin:8px 0;font-size:.85rem}
.warn{background:#451a03;border-color:#f59e0b}
.res{font-family:ui-monospace,monospace;font-size:.82rem;margin-top:4px}
.okc{color:#6ee7b7}.badc{color:#fca5a5}
#toast{position:fixed;bottom:16px;left:50%;transform:translateX(-50%);padding:8px 14px;border-radius:8px;display:none;z-index:9}
</style></head><body><div class="w">

<div class="c"><div style="display:flex;justify-content:space-between;flex-wrap:wrap;gap:6px">
<h1>Soil Health Node <span data-t="id"></span> <span class="b" data-t="mode"></span></h1><span class="k" data-t="link"></span></div>
<div class="sub" data-t="dev"></div>
<div data-t="flags"></div>
<div class="note warn" data-t="busy" style="display:none"></div>
<div style="margin-top:8px">
<span class="k">Stay awake</span> <select name="live_min"><option>5</option><option selected>15</option><option>30</option><option>60</option></select> min
<button data-a="live">Keep awake</button><button class="s" data-c="L0" data-q="Let the node go to sleep? This page stops working until it is reset or live mode is started again.">Sleep now</button>
<span class="k" style="margin-left:8px">Interval</span> <select name="int"><option>1</option><option>5</option><option>10</option><option>15</option><option selected>30</option><option>60</option></select> min <button class="s" data-a="int">Set</button>
<button class="s lv" data-c="HP" data-q="Run a heat pulse now? The probe heats for 8 s, the reading takes about 100 s.">Heat pulse</button>
<button class="d" data-c="R" data-q="Reboot the node? Wi-Fi drops; it comes back in about 15 s.">Reboot</button>
</div>
<div class="note" data-t="sleepnote"></div>
<div class="res k" data-t="queue"></div><div class="res" data-t="result"></div>
</div>

<div class="g">
<div class="c"><h2>Soil</h2><table data-rows="soil"></table></div>
<div class="c"><h2>Head and power</h2><table data-rows="head"></table></div>
<div class="c"><h2>Heat pulse <span class="k" data-t="hpage"></span></h2><table data-rows="hp"></table></div>
<div class="c"><h2>Raw signals <span class="k" data-t="rawage"></span></h2><table data-rows="raw"></table></div>
</div>

<div class="c"><h2>Calibration</h2><div class="note">Values refresh every 5 s. Wait until a value is steady before you capture it. Every result is saved in the node at once.</div>

<details><summary>Moisture sensors (M1 10 cm, M2 25 cm)</summary>
<ol><li>Clean and dry the sensor. Hold it in open air, not touching anything (a hand nearby changes the reading). Wait until the output stops changing, then press <b>Capture dry</b>.</li>
<li>Put it in water up to the line on the board (electronics stay dry). Wait until steady, then press <b>Capture wet</b>.</li>
<li>Do both sensors. A calibration belongs to that sensor on that connector: do not swap the cables afterwards.</li></ol>
<table><tr><th></th><th>Output now</th><th>Index now</th><th>Dry (V)</th><th>Wet (V)</th><th></th></tr>
<tr><td>M1</td><td>@r:m1_v:4|V@</td><td>@f:m1:1|%@</td><td>@c:m1_dry:4@</td><td>@c:m1_wet:4@</td><td><button class="lv" data-c="CAP m1_dry">Capture dry</button><button class="lv" data-c="CAP m1_wet">Capture wet</button></td></tr>
<tr><td>M2</td><td>@r:m2_v:4|V@</td><td>@f:m2:1|%@</td><td>@c:m2_dry:4@</td><td>@c:m2_wet:4@</td><td><button class="lv" data-c="CAP m2_dry">Capture dry</button><button class="lv" data-c="CAP m2_wet">Capture wet</button></td></tr></table>
</details>

<details><summary>Water content θ from M2 (bucket test)</summary>
<p class="k">θ = a × (M2 index / 100) + b. Now a = @c:th_a:4@, b = @c:th_b:4@. Points captured: @c:th_n:0@. M2 index now @f:m2:1|%@ → θ @f:theta:3|m³/m³@.</p>
<ol><li>Calibrate M2 first (above).</li><li>Fill a bucket with soil from the site at a known water content and push M2 in fully.</li>
<li>Measure the real θ of that soil (oven-dry a sample: θ = gravimetric water content × bulk density). Type it and press <b>Add point</b>.</li>
<li>Add water, mix, repeat. At least 2 points, better 3–6 from dry to wet. a and b are fitted and saved after each point.</li></ol>
θ <input name="thp" type="number" step="any" placeholder="0.25"> m³/m³ <button class="lv" data-a="thp">Add point</button><button class="s lv" data-c="THCLR">Clear points</button>
<h3>Or type a and b</h3>a <input name="th_a" type="number" step="any"> b <input name="th_b" type="number" step="any"> <button class="s" data-a="thab">Save a, b</button>
</details>

<details><summary>pH probe</summary>
<p class="k">Po now @r:ph_po:4|V@ → pH @f:ph:2@. Stored: Po at pH 7 = @c:ph_v7:4|V@, slope @c:ph_slope:4|V/pH@ (typical 0.16–0.18).<br>
Captured: pH 4.01 → @c:ph4:4|V@ · pH 7.00 → @c:ph7:4|V@ · pH 10.01 → @c:ph10:4|V@</p>
<ol><li>Press <b>Clear points</b> before a new calibration.</li><li>Rinse the probe with distilled water and dab it dry.</li>
<li>Put it in pH 7.00 buffer. Wait until Po stops changing (1–2 min), then press <b>pH 7.00</b>.</li>
<li>Rinse, put it in pH 4.01 (or 10.01), wait, press that button. With 2–3 points the offset and slope are fitted and saved. One point only corrects the offset.</li></ol>
<button class="lv" data-c="PH 4.01">pH 4.01</button><button class="lv" data-c="PH 7.00">pH 7.00</button><button class="lv" data-c="PH 10.01">pH 10.01</button><button class="s lv" data-c="PHCLR">Clear points</button>
</details>

<details><summary>EC rings</summary>
<p class="k">Ring resistance now @r:ec_rs:1|Ω@ → EC @f:ec:0|µS/cm@. Cell constant K = @c:ec_k:4|/cm@.</p>
<ol><li>Rinse the rings with distilled water.</li><li>Put both rings fully into a standard solution (e.g. 1413 µS/cm). Stir, wait until the resistance is steady.</li>
<li>Type the solution's value at 25 °C and its temperature now, then press <b>Calibrate</b>.</li></ol>
Standard <input name="ec_std" type="number" step="any" value="1413"> µS/cm at 25 °C, solution temperature <input name="ec_t" type="number" step="any" value="25"> °C <button class="lv" data-a="ec">Calibrate</button>
</details>

<details><summary>Supply voltage (PWR_IN)</summary>
<p class="k">PWR_IN now @f:vin:3|V@ = VSENSE @r:vsense:4|V@ × @c:vs_scale:4@.</p>
<ol><li>Measure PWR_IN with a multimeter (C1 or JP1 pin 2 to GND).</li><li>Type the meter value and press <b>Calibrate</b>.</li></ol>
Meter <input name="vin" type="number" step="any" placeholder="3.80"> V <button class="lv" data-a="vin">Calibrate</button>
</details>

<details><summary>Soil temperature probes (DS18B20)</summary>
<p class="k">Found @r:ds_n:0@ probe(s). <span data-t="dsmap"></span></p>
<table><tr><th>Bus index</th><th>Temperature</th><th></th></tr>
<tr><td>#0 <span class="k" data-t="ds0l"></span></td><td>@r:ds0:2|°C@</td><td><button class="lv" data-c="DS10 0">This is 10 cm</button><button class="lv" data-c="DS20 0">This is 20 cm</button></td></tr>
<tr><td>#1 <span class="k" data-t="ds1l"></span></td><td>@r:ds1:2|°C@</td><td><button class="lv" data-c="DS10 1">This is 10 cm</button><button class="lv" data-c="DS20 1">This is 20 cm</button></td></tr></table>
<ol><li>Hold one probe tightly in your hand for about 30 s. The index whose temperature rises is that probe.</li><li>Press the button for its depth, then assign the other probe.</li></ol>
</details>

<details><summary>Needle NTC (heat-pulse probe)</summary>
<p class="k">NTC @r:ntc_v:4|V@, @r:ntc_r:0|Ω@ → @f:tntc:2|°C@. DS18B20 10 cm @f:t10:2@ / 20 cm @f:t20:2|°C@. β = @c:ntc_beta:0@, R25 = @c:ntc_r0:0|Ω@.</p>
<ol><li>Put the needle and a DS18B20 probe (or a thermometer) together in a cup of water. Stir and wait 2 min.</li>
<li>Type the reference temperature and press <b>Match NTC</b>: R25 is corrected so the NTC reads the same.</li></ol>
Reference <input name="ntc_ref" type="number" step="any" placeholder="25.0"> °C <button class="lv" data-a="ntcref">Match NTC</button>
<h3>Or type β and R25</h3>β <input name="ntc_beta" type="number" step="any" placeholder="3950"> R25 <input name="ntc_r0" type="number" step="any" placeholder="10000"> Ω <button class="s" data-a="ntc">Save</button>
</details>

<details><summary>Tilt and alignment (ADXL345)</summary>
<p class="k">Gravity @r:gx:3@ / @r:gy:3@ / @r:gz:3|g@. Tilt from vertical @f:tilt:1|°@ (warning 10°, knocked over 45°). Alignment change since install @f:align:1|°@ (warning 5°, critical 15°). <span data-t="tiltref"></span></p>
<ol><li>The install baseline is saved automatically 10 minutes after the node is powered on, if none is saved yet.</li>
<li>After moving the node to a new place, stand it as it should stay and press <b>Save install baseline</b>.</li></ol>
<button class="lv" data-c="Z" data-q="Save the current position as the install baseline?">Save install baseline</button>
</details>

<details><summary>Heat-pulse probe</summary>
<p class="k">Needle spacing r = @c:hp_r:5|m@, heated length @c:hp_len:4|m@, solids heat capacity c<sub>s</sub> = @c:hp_cs:3@ MJ/m³K per g/cm³. Last heater resistance @f:heater_r:2|Ω@ (about 7.8 Ω expected).</p>
<ol><li>Run one heat pulse to check the heater and NTC.</li>
<li>Agar calibration: put the probe in agar-gelled water (C = 4.18 MJ/m³K), wait until the temperatures are steady, press <b>Agar calibration</b>. The spacing r is corrected and saved (about 100 s).</li>
<li>Leave at least 15 min between pulses.</li></ol>
<button class="lv" data-c="AGAR" data-q="Probe in agar-gelled water? This heats for 8 s and takes about 100 s.">Agar calibration</button><button class="lv" data-c="HP" data-q="Run a heat pulse now?">Run heat pulse</button>
<h3>Or type the values</h3>r <input name="hp_r" type="number" step="any" placeholder="0.006"> m, length <input name="hp_len" type="number" step="any" placeholder="0.035"> m, c<sub>s</sub> <input name="hp_cs" type="number" step="any" placeholder="0.80"> <button class="s" data-a="hpset">Save</button>
</details>

<details><summary>Advanced</summary>
<p>Set any value: <select name="key" style="width:auto"></select> <input name="val" type="number" step="any"> <button class="s" data-a="set">Set</button></p>
<p>Rename node: <input name="nid" style="width:80px" maxlength="7" placeholder="N02"> <button class="s" data-a="id" data-q="Rename this node? The Wi-Fi name changes after the next reset, and the gateway shows it as a new node.">Rename</button></p>
</details>
</div>
</div><div id="toast"></div>
<script>
const CK=['vs_scale','ph_v7','ph_slope','m1_dry','m1_wet','m2_dry','m2_wet','th_a','th_b','ec_k','ntc_beta','ntc_r0','hp_r','hp_len','hp_cs','leak_th'];
const ROWS={
 soil:[['Temperature 10 cm','f:t10:2','°C'],['Temperature 20 cm','f:t20:2','°C'],['Needle NTC (~30 cm)','f:tntc:2','°C'],['Moisture 10 cm (M1)','f:m1:1','%'],['Moisture 25 cm (M2)','f:m2:1','%'],['Water content θ','f:theta:3','m³/m³'],['pH','f:ph:2',''],['EC at 25 °C','f:ec:0','µS/cm']],
 head:[['Supply PWR_IN','f:vin:3','V'],['3V3 rail','r:vdd:3','V'],['Humidity inside','f:rh_in:1','%'],['Temperature inside','f:t_in:1','°C'],['Air pressure','f:p_hpa:1','hPa'],['Tilt from vertical','f:tilt:1','°'],['Alignment change','f:align:1','°'],['Leak comb','r:leak_v:3','V']],
 hp:[['Bulk density','f:hp_rho:3','g/cm³'],['Heat capacity C','f:hp_C:3','MJ/m³K'],['Diffusivity','f:hp_alpha:3','mm²/s'],['Max rise ΔTm','f:hp_dT:3','K'],['Time of max','f:hp_tm:1','s'],['Heater power','f:hp_q:1','W/m'],['Heater resistance','f:heater_r:2','Ω']],
 raw:[['VSENSE (ADC)','r:vsense:4','V'],['M1 output','r:m1_v:4','V'],['M2 output','r:m2_v:4','V'],['pH board Po','r:ph_po:4','V'],['EC ring resistance','r:ec_rs:1','Ω'],['NTC divider','r:ntc_v:4','V'],['NTC resistance','r:ntc_r:0','Ω'],['DS18B20 #0','r:ds0:2','°C'],['DS18B20 #1','r:ds1:2','°C'],['Gravity x','r:gx:3','g'],['Gravity y','r:gy:3','g'],['Gravity z','r:gz:3','g']]};
let J=null,fails=0;
const $=s=>document.querySelector(s);
const esc=s=>String(s==null?'':s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
const fmt=(v,d)=>v==null||!isFinite(v)?'–':Number(v).toFixed(d);
function ago(s){if(s==null||s<0)return 'never';if(s<60)return s+' s';if(s<3600)return Math.floor(s/60)+' min';return Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min'}
function toast(t,bad){const e=$('#toast');e.textContent=t;e.style.background=bad?'#991b1b':'#065f46';e.style.display='block';clearTimeout(e._t);e._t=setTimeout(()=>e.style.display='none',3500)}
async function get(u){const r=await fetch(u,{cache:'no-store'});return r.json()}
async function cmd(c){try{const j=await get('/api/cmd?c='+encodeURIComponent(c));toast(j.ok?'Sent: '+c:'Error: '+j.err,!j.ok);setTimeout(poll,600)}catch(e){toast('Node not reachable',1)}}
const inp=n=>$('[name="'+n+'"]').value.trim();
function num(n,label){const v=inp(n);if(v===''||!isFinite(+v)){toast('Type '+label+' first',1);return null}return v}
async function act(a){
 let v,w;
 switch(a){
 case 'live':return cmd('L'+inp('live_min'));
 case 'int':return cmd('I'+inp('int'));
 case 'thp':if((v=num('thp','θ'))!=null)cmd('THP '+v);return;
 case 'thab':if((v=num('th_a','a'))!=null&&(w=num('th_b','b'))!=null){await cmd('SET th_a '+v);cmd('SET th_b '+w)}return;
 case 'ec':if((v=num('ec_std','the standard'))!=null&&(w=num('ec_t','the temperature'))!=null)cmd('EC '+v+' '+w);return;
 case 'vin':if((v=num('vin','the meter voltage'))!=null)cmd('VIN '+v);return;
 case 'ntcref':{if((v=num('ntc_ref','the reference temperature'))==null)return;
  if(!J||J.raw.ntc_r==null){toast('No NTC reading yet',1);return}
  const r0=J.raw.ntc_r/Math.exp(J.cal.ntc_beta*(1/(+v+273.15)-1/298.15));return cmd('SET ntc_r0 '+r0.toFixed(0))}
 case 'ntc':v=inp('ntc_beta');w=inp('ntc_r0');if(v)await cmd('SET ntc_beta '+v);if(w)cmd('SET ntc_r0 '+w);if(!v&&!w)toast('Type β or R25',1);return;
 case 'hpset':{let any=0;for(const k of ['hp_r','hp_len','hp_cs']){const x=inp(k);if(x){any=1;await cmd('SET '+k+' '+x)}}if(!any)toast('Type a value',1);return}
 case 'set':if((v=num('val','a value'))!=null)cmd('SET '+inp('key')+' '+v);return;
 case 'id':v=inp('nid');if(/^[A-Za-z0-9]{1,7}$/.test(v))cmd('ID '+v);else toast('1-7 letters/digits',1);return;
 }
}
// build: value placeholders @src:key:dec|unit@ and the reading tables
function build(){
 for(const t of document.querySelectorAll('[data-rows]'))
  t.innerHTML=ROWS[t.dataset.rows].map(r=>'<tr><td>'+r[0]+'</td><td class="v"><b data-x="'+r[1]+'">–</b> <span class="u">'+r[2]+'</span></td></tr>').join('');
 const w=$('.w');w.innerHTML=w.innerHTML.replace(/@([frc]:[a-z0-9_]+:\d)(?:\|([^@]*))?@/gi,(m,x,u)=>'<b data-x="'+x+'">–</b>'+(u?' '+u:''));
 $('[name="key"]').innerHTML=CK.map(k=>'<option>'+k+'</option>').join('');
 document.addEventListener('click',e=>{const b=e.target.closest('button');if(!b||b.disabled)return;
  if(b.dataset.q&&!confirm(b.dataset.q))return;
  if(b.dataset.c)cmd(b.dataset.c);else if(b.dataset.a)act(b.dataset.a)});
}
const t=k=>$('[data-t="'+k+'"]');
function render(){
 const n=J,src={f:n.f,r:n.raw,c:n.cal};
 document.querySelectorAll('[data-x]').forEach(e=>{const[s,k,d]=e.dataset.x.split(':');const v=src[s][k];e.textContent=(k=='ec_rs'&&v!=null&&v<0)?'open':fmt(v,+d)});
 document.title='Soil Health Node '+n.id;
 t('id').textContent=n.id;
 const m=t('mode');
 if(n.busy){m.textContent='BUSY';m.className='b busy'}
 else{m.textContent=(n.nosleep?'AWAKE · sleep off':'AWAKE · '+(n.live>=60?Math.floor(n.live/60)+' min':n.live+' s'))+' · '+n.emode;m.className='b live'}
 const L=n.lora;
 t('link').textContent=(n.now||'no time yet')+' · reading #'+n.seq+' ('+ago(n.age)+' ago) · gateway: '+
  (!L.ok?'LoRa radio missing':L.age==null?'not tried yet':L.ack?'ACK '+L.rssi+' dBm, '+ago(L.age)+' ago':'no reply ('+ago(L.age)+' ago)');
 const dv=n.dev;t('dev').innerHTML=Object.keys(dv).map(k=>'<span class="'+(dv[k]?'okc':'badc')+'">'+k.toUpperCase()+(dv[k]?' ✓':' ✗')+'</span>').join(' · ');
 t('flags').innerHTML='Status: <span class="'+(n.bad?'badc':'okc')+'">'+esc(n.ftext)+'</span>';
 const bz=t('busy');bz.style.display=n.busy?'':'none';bz.textContent=n.busy?n.busy+' – the page may pause until it is done (about 100 s).':'';
 document.querySelectorAll('button.lv').forEach(b=>b.disabled=!!n.busy);
 t('sleepnote').textContent=n.nosleep?'Deep sleep is switched off (DEEP_SLEEP_ENABLE 0 in config.h): the node stays awake and this page keeps working. Readings update every second; DS18B20 and EC every 5 s. Set DEEP_SLEEP_ENABLE 1 before field use.':'The node stays awake while this page is open. When you close it (or press Sleep now) it returns to its normal cycle: a reading every '+n.interval+' min, deep sleep in between, and this Wi-Fi disappears. To get the page back, press RESET on the node (10 min of web access) or start live mode from the gateway.';
 t('queue').textContent=n.q.length?'Waiting to run: '+n.q.map(x=>x.c).join(' · '):'';
 t('result').innerHTML=n.result?'Node replied: <b>'+esc(n.result)+'</b>':'';
 t('hpage').textContent=n.hp_age!=null?'('+ago(n.hp_age)+' ago)':'(none yet)';
 t('rawage').textContent=n.age!=null?'(updated '+ago(n.age)+' ago)':'';
 const r=n.raw,c=n.cal;
 t('dsmap').textContent=c.ds_set?'Both depths assigned.':'Not assigned yet: the firmware uses bus order (#0 = 10 cm).';
 t('ds0l').textContent=r.ds_i10==0?'(10 cm)':r.ds_i20==0?'(20 cm)':'';
 t('ds1l').textContent=r.ds_i10==1?'(10 cm)':r.ds_i20==1?'(20 cm)':'';
 t('tiltref').textContent=c.tilt_ref?'Install baseline saved.':'No install baseline yet (saved automatically 10 min after power-on).';
}
async function poll(){
 try{J=await get('/api/state');fails=0;render()}
 catch(e){if(++fails>=2){const m=t('mode');m.textContent=J&&J.busy?'BUSY (heat pulse)':'NOT REACHABLE';m.className='b off';
  t('link').textContent='No answer from the node. Asleep? Press RESET on the node and join its Wi-Fi again.'}}
}
// poll every second, never two requests at once (the node serves one at a time)
let busyPoll=false;
async function tick(){if(busyPoll)return;busyPoll=true;try{await poll()}finally{busyPoll=false}}
build();tick();setInterval(tick,1000);
</script></body></html>)HTML";
