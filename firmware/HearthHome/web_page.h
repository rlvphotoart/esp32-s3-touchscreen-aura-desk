#pragma once
// Browser companion for Hearth Home. Served only over the device's local HTTPS.
static const char HEARTH_HTML[] = R"HEARTH(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Hearth Home</title>
<style>
:root{color-scheme:dark;--bg:#0d1015;--card:#161a21;--line:#252b35;--ink:#eceef2;--muted:#8b93a1;--amber:#f2b45c;--green:#5cc48c;--red:#ef6b6b;--blue:#79a8ff}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
main{max-width:980px;margin:auto;padding:24px 18px 60px}header{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:18px}
.brand{font-weight:800;letter-spacing:.18em;font-size:13px}.brand b{color:var(--amber)}.pill{font-size:13px;padding:6px 12px;border-radius:20px;background:var(--card);border:1px solid var(--line);color:var(--muted)}
nav{display:flex;gap:6px;flex-wrap:wrap;margin:0 0 20px}nav button{background:transparent;border:1px solid var(--line);color:var(--muted);margin:0;min-height:40px}nav button.on{background:var(--ink);color:var(--bg);border-color:var(--ink)}
h1{font-size:clamp(28px,5vw,44px);letter-spacing:-.03em;margin:4px 0 8px}h2{font-size:17px;margin:0 0 12px}h3{font-size:14px;margin:16px 0 6px;color:var(--muted);font-weight:600;text-transform:uppercase;letter-spacing:.08em}
p{color:var(--muted);margin:6px 0}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px}.card{background:var(--card);border:1px solid var(--line);border-radius:18px;padding:20px}
.big{font-size:38px;font-weight:650;letter-spacing:-.02em}.mid{font-size:22px;font-weight:600}.muted{color:var(--muted)}.ok{color:var(--green)}.bad{color:var(--red)}.warn{color:var(--amber)}
label{display:block;font-size:13px;color:var(--muted);margin:12px 0 6px}input,select,button,textarea{font:inherit;border-radius:12px;min-height:44px}
input,select,textarea{width:100%;padding:10px 12px;background:#0f1218;color:var(--ink);border:1px solid var(--line)}input[type=checkbox]{width:auto;min-height:0}
button{background:var(--amber);color:#1b1408;border:0;padding:10px 16px;font-weight:650;cursor:pointer;margin-top:12px}button.ghost{background:#202631;color:var(--ink)}button.danger{background:#3a1d22;color:#ffb3b3}button.small{min-height:34px;padding:6px 12px;margin:0;font-size:13px}
button:disabled{opacity:.5;cursor:wait}.row{display:flex;gap:10px;align-items:center}.row>*{flex:1}.row>.fit{flex:0 0 auto}
ul.items{list-style:none;padding:0;margin:8px 0}ul.items li{display:flex;align-items:center;gap:10px;padding:10px 0;border-bottom:1px solid var(--line)}ul.items li .t{flex:1}ul.items li.done .t{color:var(--muted);text-decoration:line-through}
.badge{font-size:12px;padding:3px 9px;border-radius:10px;background:#232a35;color:var(--muted);white-space:nowrap}.badge.today{background:#3b2c12;color:var(--amber)}.badge.over{background:#3a1d22;color:var(--red)}.badge.new{background:#14324a;color:var(--blue)}
table{width:100%;border-collapse:collapse;font-size:14px}td,th{padding:9px 6px;border-bottom:1px solid var(--line);text-align:left;vertical-align:middle}th{color:var(--muted);font-weight:600;font-size:12px;text-transform:uppercase;letter-spacing:.06em}
.bars{display:flex;gap:3px;align-items:flex-end;height:54px;margin:10px 0 4px}.bars i{flex:1;background:var(--green);border-radius:3px;min-height:3px}.bars i.mid{background:var(--amber)}.bars i.low{background:var(--red)}.bars i.none{background:#262c36}
.notice{padding:12px 14px;border-radius:12px;background:#1b2130;margin:14px 0;min-height:20px}.notice.bad{background:#3a1d22;color:#ffc2c2}.notice:empty{display:none}
.hide{display:none!important}.pair{max-width:440px;margin:10vh auto}code{background:#0f1218;padding:2px 6px;border-radius:6px}footer{margin-top:28px;font-size:12px;color:var(--muted)}
</style>
<main>
<section id="pair" class="card pair"><div class="brand"><b>HEARTH</b> HOME</div><h1>Your home,<br>at the door.</h1><p>Enter the six-digit code shown on the display under Settings → Browser.</p><form id="pairform"><label for="code">Pairing code</label><input id="code" type="password" inputmode="numeric" pattern="[0-9]{6}" maxlength="6" autocomplete="one-time-code" required><button>Pair this browser</button><div id="pairnote" class="notice"></div></form><p style="font-size:13px">The display uses its own local certificate. Continue only at the address shown on the display.</p></section>
<section id="app" class="hide">
<header><div class="brand"><b>HEARTH</b> HOME</div><span id="conn" class="pill">Connecting…</span></header>
<nav id="tabs"><button data-tab="today" class="on">Today</button><button data-tab="lists">Lists</button><button data-tab="due">Due</button><button data-tab="net">Network</button><button data-tab="settings">Settings</button></nav>
<div id="notice" class="notice"></div>

<div data-panel="today">
<div class="grid">
<div class="card"><h2>Now</h2><div id="clock" class="big">--:--</div><p id="date"></p><div id="wx" class="mid">—</div><p id="wxnote"></p></div>
<div class="card"><h2>Commute</h2><div id="cm" class="big">—</div><p id="cmnote">Waiting for the route service.</p><p id="cmroute" style="font-size:13px"></p><button class="ghost small" id="cmrefresh">Recalculate route</button></div>
<div class="card"><h2>Before you leave</h2><p>Items on the door checklist. One per line, up to eight. Ticks reset every morning at 04:00.</p><textarea id="checks" rows="6"></textarea><button id="savechecks">Save checklist</button></div>
<div class="card"><h2>Coming up</h2><ul id="upcoming" class="items"></ul></div>
</div></div>

<div data-panel="lists" class="hide"><div class="grid">
<div class="card"><h2>Shopping</h2><form class="row add" data-kind="0"><input maxlength="47" placeholder="Add an item" required><button class="fit">Add</button></form><ul id="list0" class="items"></ul><button class="ghost small" data-clear="0">Remove checked</button></div>
<div class="card"><h2>To-do</h2><form class="row add" data-kind="1"><input maxlength="47" placeholder="Add a task" required><button class="fit">Add</button></form><ul id="list1" class="items"></ul><button class="ghost small" data-clear="1">Remove checked</button></div>
</div></div>

<div data-panel="due" class="hide"><div class="grid">
<div class="card" style="grid-column:1/-1"><h2>Reminders, bills and bins</h2><table><thead><tr><th>Item</th><th>Repeats</th><th>Next</th><th></th></tr></thead><tbody id="duebody"></tbody></table></div>
<form id="dueform" class="card"><h2 id="dueformtitle">Add an item</h2><input type="hidden" id="dueid" value="0">
<div class="row"><div><label>Type</label><select id="duekind"><option value="reminder">Reminder</option><option value="bill">Bill</option><option value="bin">Bin collection</option></select></div><div><label>Title</label><input id="duetitle" maxlength="31" required placeholder="Water the plants"></div></div>
<div id="amountrow"><label>Amount (RON, optional)</label><input id="dueamount" type="number" min="0" step="0.01"></div>
<div class="row"><div><label>Repeats</label><select id="duerepeat"><option value="once">Once</option><option value="days">Every N days</option><option value="monthly">Monthly</option><option value="weekly">Weekly</option></select></div><div id="intervalrow"><label id="intervallabel">Every</label><input id="dueinterval" type="number" min="1" max="730" value="7"></div></div>
<div class="row"><div id="monthdayrow"><label>Day of month</label><input id="duemonthday" type="number" min="1" max="31" value="1"></div><div id="weekdayrow"><label>Weekday</label><select id="dueweekday"><option value="1">Monday</option><option value="2">Tuesday</option><option value="3">Wednesday</option><option value="4">Thursday</option><option value="5">Friday</option><option value="6">Saturday</option><option value="0">Sunday</option></select></div></div>
<label id="anchorlabel">Starting</label><input id="dueanchor" type="date" required>
<div class="row"><button>Save</button><button type="button" class="ghost fit" id="duecancel">Clear</button></div></form>
<div class="card"><h2>How items behave</h2><p><b>Every N days</b> restarts from the day you tick it — ideal for plants or filters.</p><p><b>Monthly</b> and <b>weekly</b> items keep their calendar date. Paying a bill early closes that month.</p><p><b>Bins</b> follow the calendar, never go overdue, and the display reminds you the evening before.</p></div>
</div></div>

<div data-panel="net" class="hide"><div class="grid">
<div class="card"><h2>Internet</h2><div id="netstate" class="big">—</div><p id="netnote"></p><div id="bars" class="bars"></div><p style="font-size:12px">Availability per hour, last 24 hours</p></div>
<div class="card"><h2>Speed</h2><div id="speed" class="big">—</div><p id="speednote"></p><button id="speedtest" class="ghost">Run speed test</button><p style="font-size:12px">Download measured by the display over 2.4 GHz Wi-Fi and TLS. It shows what this spot in the house gets, and is usually lower than your line speed.</p></div>
<div class="card"><h2>Outages</h2><ul id="outages" class="items"></ul></div>
<form id="guestform" class="card"><h2>Guest Wi-Fi</h2><p>Shown as a QR code on the display so visitors can join by pointing their camera.</p><label>Network name</label><input id="gssid" maxlength="32"><label>Password (empty for an open network)</label><input id="gpass" maxlength="63" autocomplete="off"><button>Save guest network</button></form>
<div class="card" style="grid-column:1/-1"><div class="row"><h2 style="margin:0">Devices on your network</h2><button class="ghost small fit" id="scan">Scan now</button><button class="ghost small fit" id="ackall">Mark all as known</button></div><p id="scannote"></p><table><thead><tr><th>Name</th><th>Address</th><th>Hardware</th><th>Last seen</th><th></th></tr></thead><tbody id="devbody"></tbody></table></div>
</div></div>

<div data-panel="settings" class="hide"><div class="grid">
<form id="commuteform" class="card"><h2>Commute</h2><p>Driving time comes from OpenStreetMap routing. It has no live traffic, so treat it as the typical drive.</p><label>Destination</label><input id="cdest" maxlength="120" required><label>Start from (street address; empty uses your city centre)</label><input id="corigin" maxlength="120" placeholder="e.g. Strada Exemplu 10, Bucharest"><button>Save commute</button><p id="cresolved" style="font-size:13px"></p></form>
<form id="settingsform" class="card"><h2>Display</h2><label>Weather city</label><input id="city" maxlength="47"><label>Brightness <span id="bval"></span></label><input id="bright" type="range" min="10" max="100"><label class="row"><input type="checkbox" id="alwayson" class="fit"> Always on (otherwise dims after three minutes)</label><label class="row"><input type="checkbox" id="nightdim" class="fit"> Night mode: very dim from 23:00 to 06:00 until touched</label><button>Save display settings</button></form>
<form id="wifiform" class="card"><h2>Wi-Fi</h2><label>Network</label><input id="ssid" maxlength="32" required><label>Password</label><input id="password" type="password" maxlength="63" autocomplete="off"><button>Connect</button></form>
<form id="otaform" class="card"><h2>Firmware</h2><p id="fw"></p><p>Upload a Hearth Home or AURA Desk application <code>.bin</code>. The previous version stays available: if the new one fails its startup checks, the display returns to it automatically.</p><input id="binary" type="file" accept=".bin,application/octet-stream" required><button id="upload">Install update</button><progress id="progress" max="100" value="0" class="hide" style="width:100%"></progress><p id="otastate"></p></form>
<div class="card"><h2>Device</h2><pre id="health" style="white-space:pre-wrap;font-size:13px;color:var(--muted)"></pre><button class="ghost" id="export">Export household data</button></div>
</div></div>
<footer>Weather: Open-Meteo (regional model). Routes: OSRM / OpenStreetMap contributors. Places: Nominatim. Speed: Cloudflare.</footer>
</section></main>
<script>
const $=id=>document.getElementById(id);let csrf='',busy=false,S=null,H=null,N=null,first=true;
const WD=['Sun','Mon','Tue','Wed','Thu','Fri','Sat'];
function esc(s){return String(s??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]))}
function note(m,bad){const n=$('notice');n.textContent=m||'';n.className='notice'+(bad?' bad':'');if(m&&!bad)setTimeout(()=>{if(n.textContent===m)n.textContent=''},5000)}
function dayToIso(d){return new Date(d*86400000).toISOString().slice(0,10)}
function isoToDay(s){const [y,m,d]=s.split('-').map(Number);return Math.round(Date.UTC(y,m-1,d)/86400000)}
function dayLabel(n,today){if(n<0)return'—';const dl=n-today;if(dl<0)return Math.abs(dl)+(dl==-1?' day':' days')+' overdue';if(dl==0)return'Today';if(dl==1)return'Tomorrow';const dt=new Date(n*86400000);return dl<7?WD[dt.getUTCDay()]:dt.toLocaleDateString(undefined,{day:'numeric',month:'short',timeZone:'UTC'})}
function badge(n,today){const dl=n-today;return '<span class="badge'+(dl<0?' over':dl==0?' today':'')+'">'+esc(dayLabel(n,today))+'</span>'}
function ago(t){if(!t)return'never';const s=Math.max(0,Date.now()/1000-t);if(s<90)return'just now';if(s<5400)return Math.round(s/60)+' min ago';if(s<172800)return Math.round(s/3600)+' h ago';return Math.round(s/86400)+' days ago'}
function dur(s){if(s<90)return s+' s';if(s<5400)return Math.round(s/60)+' min';return (s/3600).toFixed(1)+' h'}
async function api(path,method='GET',data){const o={method,credentials:'same-origin',cache:'no-store',headers:{}};if(method!=='GET'){o.headers['X-Hearth-CSRF']=csrf;o.headers['Content-Type']='application/json';o.body=JSON.stringify(data||{})}
 const c=new AbortController(),t=setTimeout(()=>c.abort(),15000);o.signal=c.signal;let r;try{r=await fetch(path,o)}catch(e){throw Error(e.name==='AbortError'?'The display did not answer in time.':'Cannot reach the display. Check Wi-Fi and power.')}finally{clearTimeout(t)}
 let j={};try{j=await r.json()}catch(e){}if(r.status===401){csrf='';$('pair').classList.remove('hide');$('app').classList.add('hide')}if(!r.ok)throw Error(j.error||'Please try again.');return j}
function repeatText(d){if(d.repeat==='once')return'Once';if(d.repeat==='days')return'Every '+(d.interval==1?'day':d.interval+' days');if(d.repeat==='monthly')return'Monthly on day '+d.monthDay;return(d.interval==1?'Every ':'Every '+d.interval+' weeks on ')+['Sunday','Monday','Tuesday','Wednesday','Thursday','Friday','Saturday'][d.weekday]}
function renderHub(){if(!H)return;const today=H.today;
 for(const k of [0,1]){const items=H[k?'todo':'shopping']||[];$('list'+k).innerHTML=items.length?items.map(i=>'<li class="'+(i.done?'done':'')+'"><input type="checkbox" data-toggle="'+k+':'+i.id+'" '+(i.done?'checked':'')+'><span class="t">'+esc(i.text)+'</span><button class="ghost small" data-remove="'+k+':'+i.id+'">✕</button></li>').join(''):'<li><span class="t muted">Nothing here yet.</span></li>'}
 const due=H.due||[];$('duebody').innerHTML=due.length?due.map(d=>'<tr><td>'+esc(d.title)+(d.kind==='bill'&&d.amount!=null?' <span class="muted">· '+Number(d.amount).toFixed(2)+' RON</span>':'')+(d.kind==='bin'?' <span class="badge">bin</span>':'')+'</td><td class="muted">'+esc(repeatText(d))+'</td><td>'+(d.next>=0?badge(d.next,today):'<span class="badge">Completed</span>')+'</td><td style="white-space:nowrap;text-align:right">'+(d.kind!=='bin'&&d.next>=0?'<button class="small" data-done="'+d.id+'">Done</button> ':'')+(d.lastDone>=0&&d.kind!=='bin'?'<button class="ghost small" data-undo="'+d.id+'">Undo</button> ':'')+'<button class="ghost small" data-edit="'+d.id+'">Edit</button> <button class="danger small" data-del="'+d.id+'">✕</button></td></tr>').join(''):'<tr><td colspan="4" class="muted">Add bills, recurring chores and bin days below.</td></tr>';
 const up=due.filter(d=>d.next>=0&&d.next-today<=7);$('upcoming').innerHTML=up.length?up.map(d=>'<li><span class="t">'+esc(d.title)+'</span>'+badge(d.kind==='bin'?d.next:d.next,today)+'</li>').join(''):'<li><span class="t muted">Nothing due in the next seven days.</span></li>';
 if(document.activeElement!==$('checks'))$('checks').value=(H.checks||[]).map(c=>c.text).join('\n')}
function renderStatus(){const s=S;$('conn').textContent=(s.internetAvailable?'Online':s.wifiConnected?'Router connected':'Offline')+' · '+s.ip;
 $('clock').textContent=s.timeSynced?s.clock:'--:--';$('date').textContent=s.timeSynced?s.date:'Waiting for network time';
 $('wx').textContent=s.weatherValid?Math.round(s.temperature)+'° · feels '+Math.round(s.feelsLike)+'°':'—';
 $('wxnote').textContent=s.weatherValid?(s.city+' · rain chance next 6 h: '+(s.rainNext6h==null?'unknown':Math.round(s.rainNext6h)+'%')):'Waiting for weather';
 const c=s.commute;$('cm').textContent=c.valid?c.minutes+' min':'—';$('cmnote').textContent=c.valid?(c.km.toFixed(0)+' km · typical drive, no live traffic · '+(c.ageMinutes<0?'saved':'updated '+(c.ageMinutes?c.ageMinutes+' min ago':'just now'))):(c.error||'Waiting for the route service.');
 $('cmroute').textContent=(c.origin||'')+' → '+(c.destination||'')+(c.originApproximate?' (start is the city centre; add your street in Settings)':'');
 $('fw').textContent='Running '+s.firmware+'.';$('health').textContent='Address    '+s.ip+'\nWi-Fi      '+s.ssid+' · '+s.rssi+' dBm\nUptime     '+Math.round(s.uptimeSeconds/60)+' min\nFree heap  '+s.freeHeap+' B (min '+s.minimumHeap+' B)\nReset      '+s.resetReason;
 if(first){$('city').value=s.city;$('bright').value=s.brightness;$('bval').textContent=s.brightness+'%';$('alwayson').checked=!!s.alwaysOnDisplay;$('nightdim').checked=!!s.nightDim;$('ssid').value=s.ssid;$('cdest').value=s.commuteConfig.destination||'';$('corigin').value=s.commuteConfig.origin||'';first=false}
 $('cresolved').textContent=s.commuteConfig.destinationName?'Destination resolved as: '+s.commuteConfig.destinationName:'Destination not resolved yet.'}
function renderNet(){const n=N;if(!n)return;const on=n.online;$('netstate').innerHTML=n.monitoring?(on?'<span class="ok">Online</span>':'<span class="bad">Down</span>'):'<span class="muted">Starting</span>';
 $('netnote').textContent=(n.latencyMs>=0?'Latency '+n.latencyMs+' ms · ':'')+'24 h availability '+(n.uptime24==null?'—':n.uptime24.toFixed(2)+'%')+' · 7 days '+(n.uptime7d==null?'—':n.uptime7d.toFixed(2)+'%');
 $('bars').innerHTML=(n.hourly||[]).map(v=>'<i class="'+(v==255?'none':v>=99?'':v>=90?'mid':'low')+'" style="height:'+(v==255?6:Math.max(6,v*.54))+'px" title="'+(v==255?'no data':v+'%')+'"></i>').join('');
 $('speed').textContent=n.speedMbps==null?'—':n.speedMbps.toFixed(1)+' Mbps';$('speednote').textContent=n.speedRunning?'Measuring…':(n.speedAt?'Measured '+ago(n.speedAt)+'. ':'')+(n.speedNote||'');$('speedtest').disabled=!!n.speedRunning;
 const o=n.outages||[];$('outages').innerHTML=o.length?o.map(x=>'<li><span class="t">'+new Date(x.start*1000).toLocaleString(undefined,{weekday:'short',hour:'2-digit',minute:'2-digit',day:'numeric',month:'short'})+' · '+(x.cause?'Wi-Fi lost':'Internet unreachable')+'</span><span class="badge'+(x.ongoing?' over':'')+'">'+(x.ongoing?'ongoing · ':'')+dur(x.seconds)+'</span></li>').join(''):'<li><span class="t muted">No outages recorded.</span></li>';
 $('scannote').textContent=n.scanning?'Scanning the network…':(n.scanAt?n.onlineCount+' online now · '+n.newCount+' new · last scan '+ago(n.scanAt)+'. Phones asleep may not answer every scan.':'The first scan runs shortly after the display is online.');
 $('devbody').innerHTML=(n.devices||[]).map(d=>'<tr><td><input value="'+esc(d.name)+'" data-name="'+d.mac+'" maxlength="23" placeholder="'+(d.self?'This display':d.gateway?'Router':'Unnamed device')+'" style="min-height:34px;padding:4px 8px">'+(d.known?'':' <span class="badge new">new</span>')+'</td><td class="'+(d.online?'':'muted')+'">'+esc(d.ip)+'</td><td class="muted" style="font-family:monospace;font-size:12px">'+esc(d.mac)+'</td><td class="muted">'+(d.online?'<span class="ok">online</span>':ago(d.lastSeen))+'</td><td>'+(d.self?'':'<button class="danger small" data-forget="'+d.mac+'">✕</button>')+'</td></tr>').join('');
 if(document.activeElement!==$('gssid')&&document.activeElement!==$('gpass')&&!$('gssid').dataset.loaded){$('gssid').value=n.guestSsid||'';$('gpass').value=n.guestPass||'';$('gssid').dataset.loaded=1}}
async function refresh(){if(busy||!csrf)return;try{S=await api('/api/status');csrf=S.csrf||csrf;H=S.hub;renderStatus();renderHub();N=await api('/api/net');renderNet()}catch(e){note(e.message,true)}}
async function act(path,body,msg){busy=true;try{const r=await api(path,'POST',body);if(r.hub){H=r.hub;renderHub()}if(r.net){N=r.net;renderNet()}if(msg)note(msg)}catch(e){note(e.message,true)}finally{busy=false}}
$('pairform').onsubmit=async e=>{e.preventDefault();try{const r=await api('/api/pair','POST',{code:$('code').value});csrf=r.csrf;$('code').value='';$('pair').classList.add('hide');$('app').classList.remove('hide');first=true;await refresh();resetDue()}catch(x){$('pairnote').textContent=x.message;$('pairnote').className='notice bad'}};
$('tabs').onclick=e=>{const t=e.target.dataset.tab;if(!t)return;for(const b of $('tabs').children)b.classList.toggle('on',b.dataset.tab===t);for(const p of document.querySelectorAll('[data-panel]'))p.classList.toggle('hide',p.dataset.panel!==t)};
for(const f of document.querySelectorAll('form.add'))f.onsubmit=e=>{e.preventDefault();const i=f.querySelector('input');act('/api/hub',{op:'listAdd',kind:+f.dataset.kind,text:i.value}).then(()=>{i.value='';i.focus()})};
document.body.addEventListener('click',e=>{const d=e.target.dataset;if(!d)return;
 if(d.toggle){const[k,id]=d.toggle.split(':');act('/api/hub',{op:'listToggle',kind:+k,id:+id})}
 else if(d.remove){const[k,id]=d.remove.split(':');act('/api/hub',{op:'listRemove',kind:+k,id:+id})}
 else if(d.clear!=null&&d.clear!==''){act('/api/hub',{op:'listClear',kind:+d.clear},'Checked items removed.')}
 else if(d.done)act('/api/hub',{op:'dueDone',id:+d.done},'Marked as done.');else if(d.undo)act('/api/hub',{op:'dueUndo',id:+d.undo});
 else if(d.del){if(confirm('Remove this item?'))act('/api/hub',{op:'dueRemove',id:+d.del},'Removed.')}
 else if(d.edit)editDue(+d.edit);else if(d.forget){if(confirm('Forget this device? It will appear as new if it is seen again.'))act('/api/net',{op:'forget',mac:d.forget})}});
document.body.addEventListener('change',e=>{if(e.target.dataset.name!=null)act('/api/net',{op:'name',mac:e.target.dataset.name,name:e.target.value.trim()},'Device name saved.')});
function syncDueForm(){const k=$('duekind').value,r=$('duerepeat');if(k==='bin'){r.value='weekly';r.disabled=true}else r.disabled=false;const rep=r.value;
 $('amountrow').classList.toggle('hide',k!=='bill');$('intervalrow').classList.toggle('hide',!(rep==='days'||rep==='weekly'));$('intervallabel').textContent=rep==='weekly'?'Every N weeks':'Every N days';
 $('monthdayrow').classList.toggle('hide',rep!=='monthly');$('weekdayrow').classList.toggle('hide',rep!=='weekly');$('anchorlabel').textContent=rep==='once'?'Date':'Starting from'}
$('duekind').onchange=$('duerepeat').onchange=syncDueForm;
function resetDue(){$('dueid').value=0;$('dueformtitle').textContent='Add an item';$('dueform').reset();$('dueanchor').value=H&&H.today>=0?dayToIso(H.today):'';$('dueinterval').value=7;syncDueForm()}
$('duecancel').onclick=resetDue;
function editDue(id){const d=(H.due||[]).find(x=>x.id===id);if(!d)return;$('dueid').value=d.id;$('dueformtitle').textContent='Edit '+d.title;$('duekind').value=d.kind;$('duetitle').value=d.title;$('dueamount').value=d.amount??'';$('duerepeat').value=d.repeat;$('dueinterval').value=d.interval;$('duemonthday').value=d.monthDay;$('dueweekday').value=d.weekday;$('dueanchor').value=dayToIso(d.anchor);syncDueForm();$('dueform').scrollIntoView({behavior:'smooth'})}
$('dueform').onsubmit=e=>{e.preventDefault();const rep=$('duekind').value==='bin'?'weekly':$('duerepeat').value;const a=$('dueamount').value;
 act('/api/hub',{op:'dueSave',item:{id:+$('dueid').value,kind:$('duekind').value,title:$('duetitle').value,amount:a===''?null:+a,repeat:rep,interval:+$('dueinterval').value||1,monthDay:+$('duemonthday').value||1,weekday:+$('dueweekday').value,anchor:isoToDay($('dueanchor').value)}},'Saved.').then(()=>{if(!$('notice').classList.contains('bad'))resetDue()})};
$('savechecks').onclick=()=>act('/api/hub',{op:'checksSet',items:$('checks').value.split('\n').map(s=>s.trim()).filter(Boolean).slice(0,8)},'Checklist saved.');
$('cmrefresh').onclick=()=>saveCommute(S.commuteConfig.destination||$('cdest').value.trim(),S.commuteConfig.origin||'');
// The display's TLS 1.2 stack cannot reach the TLS 1.3-only routing servers, so the
// browser computes the typical drive once and hands it to the display.
async function geocode(q){const c=new AbortController();setTimeout(()=>c.abort(),15000);const r=await fetch('https://nominatim.openstreetmap.org/search?format=jsonv2&limit=1&q='+encodeURIComponent(q),{signal:c.signal});const j=await r.json();if(!j.length)throw Error('Place not found: '+q+'. Try a fuller address.');return{lat:+j[0].lat,lon:+j[0].lon,name:j[0].display_name.split(',').slice(0,2).join(',').trim().slice(0,47)}}
async function osrm(o,d){for(const base of['https://routing.openstreetmap.de/routed-car/route/v1/driving/','https://router.project-osrm.org/route/v1/driving/']){try{const c=new AbortController();setTimeout(()=>c.abort(),15000);const j=await (await fetch(base+o.lon+','+o.lat+';'+d.lon+','+d.lat+'?overview=false&alternatives=false&steps=false',{signal:c.signal})).json();if(j.code==='Ok'&&j.routes&&j.routes[0])return{minutes:j.routes[0].duration/60,km:j.routes[0].distance/1000}}catch(e){}}throw Error('The route services did not answer. Try again in a minute.')}
async function saveCommute(dest,origin){const body={destination:dest,origin:origin};
 try{note('Finding the route…');const d=await geocode(dest);const o=origin?await geocode(origin):{lat:S.latitude,lon:S.longitude,name:S.city};const r=await osrm(o,d);
  Object.assign(body,{destLat:d.lat,destLon:d.lon,destinationName:d.name,originLat:o.lat,originLon:o.lon,originName:o.name,minutes:Math.round(r.minutes*10)/10,km:Math.round(r.km*10)/10});
  await act('/api/commute',body,'Saved: '+Math.round(r.minutes)+' min, '+r.km.toFixed(0)+' km to '+d.name+'.')}
 catch(e){await act('/api/commute',body,e.message+' The display will keep trying on its own.')}}
$('commuteform').onsubmit=e=>{e.preventDefault();saveCommute($('cdest').value.trim(),$('corigin').value.trim())};
$('bright').oninput=()=>$('bval').textContent=$('bright').value+'%';
$('settingsform').onsubmit=e=>{e.preventDefault();act('/api/settings',{city:$('city').value.trim(),brightness:+$('bright').value,alwaysOnDisplay:$('alwayson').checked,nightDim:$('nightdim').checked},'Display settings saved.')};
$('wifiform').onsubmit=e=>{e.preventDefault();act('/api/wifi',{ssid:$('ssid').value,password:$('password').value},'Connecting. If the address changes, open the new one shown on the display.');$('password').value=''};
$('guestform').onsubmit=e=>{e.preventDefault();act('/api/net',{op:'guest',ssid:$('gssid').value.trim(),password:$('gpass').value},'Guest network saved. Open Network → Guest Wi-Fi on the display.')};
$('speedtest').onclick=()=>act('/api/net',{op:'speed'},'Speed test started. It takes about 15 seconds.');$('scan').onclick=()=>act('/api/net',{op:'scan'},'Scan started.');$('ackall').onclick=()=>act('/api/net',{op:'ackAll'});
$('export').onclick=async()=>{try{const d=await api('/api/hub');const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([JSON.stringify(d,null,2)],{type:'application/json'}));a.download='hearth-household.json';a.click()}catch(e){note(e.message,true)}};
$('otaform').onsubmit=e=>{e.preventDefault();const f=$('binary').files[0];if(!f||f.size<1024||f.size>5242880){note('Choose an application .bin between 1 KB and 5 MB.',true);return}busy=true;$('upload').disabled=true;$('progress').classList.remove('hide');$('otastate').textContent='Uploading. Keep the display powered.';
 const x=new XMLHttpRequest();x.open('POST','/api/ota');x.setRequestHeader('Content-Type','application/octet-stream');x.setRequestHeader('X-Hearth-CSRF',csrf);x.upload.onprogress=p=>{if(p.lengthComputable)$('progress').value=Math.round(p.loaded*100/p.total)};
 x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}if(x.status===200){$('otastate').textContent='Verified. The display is restarting into the new version; pair again in about a minute.'}else{$('otastate').textContent=j.error||'Update failed. The current version is still running.';busy=false;$('upload').disabled=false}};
 x.onerror=()=>{$('otastate').textContent='Upload interrupted. The current version is still running.';busy=false;$('upload').disabled=false};x.send(f)};
setInterval(refresh,10000);api('/api/status').then(s=>{csrf=s.csrf;S=s;H=s.hub;$('pair').classList.add('hide');$('app').classList.remove('hide');renderStatus();renderHub();resetDue();return api('/api/net')}).then(n=>{N=n;renderNet()}).catch(()=>{});
</script></html>)HEARTH";
