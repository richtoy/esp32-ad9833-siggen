/**
 * SigGen web UI (served by the ESP32, embedded at build time).
 *
 * One WebSocket (/ws) carries everything: JSON commands to the device, JSON
 * "state" and "status" messages back, and binary scope frames (40-byte header +
 * uint16 millivolts, see Scope.h). Wi-Fi setup uses plain HTTP (/api/*) because
 * the WebSocket can drop while the hotspot changes channel.
 *
 * Sections: helpers, websocket, tabs, state rendering, generator, registers,
 * modulation and sweep, scope (drawing + FFT), calibration, presets,
 * hotspot portal, OTA.
 */
'use strict';
const $ = id => document.getElementById(id);
const qsa = (s, el = document) => [...el.querySelectorAll(s)];
let ws, S = null, ST = null, frame = null, view = 'time', portalDismissed = sessionStorage.getItem('portalDismissed') === '1';
let modSel = 0;

// ---------------------------------------------------------------- helpers
function fmtF(f) {
  if (!isFinite(f)) return '—';
  if (f >= 1e6) return (f / 1e6).toFixed(6) + ' MHz';
  if (f >= 1e3) return (f / 1e3).toFixed(3) + ' kHz';
  return f.toFixed(3) + ' Hz';
}
function fmtT(s) {
  if (s >= 1) return s.toFixed(2) + ' s';
  if (s >= 1e-3) return +(s * 1e3).toPrecision(3) + ' ms';
  if (s >= 1e-6) return +(s * 1e6).toPrecision(3) + ' µs';
  return +(s * 1e9).toPrecision(3) + ' ns';
}
function setVal(id, v) { const e = $(id); if (e && document.activeElement !== e) e.value = v; }
function setChk(id, v) { const e = $(id); if (e) e.checked = !!v; }
function throttle(fn, ms) {
  let busy = false, pending;
  return v => {
    pending = v;
    if (busy) return;
    busy = true; fn(pending); pending = undefined;
    setTimeout(function tick() {
      if (pending !== undefined) { fn(pending); pending = undefined; setTimeout(tick, ms); } else busy = false;
    }, ms);
  };
}
function send(o) { if (ws && ws.readyState === 1) ws.send(JSON.stringify(o)); }
const setGen = o => send(Object.assign({ cmd: 'set' }, o));

// ---------------------------------------------------------------- websocket
function connect() {
  ws = new WebSocket(`ws://${location.host}/ws`);
  ws.binaryType = 'arraybuffer';
  ws.onopen = () => { $('conn').textContent = 'online'; $('conn').className = 'pill ok'; send({ cmd: 'get' }); };
  ws.onclose = () => { $('conn').textContent = 'offline'; $('conn').className = 'pill bad'; setTimeout(connect, 1500); };
  ws.onmessage = ev => {
    if (typeof ev.data === 'string') {
      const m = JSON.parse(ev.data);
      if (m.t === 'state') { S = m; renderState(); }
      else if (m.t === 'status') { ST = m; renderStatus(); }
    } else parseFrame(ev.data);
  };
}

// ---------------------------------------------------------------- tabs
qsa('#tabs button').forEach(b => b.onclick = () => {
  qsa('#tabs button').forEach(x => x.classList.toggle('active', x === b));
  qsa('.tab').forEach(t => t.classList.toggle('active', t.id === 'tab-' + b.dataset.tab));
  if (b.dataset.tab === 'cal') drawCal();
});

// ---------------------------------------------------------------- state rendering
function activeFreq() { return S ? S.gen['f' + S.gen.fsel] : 0; }

function renderState() {
  const g = S.gen;
  // generator
  setVal('phIn', g['p' + g.psel]);
  qsa('#waveSeg button').forEach(b => b.classList.toggle('active', b.dataset.wave === g.wave));
  setVal('amp', g.amp); $('ampVal').textContent = g.amp;
  $('outBtn').textContent = g.out ? 'Output ON' : 'Output OFF';
  $('outBtn').classList.toggle('off', !g.out);
  updateVpp();
  // registers
  setVal('f0', g.f0); setVal('f1', g.f1); setVal('p0', g.p0); setVal('p1', g.p1);
  qsa('input[name=fsel]').forEach(r => r.checked = +r.value === g.fsel);
  qsa('input[name=psel]').forEach(r => r.checked = +r.value === g.psel);
  setChk('slpM', g.slpM); setChk('slpD', g.slpD); setVal('trim', g.trim);
  renderCtrl();
  // modulation
  modSel = g.mod;
  qsa('#modSeg button').forEach(b => b.classList.toggle('active', +b.dataset.mod === g.mod));
  setVal('modRate', g.modRate); setVal('pattern', g.pattern);
  // sweep
  setVal('sw0', g.sw0); setVal('sw1', g.sw1); setVal('swT', g.swT); setChk('swLog', g.swLog);
  if (g.sweep) setVal('swMode', g.sweep);
  // scope
  const sc = S.scope;
  setVal('tdiv', String(100 / sc.rate));
  setVal('trigMode', sc.mode === 2 ? 0 : sc.mode); setVal('trigEdge', sc.rising ? 1 : 0);
  setChk('lvlAuto', sc.levelAuto); setVal('lvl', sc.levelMv); setChk('ets', sc.ets);
  $('lvlVal').textContent = sc.levelAuto ? 'auto' : (sc.levelMv / 1000).toFixed(2) + ' V';
  $('lvl').disabled = sc.levelAuto;
  renderRun(sc.run);
  // cal / settings
  setVal('probeGain', S.cfg.probeGain); setChk('potInvert', S.cfg.potInvert);
  vppControls();
  renderPresets();
  drawCal();
}

function renderRun(run) { $('runBtn').textContent = run ? 'Running' : 'Stopped'; $('runBtn').classList.toggle('off', !run); }

function renderStatus() {
  const n = ST.net;
  const addr = n.staIp ? `${n.staIp} · ${n.host}` : n.apIp;
  $('netInfo').textContent = n.state === 'sta' ? `Wi-Fi ${n.staSsid} · ${addr}` : `Hotspot ${n.apSsid}`;
  // live frequency (follows sweep/FSK)
  if (S) {
    $('freqDisp').textContent = fmtF(ST.curF);
    $('freqSub').textContent = `FREQ${S.gen.fsel} active · resolution ${S.res.toFixed(3)} Hz` +
      (ST.sweeping ? ' · SWEEPING' : ST.modulating ? ' · KEYING' : '');
    const g = S.gen;
    if (ST.sweeping) {
      const a = Math.max(g.sw0, .01), b = Math.max(g.sw1, .01);
      const x = g.swLog ? Math.log(ST.curF / a) / Math.log(b / a) : (ST.curF - a) / (b - a);
      $('swBar').style.width = (Math.max(0, Math.min(1, x)) * 100) + '%';
      $('swNow').textContent = fmtF(ST.curF);
    } else { $('swBar').style.width = '0'; $('swNow').textContent = '—'; }
  }
  renderRun(ST.scopeRun);
  $('calBar').style.width = (ST.cal ? ST.calP : 0) + '%';
  $('calRun').disabled = ST.cal;
  $('batInfo').textContent = `Supply ${ST.bat.toFixed(2)} V${ST.bat > 4.3 ? ' (USB)' : ''}`;
  $('sysInfo').textContent = `Uptime ${Math.floor(ST.up / 60)} min · free heap ${(ST.heap / 1024).toFixed(0)} kB · supply ${ST.bat.toFixed(2)} V`;
  $('netDetail').innerHTML = [
    `Mode: ${n.state}`, n.staSsid ? `Wi-Fi: ${n.staSsid} ${n.staIp || ''} ${n.rssi ? n.rssi + ' dBm' : ''}` : '',
    `Hotspot: ${n.apSsid} (${n.apIp})`, `mDNS: http://${n.host}`, n.error ? `Last error: ${n.error}` : ''
  ].filter(Boolean).join('<br>');
  portalLogic(n);
}

// ---------------------------------------------------------------- generator controls
const sendFreq = throttle(f => setGen({ ['f' + S.gen.fsel]: f }), 60);
function changeFreq(f) {
  if (!S) return;
  f = Math.max(0, Math.min(12.5e6, f));
  S.gen['f' + S.gen.fsel] = f;
  $('freqDisp').textContent = fmtF(f);
  sendFreq(f);
}
$('fSet').onclick = () => changeFreq(+$('fIn').value * +$('fUnit').value);
$('fIn').onkeydown = e => { if (e.key === 'Enter') $('fSet').click(); };
$('fUp').onclick = () => changeFreq(activeFreq() + +$('fStep').value);
$('fDown').onclick = () => changeFreq(activeFreq() - +$('fStep').value);
$('fHalf').onclick = () => changeFreq(activeFreq() / 2);
$('fDouble').onclick = () => changeFreq(activeFreq() * 2);
$('freqDisp').addEventListener('wheel', e => {
  e.preventDefault();
  changeFreq(activeFreq() + (e.deltaY < 0 ? 1 : -1) * +$('fStep').value);
}, { passive: false });
qsa('#waveSeg button').forEach(b => b.onclick = () => setGen({ wave: b.dataset.wave }));
const sendAmp = throttle(v => setGen({ amp: v }), 60);
$('amp').oninput = () => { $('ampVal').textContent = $('amp').value; if (S) { S.gen.amp = +$('amp').value; updateVpp(); } sendAmp(+$('amp').value); };
$('outBtn').onclick = () => S && setGen({ out: !S.gen.out });
$('phIn').onchange = () => S && setGen({ ['p' + S.gen.psel]: +$('phIn').value });

// amplitude calibration helpers
function stepToVpp(step) {
  const c = S.cal; if (!c.valid) return null;
  for (let i = 1; i < c.step.length; i++) if (step <= c.step[i]) {
    const t = (step - c.step[i - 1]) / (c.step[i] - c.step[i - 1]);
    return c.vpp[i - 1] + t * (c.vpp[i] - c.vpp[i - 1]);
  }
  return c.vpp[c.vpp.length - 1];
}
function vppToStep(v) {
  let best = 0, err = 1e9;
  for (let s = 0; s <= 255; s++) { const e = Math.abs(stepToVpp(s) - v); if (e < err) { err = e; best = s; } }
  return best;
}
function vppControls() {
  const ok = S.cal.valid;
  $('vppIn').classList.toggle('hidden', !ok); $('vppSet').classList.toggle('hidden', !ok);
}
function updateVpp() {
  if (!S) return;
  const v = stepToVpp(S.gen.amp);
  $('vppEst').textContent = v == null ? 'Calibrate to set amplitude in volts' : `≈ ${v.toFixed(2)} Vpp (sine)`;
}
$('vppSet').onclick = () => setGen({ amp: vppToStep(+$('vppIn').value) });

// ---------------------------------------------------------------- registers & power
$('regApply').onclick = () => setGen({ f0: +$('f0').value, f1: +$('f1').value, p0: +$('p0').value, p1: +$('p1').value });
qsa('input[name=fsel]').forEach(r => r.onchange = () => setGen({ fsel: +r.value }));
qsa('input[name=psel]').forEach(r => r.onchange = () => setGen({ psel: +r.value }));
$('slpM').onchange = () => setGen({ slpM: $('slpM').checked });
$('slpD').onchange = () => setGen({ slpD: $('slpD').checked });
$('trim').onchange = () => setGen({ trim: +$('trim').value });

function renderCtrl() {
  const g = S.gen;
  let c = 1 << 13;
  if (g.wave === 'triangle') c |= 1 << 1;
  if (g.wave === 'square') c |= (1 << 5) | (1 << 3);
  if (g.wave === 'square2') c |= 1 << 5;
  if (g.fsel) c |= 1 << 11;
  if (g.psel) c |= 1 << 10;
  if (g.slpM) c |= 1 << 7;
  if (g.slpD && g.wave.startsWith('square')) c |= 1 << 6;
  if (!g.out) c |= 1 << 8;
  $('ctrlWord').textContent = '0x' + c.toString(16).toUpperCase().padStart(4, '0') + '  (live value changes while sweeping/keying)';
  const names = { 13: 'B28', 12: 'HLB', 11: 'FSELECT', 10: 'PSELECT', 8: 'RESET', 7: 'SLEEP1', 6: 'SLEEP12', 5: 'OPBITEN', 3: 'DIV2', 1: 'MODE' };
  $('ctrlBits').innerHTML = Object.keys(names).sort((a, b) => b - a)
    .map(b => `<span class="${c & (1 << b) ? 'on' : ''}">D${b} ${names[b]}</span>`).join('');
}

// ---------------------------------------------------------------- modulation & sweep
qsa('#modSeg button').forEach(b => b.onclick = () => {
  modSel = +b.dataset.mod;
  qsa('#modSeg button').forEach(x => x.classList.toggle('active', x === b));
  if (modSel === 0) setGen({ mod: 0 });
});
$('modApply').onclick = () => setGen({ mod: modSel, modRate: +$('modRate').value, pattern: $('pattern').value, sweep: 0 });
$('swStart').onclick = () => setGen({ sweep: +$('swMode').value, sw0: +$('sw0').value, sw1: +$('sw1').value, swT: +$('swT').value, swLog: $('swLog').checked, mod: 0 });
$('swStop').onclick = () => setGen({ sweep: 0 });

// ---------------------------------------------------------------- scope controls
const TDIV = [1e-4, 2e-4, 5e-4, 1e-3, 2e-3, 5e-3, 1e-2, 2e-2, 5e-2, 0.1];
$('tdiv').innerHTML = TDIV.map(t => `<option value="${t}">${fmtT(t)}</option>`).join('');
$('tdiv').value = String(5e-4);
$('tdiv').onchange = () => send({ cmd: 'scope', rate: Math.round(100 / +$('tdiv').value) });
$('runBtn').onclick = () => S && send({ cmd: 'scope', run: !(ST ? ST.scopeRun : S.scope.run), mode: +$('trigMode').value });
$('singleBtn').onclick = () => send({ cmd: 'scope', mode: 2, run: true });
$('trigMode').onchange = () => send({ cmd: 'scope', mode: +$('trigMode').value });
$('trigEdge').onchange = () => send({ cmd: 'scope', rising: $('trigEdge').value === '1' });
$('lvlAuto').onchange = () => send({ cmd: 'scope', levelAuto: $('lvlAuto').checked });
$('lvl').oninput = throttle(() => send({ cmd: 'scope', levelMv: +$('lvl').value }), 100);
$('ets').onchange = () => send({ cmd: 'scope', ets: $('ets').checked });
$('vdiv').onchange = () => drawScope();
qsa('#viewSeg button').forEach(b => b.onclick = () => {
  view = b.dataset.view;
  qsa('#viewSeg button').forEach(x => x.classList.toggle('active', x === b));
  drawScope();
});

function parseFrame(buf) {
  const dv = new DataView(buf);
  if (dv.getUint32(0, true) !== 0x31504353) return;
  const n = dv.getUint16(6, true);
  frame = {
    seq: dv.getUint16(4, true), n, rate: dv.getFloat32(8, true), trig: dv.getUint16(12, true), flags: dv.getUint8(14),
    vmin: dv.getFloat32(16, true), vmax: dv.getFloat32(20, true), mean: dv.getFloat32(24, true),
    rms: dv.getFloat32(28, true), freq: dv.getFloat32(32, true), duty: dv.getFloat32(36, true),
    mv: new Uint16Array(buf.slice(40, 40 + n * 2))
  };
  if ($('tab-scope').classList.contains('active')) drawScope();
}

function grid(ctx, W, H, nx, ny) {
  ctx.fillStyle = '#0a0d11'; ctx.fillRect(0, 0, W, H);
  ctx.strokeStyle = '#1c242d'; ctx.lineWidth = 1;
  for (let i = 1; i < nx; i++) { ctx.beginPath(); ctx.moveTo(i * W / nx + .5, 0); ctx.lineTo(i * W / nx + .5, H); ctx.stroke(); }
  for (let i = 1; i < ny; i++) { ctx.beginPath(); ctx.moveTo(0, i * H / ny + .5); ctx.lineTo(W, i * H / ny + .5); ctx.stroke(); }
  ctx.strokeStyle = '#2a3542';
  ctx.beginPath(); ctx.moveTo(0, H / 2 + .5); ctx.lineTo(W, H / 2 + .5); ctx.moveTo(W / 2 + .5, 0); ctx.lineTo(W / 2 + .5, H); ctx.stroke();
}

function drawScope() {
  const cv = $('scope'), ctx = cv.getContext('2d'), W = cv.width, H = cv.height;
  if (!frame || !S) { grid(ctx, W, H, 10, 8); return; }
  const f = frame, g = S.cfg.probeGain, n = f.n;
  const ets = !!(f.flags & 2);
  if (view === 'time') {
    grid(ctx, W, H, 10, 8);
    const vdiv = +$('vdiv').value;
    const y = mv => H / 2 - ((mv / 1000 - f.mean) * g / vdiv) * (H / 8);
    ctx.strokeStyle = '#f2d434'; ctx.lineWidth = 2; ctx.beginPath();
    for (let i = 0; i < n; i++) { const X = i * W / (n - 1), Y = y(f.mv[i]); i ? ctx.lineTo(X, Y) : ctx.moveTo(X, Y); }
    ctx.stroke();
    if (f.trig !== 0xFFFF) {
      ctx.fillStyle = '#2ec4d6'; const X = f.trig * W / (n - 1);
      ctx.beginPath(); ctx.moveTo(X - 6, 0); ctx.lineTo(X + 6, 0); ctx.lineTo(X, 9); ctx.fill();
    }
    const sc = S.scope;
    if (!sc.levelAuto && !ets) {
      ctx.strokeStyle = '#2ec4d688'; ctx.setLineDash([6, 6]); ctx.beginPath();
      ctx.moveTo(0, y(sc.levelMv)); ctx.lineTo(W, y(sc.levelMv)); ctx.stroke(); ctx.setLineDash([]);
    }
    ctx.fillStyle = '#8a97a6'; ctx.font = '14px monospace';
    ctx.fillText(`${fmtT(n / f.rate / 10)}/div   ${vdiv} V/div   ${ets ? 'ETS (2 periods)' : (f.rate / 1000).toFixed(1) + ' kS/s'}`, 8, H - 8);
  } else drawFFT(ctx, W, H, f, g);
  renderMeas(f, g);
}

function fft(re, im) {          // in-place radix-2
  const N = re.length;
  for (let i = 1, j = 0; i < N; i++) {
    let bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
    if (i < j) { [re[i], re[j]] = [re[j], re[i]]; [im[i], im[j]] = [im[j], im[i]]; }
  }
  for (let len = 2; len <= N; len <<= 1) {
    const a = -2 * Math.PI / len, wr = Math.cos(a), wi = Math.sin(a);
    for (let i = 0; i < N; i += len) {
      let cr = 1, ci = 0;
      for (let k = 0; k < len / 2; k++) {
        const ur = re[i + k], ui = im[i + k], vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci, vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
        re[i + k] = ur + vr; im[i + k] = ui + vi; re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
        const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}

function drawFFT(ctx, W, H, f, g) {
  grid(ctx, W, H, 10, 8);
  const N = 1024, re = new Float64Array(N), im = new Float64Array(N);
  let wsum = 0;
  for (let i = 0; i < f.n; i++) {
    const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / (f.n - 1)); wsum += w;
    re[i] = (f.mv[i] / 1000 - f.mean) * g * w;
  }
  fft(re, im);
  const top = 10, bot = -90, half = N / 2;
  let pk = 1, pkDb = -999;
  ctx.strokeStyle = '#3ecf6e'; ctx.lineWidth = 1.5; ctx.beginPath();
  for (let k = 1; k < half; k++) {
    const amp = 2 * Math.hypot(re[k], im[k]) / wsum / Math.SQRT2;    // RMS volts
    const db = 20 * Math.log10(amp + 1e-9);
    if (db > pkDb) { pkDb = db; pk = k; }
    const X = k * W / half, Y = (top - db) / (top - bot) * H;
    k > 1 ? ctx.lineTo(X, Y) : ctx.moveTo(X, Y);
  }
  ctx.stroke();
  const binHz = f.rate / N;
  ctx.fillStyle = '#8a97a6'; ctx.font = '14px monospace';
  ctx.fillText(`0 … ${fmtF(f.rate / 2)}   ${fmtF(f.rate / 20)}/div   10 dB/div (top +10 dBV)`, 8, H - 8);
  ctx.fillStyle = '#3ecf6e';
  ctx.fillText(`peak ${fmtF(pk * binHz)}  ${pkDb.toFixed(1)} dBV`, 8, 18);
}

function renderMeas(f, g) {
  const items = [
    ['Measured', fmtF(f.freq)], ['Set', fmtF(ST ? ST.curF : activeFreq())],
    ['Vpp', ((f.vmax - f.vmin) * g).toFixed(3) + ' V'], ['Vrms (AC)', (f.rms * g).toFixed(3) + ' V'],
    ['Pin mean', f.mean.toFixed(3) + ' V'], ['Duty', (f.duty * 100).toFixed(1) + ' %'],
    ['Rate', f.flags & 2 ? 'ETS' : (f.rate / 1000).toFixed(1) + ' kS/s'],
    ['Trigger', f.flags & 1 ? 'locked' : 'free-run']
  ];
  $('meas').innerHTML = items.map(([a, b]) => `<div><b>${a}</b>${b}</div>`).join('');
  $('scopeNote').textContent = f.flags & 8
    ? 'ETS needs a steady repeating signal (no sweep/keying) - showing raw samples.'
    : (f.vmin < 0.08 || f.vmax > 3.05) ? '⚠ Signal reaches the ADC limits - reduce amplitude or add a divider.' : '';
}

// ---------------------------------------------------------------- calibration & settings
$('calRun').onclick = () => send({ cmd: 'cal' });
$('calClear').onclick = () => confirm('Clear the amplitude calibration?') && send({ cmd: 'calClear' });
$('cfgSave').onclick = () => send({ cmd: 'settings', probeGain: +$('probeGain').value, potInvert: $('potInvert').checked });
function drawCal() {
  const cv = $('calChart'), ctx = cv.getContext('2d'), W = cv.width, H = cv.height;
  ctx.fillStyle = '#0a0d11'; ctx.fillRect(0, 0, W, H);
  ctx.fillStyle = '#8a97a6'; ctx.font = '13px sans-serif';
  if (!S || !S.cal.valid) { ctx.fillText('No calibration yet', 12, 24); return; }
  const c = S.cal, vmax = Math.max(...c.vpp, 0.1) * 1.1;
  ctx.strokeStyle = '#1c242d';
  for (let i = 1; i < 5; i++) { ctx.beginPath(); ctx.moveTo(0, i * H / 5); ctx.lineTo(W, i * H / 5); ctx.stroke(); }
  ctx.strokeStyle = '#2ec4d6'; ctx.lineWidth = 2; ctx.beginPath();
  c.step.forEach((s, i) => { const X = 30 + s / 255 * (W - 40), Y = H - 20 - c.vpp[i] / vmax * (H - 30); i ? ctx.lineTo(X, Y) : ctx.moveTo(X, Y); });
  ctx.stroke();
  ctx.fillText(`pot step 0…255  →  0…${vmax.toFixed(2)} Vpp`, 34, 16);
}

// ---------------------------------------------------------------- presets
function renderPresets() {
  $('presetTable').innerHTML = S.presets.map((n, i) => `<tr><td>${i + 1}. ${n ? n.replace(/</g, '&lt;') : '<span class="muted">(empty)</span>'}</td><td>
    <button class="small" data-a="load" data-s="${i}" ${n ? '' : 'disabled'}>Load</button>
    <button class="small ghost" data-a="save" data-s="${i}">Save here</button>
    <button class="small ghost" data-a="delete" data-s="${i}" ${n ? '' : 'disabled'}>Delete</button></td></tr>`).join('');
  qsa('#presetTable button').forEach(b => b.onclick = () => {
    const slot = +b.dataset.s, a = b.dataset.a;
    if (a === 'save') {
      const name = prompt('Preset name', S.presets[slot] || fmtF(activeFreq()) + ' ' + S.gen.wave);
      if (name) send({ cmd: 'preset', action: 'save', slot, name: name.slice(0, 23) });
    } else if (a === 'delete') { if (confirm('Delete this preset?')) send({ cmd: 'preset', action: 'delete', slot }); }
    else send({ cmd: 'preset', action: 'load', slot });
  });
}

// ---------------------------------------------------------------- hotspot portal & Wi-Fi setup
function showPortal(panel) {
  $('portal').classList.remove('hidden');
  $('portalChoice').classList.toggle('hidden', panel !== 'choice');
  $('wifiPanel').classList.toggle('hidden', panel !== 'wifi');
  if (panel === 'wifi') scan();
}
function hidePortal() { $('portal').classList.add('hidden'); }
let wifiWatch = false;
function portalLogic(n) {
  if (n.state === 'ap' && !portalDismissed && !wifiWatch && $('portal').classList.contains('hidden')) showPortal('choice');
  if (!wifiWatch) return;
  const m = $('wifiMsg');
  if (n.state === 'trying') { m.className = 'msg'; m.textContent = `Connecting to ${n.trying}…`; }
  else if (n.state === 'joined' || (n.state === 'sta' && n.staIp)) {
    m.className = 'msg ok';
    m.innerHTML = `Connected to <b>${n.staSsid}</b>.<br>SigGen's address on your network is
      <a href="http://${n.staIp}/">http://${n.staIp}</a> (or <a href="http://${n.host}/">http://${n.host}</a>).<br>
      The hotspot closes in about 30 s: switch this device back to your Wi-Fi, then open that address.`;
  } else if (n.state === 'ap' && n.error) { m.className = 'msg bad'; m.textContent = n.error; wifiWatch = false; }
}
async function scan() {
  $('netList').innerHTML = '<li class="muted">Scanning…</li>';
  try {
    let r = await (await fetch('/api/scan?start=1')).json();
    for (let i = 0; i < 20 && r.busy; i++) { await new Promise(s => setTimeout(s, 800)); r = await (await fetch('/api/scan')).json(); }
    const nets = r.nets.sort((a, b) => b.rssi - a.rssi);
    $('netList').innerHTML = nets.length ? nets.map(x => {
      const bars = x.rssi > -55 ? '▂▄▆█' : x.rssi > -67 ? '▂▄▆' : x.rssi > -78 ? '▂▄' : '▂';
      return `<li data-ssid="${encodeURIComponent(x.ssid)}"><span>${x.ssid.replace(/</g, '&lt;')}</span><span class="muted">${x.lock ? '🔒 ' : ''}${bars}</span></li>`;
    }).join('') : '<li class="muted">No networks found</li>';
    qsa('#netList li[data-ssid]').forEach(li => li.onclick = () => { $('wSsid').value = decodeURIComponent(li.dataset.ssid); $('wPass').focus(); });
  } catch (e) { $('netList').innerHTML = '<li class="muted">Scan failed - try again</li>'; }
}
$('btnStayAp').onclick = () => { portalDismissed = true; sessionStorage.setItem('portalDismissed', '1'); hidePortal(); };
$('btnJoinWifi').onclick = () => showPortal('wifi');
$('btnWifiBack').onclick = () => { if (ST && ST.net.state === 'ap') showPortal('choice'); else hidePortal(); };
$('btnRescan').onclick = scan;
$('wShow').onchange = () => $('wPass').type = $('wShow').checked ? 'text' : 'password';
$('btnConnect').onclick = async () => {
  const ssid = $('wSsid').value.trim();
  if (!ssid) return;
  const body = new URLSearchParams({ ssid, pass: $('wPass').value });
  $('wifiMsg').className = 'msg'; $('wifiMsg').textContent = `Connecting to ${ssid}…`;
  wifiWatch = true;
  try { await fetch('/api/connect', { method: 'POST', body }); } catch (e) { }
  // The WebSocket may drop briefly while the hotspot changes channel - also poll over HTTP
  const poll = setInterval(async () => {
    if (!wifiWatch) return clearInterval(poll);
    try { const n = await (await fetch('/api/net')).json(); portalLogic(n); if (n.state !== 'trying') clearInterval(poll); } catch (e) { }
  }, 1500);
};

$('btnChangeWifi').onclick = () => showPortal('wifi');
$('btnHotspot').onclick = () => fetch('/api/hotspot', { method: 'POST' });
$('btnForget').onclick = () => confirm('Forget the saved Wi-Fi network and restart into hotspot mode?') && fetch('/api/forget', { method: 'POST' });

// ---------------------------------------------------------------- OTA
$('otaBtn').onclick = () => {
  const f = $('otaFile').files[0];
  if (!f) return;
  const fd = new FormData(); fd.append('firmware', f, f.name);
  const x = new XMLHttpRequest();
  x.upload.onprogress = e => $('otaBar').style.width = (e.loaded / e.total * 100) + '%';
  x.onload = () => { $('otaMsg').className = 'msg ' + (x.status === 200 ? 'ok' : 'bad'); $('otaMsg').textContent = x.responseText; };
  x.onerror = () => { $('otaMsg').className = 'msg bad'; $('otaMsg').textContent = 'Upload failed'; };
  x.open('POST', '/update'); x.send(fd);
};

drawScope();
connect();
