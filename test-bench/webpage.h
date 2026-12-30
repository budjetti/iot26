// Web page served by the ESP32. Edit freely - it's plain HTML/CSS/JS.
#pragma once

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Vibration Test Bench</title>
<style>
  :root { --bg:#14171c; --card:#1e232b; --line:#2e3540; --text:#e6e9ee; --dim:#8b95a3;
          --accent:#3fa7ff; --go:#2fbf71; --stop:#e5484d; }
  * { box-sizing:border-box; }
  body { margin:0; font-family:system-ui,sans-serif; background:var(--bg); color:var(--text); }
  main { max-width:720px; margin:0 auto; padding:16px; }
  h1 { font-size:1.3rem; margin:4px 0 16px; }
  h2 { font-size:1.05rem; margin:0 0 12px; }
  small { color:var(--dim); font-weight:normal; }
  .card { background:var(--card); border:1px solid var(--line); border-radius:10px; padding:16px; margin-bottom:16px; }
  .row { display:flex; gap:8px; flex-wrap:wrap; align-items:center; margin-top:12px; }
  label { display:block; margin:8px 0; color:var(--dim); font-size:.9rem; }
  input, select { background:var(--bg); color:var(--text); border:1px solid var(--line);
                  border-radius:6px; padding:6px 8px; font-size:1rem; }
  label input { display:block; width:100%; margin-top:4px; }
  button { background:var(--line); color:var(--text); border:0; border-radius:6px;
           padding:8px 14px; font-size:.95rem; cursor:pointer; }
  button.go { background:var(--go); } button.stop { background:var(--stop); }
  button.x { background:none; color:var(--dim); padding:4px 8px; }
  table { width:100%; border-collapse:collapse; margin-top:8px; }
  th { text-align:left; color:var(--dim); font-weight:normal; font-size:.85rem; padding:4px; }
  td { padding:3px 4px; } td input { width:100%; }
  td:first-child { color:var(--dim); width:28px; }
  .status { font-size:1.1rem; margin-bottom:10px; }
  .bar { height:14px; background:var(--bg); border-radius:7px; overflow:hidden; flex:1; }
  .bar div { height:100%; background:var(--accent); width:0; transition:width .2s; }
  .meter { display:flex; align-items:center; gap:10px; margin:6px 0; }
  .meter span:first-child { width:52px; color:var(--dim); }
  .meter span:last-child { width:42px; text-align:right; }
  .msg { color:var(--dim); font-size:.9rem; min-height:1.2em; margin-top:6px; }
</style>
</head>
<body>
<main>
  <h1>Vibration Test Bench</h1>

  <div class="card">
    <div class="status" id="status">Connecting…</div>
    <div class="meter"><span>Left</span><div class="bar"><div id="barL"></div></div><span id="valL">0%</span></div>
    <div class="meter"><span>Right</span><div class="bar"><div id="barR"></div></div><span id="valR">0%</span></div>
    <div class="meter"><span>Pot</span><div class="bar"><div id="barP"></div></div><span id="valP">0%</span></div>
    <div class="row">
      <button class="stop" onclick="post('/api/stop')">Stop</button>
      <select id="manualMotor">
        <option value="0">Left (large)</option>
        <option value="1">Right (small)</option>
        <option value="2">Both</option>
      </select>
      <button onclick="post('/api/manual',{motor:document.getElementById('manualMotor').value})">Manual mode</button>
    </div>
  </div>

  <div id="profiles"></div>
</main>

<script>
let maxSteps = 20, profileNames = [];

async function post(url, data = {}) {
  try {
    const r = await fetch(url, { method:'POST', body:new URLSearchParams(data) });
    return r;
  } catch (e) { return { ok:false, text:async()=>'connection lost' }; }
}

async function loadProfiles() {
  const r = await fetch('/api/profiles');
  const d = await r.json();
  maxSteps = d.maxSteps;
  const c = document.getElementById('profiles');
  c.innerHTML = '';
  d.profiles.forEach((p, i) => {
    profileNames[i] = p.name;
    const card = document.createElement('div');
    card.className = 'card';
    card.innerHTML = `
      <h2>Profile ${i+1} <small>(button ${i+1})</small></h2>
      <label>Name <input id="n${i}" maxlength="23"></label>
      <label>Repeats <small>(0 = loop until stopped)</small>
        <input id="r${i}" type="number" min="0" max="255"></label>
      <table>
        <thead><tr><th>#</th><th>Left %</th><th>Right %</th><th>Time (s)</th><th></th></tr></thead>
        <tbody id="t${i}"></tbody>
      </table>
      <div class="row">
        <button onclick="addStep(${i})">+ Step</button>
        <button onclick="save(${i})">Save</button>
        <button class="go" onclick="run(${i})">Save &amp; run</button>
      </div>
      <div class="msg" id="m${i}"></div>`;
    c.appendChild(card);
    document.getElementById('n'+i).value = p.name;
    document.getElementById('r'+i).value = p.repeats;
    p.steps.forEach(s => addStep(i, s));
  });
}

function addStep(i, s = { l:50, r:0, ms:5000 }) {
  const tb = document.getElementById('t'+i);
  if (tb.rows.length >= maxSteps) { msg(i, `Max ${maxSteps} steps`); return; }
  const tr = tb.insertRow();
  tr.innerHTML = `<td></td>
    <td><input type="number" min="0" max="100" value="${s.l}"></td>
    <td><input type="number" min="0" max="100" value="${s.r}"></td>
    <td><input type="number" min="0.05" step="0.05" value="${s.ms/1000}"></td>
    <td><button class="x" title="Remove">✕</button></td>`;
  tr.querySelector('.x').onclick = () => { tr.remove(); renumber(i); };
  renumber(i);
}

function renumber(i) {
  [...document.getElementById('t'+i).rows].forEach((r, k) => r.cells[0].textContent = k+1);
}

function msg(i, text) { document.getElementById('m'+i).textContent = text; }

const pct = v => Math.max(0, Math.min(100, Math.round(Number(v) || 0)));

async function save(i) {
  const rows = [...document.getElementById('t'+i).rows];
  if (!rows.length) { msg(i, 'Add at least one step'); return false; }
  const steps = rows.map(r => {
    const v = [...r.querySelectorAll('input')].map(x => x.value);
    const ms = Math.max(50, Math.round((parseFloat(v[2]) || 0) * 1000));
    return `${pct(v[0])},${pct(v[1])},${ms}`;
  }).join(';');
  const name = document.getElementById('n'+i).value;
  const r = await post('/api/profiles', {
    id:i, name, repeats:document.getElementById('r'+i).value || 0, steps });
  if (r.ok) { profileNames[i] = name; msg(i, 'Saved ✓'); }
  else msg(i, 'Error: ' + await r.text());
  return r.ok;
}

async function run(i) {
  if (await save(i)) await post('/api/run', { id:i });
}

function setBar(id, v) {
  document.getElementById('bar'+id).style.width = v + '%';
  document.getElementById('val'+id).textContent = v + '%';
}

async function poll() {
  try {
    const s = await (await fetch('/api/status')).json();
    let t = 'Idle';
    if (s.mode === 'profile')
      t = `Running: ${profileNames[s.profile] || 'Profile '+(s.profile+1)} — step ${s.step+1}, round ${s.repeat+1}`;
    else if (s.mode === 'manual')
      t = 'Manual mode — ' + ['left motor','right motor','both motors'][s.manualMotor];
    document.getElementById('status').textContent = t;
    setBar('L', s.left); setBar('R', s.right); setBar('P', s.pot);
  } catch (e) {
    document.getElementById('status').textContent = 'Disconnected — check WiFi';
  }
  setTimeout(poll, 500);
}

loadProfiles().then(poll);
</script>
</body>
</html>
)rawliteral";
