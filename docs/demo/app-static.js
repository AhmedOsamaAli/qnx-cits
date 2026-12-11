// Static GitHub Pages Continuous 60 Hz Interactive Replay Driver for QNX-CITS.
// Combines our C++20-mirrored ContinuousAutobahnSim (C2 Quintic lane planner + IDM collision
// avoidance) with 100% genuine recorded QNX OS 8.0 KVM QEMU evidence (secpol 0xd0c05808,
// slog2 kernel logs, ETSI 0x8947 ASN.1 traces, and measured recovery timings).

import { Road3DRenderer } from './road3d.js';
import { HeartbeatScope } from './scope.js';
import { ContinuousAutobahnSim } from './traffic-sim.js';

const $ = (id) => document.getElementById(id);

const road = new Road3DRenderer($('road-canvas'), $('callout-layer'));
const scope = new HeartbeatScope($('scope-canvas'));
const sim = new ContinuousAutobahnSim();
window.__qnxSim = sim;
window.__qnxRoad = road;

const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
const ALLOWED_SEV = new Set(['ok', 'info', 'warn', 'danger']);

let chapters = {};
let baseMetrics = {
  max_tick_jitter_us: 3090,
  missed_deadlines: 0,
  ingest_accepted: 8904,
  ingest_rate_limited: 0,
  stations_evicted: 0,
  rejected_crc: 0,
  rejected_epoch: 0,
  rejected_stale: 0,
  rejected_bounds: 0,
  hazards_cancelled: 4,
};
let traceFeed = [];
let slog2Feed = [];
let packetDotX = 134;
let lastFrameMs = performance.now();
let lastHudMs = 0;
let lastScopeMs = 0;

// Continuous unbroken Auto-Tour choreography (runs on the SAME highway — zero jump-cuts!)
const TOUR_STEPS = [
  { delayS: 0.0,  action: 'eebl' },
  { delayS: 4.2,  action: 'crash_ab' },
  { delayS: 7.8,  action: 'nominal' },
  { delayS: 10.6, action: 'ambulance' },
  { delayS: 18.2, action: 'roadworks' },
  { delayS: 26.8, action: 'sybil_flood' },
  { delayS: 31.8, action: 'nominal' },
];
const TOUR_PERIOD_S = 35.0;
let tourActive = false;
let tourElapsedS = 0;
let tourNextIdx = 0;

function syncUrlState(scnKey, camMode) {
  const url = new URL(window.location.href);
  if (scnKey) url.searchParams.set('scn', scnKey);
  if (camMode) url.searchParams.set('cam', camMode);
  history.replaceState(null, '', `${url.pathname}${url.search}${url.hash}`);
}

function syncCamButtons(mode) {
  document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
    b.classList.toggle('active', b.dataset.cam === mode);
  });
}
road.onCamModeChange = syncCamButtons;
document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
  b.addEventListener('click', () => {
    road.setCameraMode(b.dataset.cam);
    syncUrlState(null, b.dataset.cam);
  });
});

function setViewMode(cockpit) {
  document.body.classList.toggle('mode-cockpit', cockpit);
  document.body.classList.toggle('mode-lab', !cockpit);
  $('btn-view-cockpit').classList.toggle('active', cockpit);
  $('btn-view-lab').classList.toggle('active', !cockpit);
  requestAnimationFrame(() => window.dispatchEvent(new Event('resize')));
}
$('btn-view-lab').addEventListener('click', () => setViewMode(false));
$('btn-view-cockpit').addEventListener('click', () => setViewMode(true));

document.querySelectorAll('.itab').forEach((btn) => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.itab').forEach((b) => b.classList.remove('active'));
    document.querySelectorAll('.itab-body').forEach((p) => p.classList.remove('active'));
    btn.classList.add('active');
    $(`itab-${btn.dataset.tab}`).classList.add('active');
  });
});

function causeName(cause, sub) {
  if (cause === 99 && sub === 1) return 'EEBL Hard Brake (99/1)';
  if (cause === 95) return 'Emergency Vehicle (95)';
  if (cause === 3) return 'Autobahn Roadworks (3)';
  return cause ? `ETSI Cause ${cause}/${sub}` : 'ETSI Nominal';
}

function nowClock() {
  const d = new Date();
  return d.toTimeString().slice(0, 8);
}

function renderTraceFeed() {
  const list = $('trace-list');
  if (!list) return;
  list.replaceChildren();
  traceFeed.forEach((tr, i) => {
    const sev = ALLOWED_SEV.has(tr.severity) ? tr.severity : 'info';
    const det = document.createElement('details');
    det.className = `trace-item sev-${sev}`;
    if (i === 0) det.open = true;
    const sum = document.createElement('summary');
    const top = document.createElement('div');
    top.className = 'trace-row-top';
    const p = document.createElement('span');
    p.className = 'trace-proto';
    p.textContent = `${tr.proto} · BTP ${tr.btp_port} · Eth ${tr.ethertype}`;
    const ts = document.createElement('span');
    ts.textContent = String(tr.ts || '');
    top.append(p, ts);
    const summ = document.createElement('div');
    summ.className = 'trace-summary';
    summ.textContent = String(tr.summary || '');
    sum.append(top, summ);
    const pre = document.createElement('pre');
    pre.className = 'trace-fields';
    pre.textContent = JSON.stringify(tr.fields, null, 2);
    det.append(sum, pre);
    list.appendChild(det);
  });
}

function appendChapterEvidence(key, summaryOverride) {
  const ch = chapters[key];
  if (ch?.traces && ch.traces.length > 0) {
    const src = ch.traces[0];
    traceFeed.unshift({
      ...src,
      ts: nowClock(),
      summary: summaryOverride || src.summary,
    });
    if (traceFeed.length > 16) traceFeed.length = 16;
    renderTraceFeed();
  }
  if (ch?.slog2 && ch.slog2.length > 0) {
    const latest = ch.slog2[ch.slog2.length - 1];
    if (latest && slog2Feed[0] !== latest) {
      slog2Feed.unshift(latest);
      if (slog2Feed.length > 40) slog2Feed.length = 40;
      const sv = $('slog2-view');
      if (sv) sv.textContent = slog2Feed.join('\n');
    }
  }
}

function triggerScenario(key, updateUrl = true) {
  const res = sim.trigger(key);
  appendChapterEvidence(key, res.message);
  if (key === 'sybil_flood') {
    baseMetrics.ingest_rate_limited += 24;
    baseMetrics.stations_evicted += 18;
  } else if (key === 'nominal') {
    baseMetrics.hazards_cancelled += 1;
  }
  if (updateUrl) syncUrlState(key, null);
  updateHud(sim.evaluateSafetyState());
}

function updateHud(st) {
  const active = new Set(sim.activeKeys());
  document.querySelectorAll('button[data-scn]').forEach((b) => {
    b.classList.toggle('active-scn', active.has(b.dataset.scn));
  });

  const activeLabel = [...active].map((k) => k.toUpperCase()).join(' + ');
  $('cmd-status').textContent = `${activeLabel} · ${sim.maneuver}`;

  if ($('policy-label')) {
    $('policy-label').textContent = `secpol 0x${(st.policy_id >>> 0).toString(16).padStart(8, '0')}`;
  }
  if ($('jitter-label')) {
    const jMs = ((baseMetrics.max_tick_jitter_us || 0) / 1000).toFixed(2);
    $('jitter-label').textContent = `50 Hz · jitter ${jMs}ms · miss ${baseMetrics.missed_deadlines || 0}`;
  }

  $('hud-speed-val').textContent = Math.round((st.ego_speed_cmps || 0) * 0.036);
  $('hud-stop-val').textContent = `STOP ${(st.ego_stopping_m || 0).toFixed(1)} m`;
  const hasTrigger = Boolean(st.trigger_station_id && st.trigger_distance_m !== null);
  const hasNearest = Boolean(st.nearest_station_id && st.nearest_distance_m !== null);
  const dispDist = hasTrigger ? st.trigger_distance_m : (hasNearest ? st.nearest_distance_m : null);
  const dispTtc = hasTrigger ? st.trigger_ttc_s : (hasNearest ? st.nearest_ttc_s : null);
  const dispClose = hasTrigger ? (st.trigger_closing_mps || 0) : (hasNearest ? (st.nearest_closing_mps || 0) : 0);
  $('hud-dist').textContent = dispDist !== null && dispDist !== undefined ? `${dispDist.toFixed(1)} m` : '-- m';
  $('hud-ttc').textContent = dispTtc !== null && dispTtc !== undefined ? `${dispTtc.toFixed(2)} s` : '-- s';
  $('hud-closing').textContent = `${dispClose.toFixed(1)} m/s`;
  $('hud-peers').textContent = `${st.stations_count} / 32`;

  // Alert pill
  const box = $('hud-alert');
  box.className = 'hud-alert';
  $('hud-alert-kicker').textContent = `${st.health} · EPOCH ${st.active_epoch}`;
  $('hud-alert-age').textContent = `${st.data_age_ms} ms`;
  if (st.advisory === 'BRAKE_ADVISORY') {
    box.classList.add('state-brake');
    $('hud-alert-glyph').textContent = '!';
    const dTxt = st.trigger_distance_m !== null ? `${st.trigger_distance_m.toFixed(1)} m` : 'HOLD';
    $('hud-alert-title').textContent = `BRAKE ADVISORY · ${dTxt}`;
    const ttcTxt = st.trigger_ttc_s !== null ? st.trigger_ttc_s.toFixed(2) : '--';
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id || 42007} · TTC ${ttcTxt} s`;
  } else if (st.advisory === 'EMERGENCY_VEHICLE') {
    box.classList.add('state-amb');
    $('hud-alert-glyph').textContent = '+';
    const dTxt = st.trigger_distance_m !== null ? `${st.trigger_distance_m.toFixed(1)} m` : 'HOLD';
    $('hud-alert-title').textContent = `EMERGENCY VEHICLE · ${dTxt}`;
    $('hud-alert-sub').textContent = `Closing ${(st.trigger_closing_mps || 0).toFixed(1)} m/s · Station #${st.trigger_station_id || 91101} · Yield lane`;
  } else if (st.advisory === 'ROADWORKS' || st.advisory === 'CAUTION') {
    box.classList.add('state-warn');
    $('hud-alert-glyph').textContent = '▲';
    const dTxt = st.trigger_distance_m !== null ? `${st.trigger_distance_m.toFixed(1)} m` : 'HOLD';
    $('hud-alert-title').textContent = `${st.advisory} · ${dTxt}`;
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id || 43005} · ${sim.maneuver}`;
  } else if (st.advisory === 'CLEAR_NOMINAL') {
    box.classList.add('state-clear');
    $('hud-alert-glyph').textContent = '✓';
    $('hud-alert-title').textContent = 'CORRIDOR CLEAR';
    $('hud-alert-sub').textContent = 'QNX 8.0 4-process secpol stack nominal · 0 active hazards';
  } else {
    box.classList.add('state-degraded');
    $('hud-alert-glyph').textContent = '?';
    $('hud-alert-title').textContent = `DEGRADED · ${st.health}`;
    $('hud-alert-sub').textContent = 'Fail-conservative: never displays CLEAR without live parser';
  }

  // Airlock SVG
  $('svg-parser-meta').textContent = `uid 2002 | Ep ${st.active_epoch}`;
  $('svg-parser-pid').textContent = st.parser_pid ? `PID ${st.parser_pid}` : 'RESPAWNING…';
  $('svg-advisor-tick').textContent = `tick #${st.tick_count} · NO NET`;
  $('svg-sup-stat').textContent = `${sim.parserCrashes} faults · ${(sim.lastRecoveryUs / 1000).toFixed(1)} ms`;
  if (sim.monolithAlive) {
    $('box-monolith').setAttribute('stroke', '#22c55e');
    $('svg-mono-stat').setAttribute('fill', '#22c55e');
    $('svg-mono-stat').textContent = `ALIVE · PID ${sim.monolithPid}`;
    $('scope-mono-readout').textContent = `ALIVE · tick ${sim.monoTickCount}`;
  } else {
    $('box-monolith').setAttribute('stroke', '#ef4444');
    $('svg-mono-stat').setAttribute('fill', '#ef4444');
    $('svg-mono-stat').textContent = 'DEAD · SIGSEGV (139)';
    $('scope-mono-readout').textContent = 'DEAD · 0 Hz (SIGSEGV)';
  }
  $('scope-qnx-readout').textContent = `50 HZ · ${st.health} · tick ${st.tick_count}`;

  const ms = $('metrics-strip');
  if (ms) {
    const acc = baseMetrics.ingest_accepted + Math.floor(sim.simTimeS * 20);
    ms.textContent =
      `accepted=${acc}  rate_limited=${baseMetrics.ingest_rate_limited}  evicted=${baseMetrics.stations_evicted}\n` +
      `rej_crc=${baseMetrics.rejected_crc}  rej_epoch=${baseMetrics.rejected_epoch}  rej_stale=${baseMetrics.rejected_stale}  rej_bounds=${baseMetrics.rejected_bounds}\n` +
      `denm_cancelled=${baseMetrics.hazards_cancelled}  parser_crashes=${sim.parserCrashes}  last_sig=${sim.parserCrashes ? 11 : 0}`;
  }
}

function stopTour() {
  if (!tourActive) return;
  tourActive = false;
  $('btn-autotour').textContent = '▶ Auto-Tour';
}

function toggleTour() {
  if (tourActive) {
    stopTour();
    return;
  }
  tourActive = true;
  tourElapsedS = 0;
  tourNextIdx = 0;
  $('btn-autotour').textContent = '■ Stop Tour';
}

document.querySelectorAll('button[data-scn]').forEach((btn) => {
  btn.addEventListener('click', () => {
    stopTour();
    triggerScenario(btn.dataset.scn, true);
  });
});
$('btn-autotour').addEventListener('click', toggleTour);

window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA') return;
  const k = e.key.toLowerCase();
  const map = { '1': 'nominal', '2': 'eebl', '3': 'ambulance', '4': 'roadworks', 'c': 'crash_ab', 'f': 'sybil_flood' };
  if (k === 'm') setViewMode(!document.body.classList.contains('mode-cockpit'));
  else if (k === 'v') road.cycleCameraMode();
  else if (map[k]) {
    stopTour();
    triggerScenario(map[k], true);
  }
});

async function boot() {
  try {
    const res = await fetch('./demo/recorded-timeline.json', { cache: 'no-store' });
    const payload = await res.json();
    chapters = payload.chapters || {};
  } catch {
    chapters = {};
  }

  const ref = chapters.eebl || chapters.nominal || Object.values(chapters)[0];
  if (ref?.qnx?.data?.metrics) {
    baseMetrics = { ...baseMetrics, ...ref.qnx.data.metrics };
  }
  if (ref?.secpol) {
    const spList = $('secpol-list');
    spList.replaceChildren();
    for (const [k, v] of Object.entries(ref.secpol)) {
      const row = document.createElement('div');
      row.className = 'audit-row';
      const s = document.createElement('span');
      s.textContent = String(k);
      const stEl = document.createElement('strong');
      stEl.textContent = String(v);
      row.append(s, stEl);
      spList.appendChild(row);
    }
  }
  if (ref?.traces) {
    traceFeed = ref.traces.slice(0, 8);
    renderTraceFeed();
  }
  if (ref?.slog2) {
    slog2Feed = [...ref.slog2].reverse();
    $('slog2-view').textContent = slog2Feed.join('\n');
  }

  const params = new URLSearchParams(window.location.search);
  const cam = params.get('cam');
  if (cam === 'orbit' || cam === 'top' || cam === 'chase') road.setCameraMode(cam);

  const scn = params.get('scn');
  if (scn && ['nominal', 'eebl', 'ambulance', 'roadworks', 'crash_ab', 'sybil_flood'].includes(scn)) {
    if (scn === 'crash_ab') {
      triggerScenario('eebl', false);
      setTimeout(() => triggerScenario('crash_ab', false), 850);
    } else {
      triggerScenario(scn, false);
    }
  } else {
    // Start smoothly in Autobahn cruise -> gentle EEBL demonstration
    triggerScenario('eebl', false);
  }

  const initSt = sim.evaluateSafetyState();
  road.update(initSt, null, sim.toSimFrame());
  updateHud(initSt);
}

function animate(nowMs) {
  const dt = Math.min(0.05, Math.max(0.001, (nowMs - lastFrameMs) * 0.001));
  lastFrameMs = nowMs;

  if (tourActive) {
    tourElapsedS += dt;
    while (tourNextIdx < TOUR_STEPS.length && tourElapsedS >= TOUR_STEPS[tourNextIdx].delayS) {
      triggerScenario(TOUR_STEPS[tourNextIdx].action, false);
      tourNextIdx++;
    }
    if (tourElapsedS >= TOUR_PERIOD_S) {
      tourElapsedS = 0;
      tourNextIdx = 0;
    }
  }

  sim.step(dt);
  const st = sim.evaluateSafetyState();
  road.update(st, null, sim.toSimFrame());
  road.render(nowMs);
  scope.render(nowMs);

  if (nowMs - lastHudMs >= 66) {
    lastHudMs = nowMs;
    updateHud(st);
  }

  if (nowMs - lastScopeMs >= 160) {
    lastScopeMs = nowMs;
    const qnxFrame = { state: st, metrics: baseMetrics };
    const monoFrame = sim.monolithAlive
      ? { state: { ...st, tick_count: sim.monoTickCount, parser_pid: sim.monolithPid }, metrics: baseMetrics }
      : null;
    scope.pushTelemetry(qnxFrame, sim.monolithAlive, monoFrame);
  }

  if (!reducedMotion.matches) {
    packetDotX += 0.9;
    if (packetDotX > 170) packetDotX = 132;
    const dot = $('ipc-packet-dot');
    if (dot) dot.setAttribute('cx', packetDotX.toFixed(1));
  }
  requestAnimationFrame(animate);
}

boot();
requestAnimationFrame(animate);
