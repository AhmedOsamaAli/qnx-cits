// Static GitHub Pages Interactive Replay Driver for QNX-CITS.
// Replays 100% genuine recorded QNX OS 8.0 KVM QEMU captures (./demo/recorded-timeline.json)
// with zero backend required — clearly badged as INSPECT · RECORDED QNX 8.0.

import { Road3DRenderer } from './road3d.js';
import { HeartbeatScope } from './scope.js';

const $ = (id) => document.getElementById(id);

const road = new Road3DRenderer($('road-canvas'), $('callout-layer'));
const scope = new HeartbeatScope($('scope-canvas'));

const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
let chapters = {};
let activeKey = 'eebl';
let simTickOffset = 0;
let packetDotX = 134;
let lastTraceHash = '';
let tourTimer = null;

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
    syncUrlState(activeKey, b.dataset.cam);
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

function applyChapter(key) {
  const data = chapters[key];
  if (!data || !data.qnx?.data) return;
  activeKey = key;

  document.querySelectorAll('button[data-scn]').forEach((b) => {
    b.classList.toggle('active-scn', b.dataset.scn === key);
  });
  $('cmd-status').textContent = `CHAPTER: ${key.toUpperCase()}`;

  const qnx = data.qnx.data;
  const st = qnx.state;
  const mt = qnx.metrics;
  const monoOk = Boolean(data.monolith && data.monolith.alive && data.monolith.data);

  if (st.policy_id && $('policy-label')) {
    $('policy-label').textContent = `secpol 0x${(st.policy_id >>> 0).toString(16).padStart(8, '0')}`;
  }
  if ($('jitter-label')) {
    const jMs = ((mt.max_tick_jitter_us || 0) / 1000).toFixed(2);
    $('jitter-label').textContent = `50 Hz · jitter ${jMs}ms · miss ${mt.missed_deadlines || 0}`;
  }

  $('hud-speed-val').textContent = Math.round((st.ego_speed_cmps || 0) * 0.036);
  $('hud-stop-val').textContent = `STOP ${(st.ego_stopping_m || 0).toFixed(1)} m`;
  const hasTrigger = Boolean(st.trigger_station_id);
  const hasNearest = Boolean(st.nearest_station_id);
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
    $('hud-alert-title').textContent = `BRAKE ADVISORY · ${st.trigger_distance_m.toFixed(1)} m`;
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id} · TTC ${st.trigger_ttc_s ?? '--'} s`;
  } else if (st.advisory === 'EMERGENCY_VEHICLE') {
    box.classList.add('state-amb');
    $('hud-alert-glyph').textContent = '+';
    $('hud-alert-title').textContent = `EMERGENCY VEHICLE · ${st.trigger_distance_m.toFixed(1)} m`;
    $('hud-alert-sub').textContent = `Closing ${st.trigger_closing_mps.toFixed(1)} m/s · Station #${st.trigger_station_id} · Yield lane`;
  } else if (st.advisory === 'ROADWORKS' || st.advisory === 'CAUTION') {
    box.classList.add('state-warn');
    $('hud-alert-glyph').textContent = '▲';
    $('hud-alert-title').textContent = `${st.advisory} · ${st.trigger_distance_m.toFixed(1)} m`;
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id}`;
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
  $('svg-parser-pid').textContent = st.parser_pid ? `PID ${st.parser_pid}` : 'RESPAWNING...';
  $('svg-advisor-tick').textContent = `tick #${st.tick_count} · NO NET`;
  $('svg-sup-stat').textContent = `${mt.parser_crashes} faults · ${(mt.last_recovery_us / 1000).toFixed(1)} ms`;
  if (monoOk) {
    $('box-monolith').setAttribute('stroke', '#22c55e');
    $('svg-mono-stat').setAttribute('fill', '#22c55e');
    $('svg-mono-stat').textContent = `ALIVE · PID ${data.monolith.data.state.parser_pid}`;
    $('scope-mono-readout').textContent = `ALIVE · tick ${data.monolith.data.state.tick_count}`;
  } else {
    $('box-monolith').setAttribute('stroke', '#ef4444');
    $('svg-mono-stat').setAttribute('fill', '#ef4444');
    $('svg-mono-stat').textContent = 'DEAD · SIGSEGV (139)';
    $('scope-mono-readout').textContent = 'DEAD · 0 Hz (SIGSEGV)';
  }
  // Animate oscilloscope playback strictly for recorded inspection (never alters recorded tick_count!)
  $('scope-qnx-readout').textContent = `REPLAY · ${st.health} · tick ${st.tick_count}`;

  // 3D viewport + Oscilloscope (advance both QNX & live Monolith playback counters so Monolith
  // only flatlines in red on crash_ab where monoOk === false!)
  road.update(st, qnx.tracked);
  const clonedQnx = {
    state: { ...st, tick_count: st.tick_count + simTickOffset },
    metrics: mt,
  };
  const clonedMono = monoOk
    ? {
        state: { ...data.monolith.data.state, tick_count: data.monolith.data.state.tick_count + simTickOffset },
        metrics: data.monolith.data.metrics,
      }
    : null;
  scope.pushTelemetry(clonedQnx, monoOk, clonedMono);

  // Zero-XSS DOM construction for static replay traces & secpol audit
  const ALLOWED_SEV = new Set(['ok', 'info', 'warn', 'danger']);
  const hash = JSON.stringify(data.traces || []);
  if (hash !== lastTraceHash) {
    lastTraceHash = hash;
    const list = $('trace-list');
    list.replaceChildren();
    (data.traces || []).forEach((tr, i) => {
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
  const spList = $('secpol-list');
  spList.replaceChildren();
  for (const [k, v] of Object.entries(data.secpol || {})) {
    const row = document.createElement('div');
    row.className = 'audit-row';
    const s = document.createElement('span');
    s.textContent = String(k);
    const stEl = document.createElement('strong');
    stEl.textContent = String(v);
    row.append(s, stEl);
    spList.appendChild(row);
  }
  $('metrics-strip').textContent =
    `accepted=${mt.ingest_accepted}  rate_limited=${mt.ingest_rate_limited}  evicted=${mt.stations_evicted}\n` +
    `rej_crc=${mt.rejected_crc}  rej_epoch=${mt.rejected_epoch}  rej_stale=${mt.rejected_stale}  rej_bounds=${mt.rejected_bounds}\n` +
    `denm_cancelled=${mt.hazards_cancelled}  parser_crashes=${mt.parser_crashes}  last_sig=${mt.last_parser_signal}`;
  if (data.slog2 && data.slog2.length > 0) {
    $('slog2-view').textContent = [...data.slog2].reverse().join('\n');
  }
}

function stopTour() {
  if (tourTimer) {
    clearInterval(tourTimer);
    tourTimer = null;
    $('btn-autotour').textContent = '▶ Auto-Tour';
  }
}

function toggleTour() {
  if (tourTimer) {
    stopTour();
    return;
  }
  const seq = ['nominal', 'eebl', 'crash_ab', 'ambulance', 'roadworks', 'sybil_flood'];
  let idx = Math.max(0, seq.indexOf(activeKey));
  $('btn-autotour').textContent = '■ Stop Tour';
  tourTimer = setInterval(() => {
    idx = (idx + 1) % seq.length;
    applyChapter(seq[idx]);
  }, 4200);
}

document.querySelectorAll('button[data-scn]').forEach((btn) => {
  btn.addEventListener('click', () => {
    stopTour();
    applyChapter(btn.dataset.scn);
    syncUrlState(btn.dataset.scn, null);
  });
});
$('btn-autotour').addEventListener('click', toggleTour);

window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA') return;
  const k = e.key.toLowerCase();
  const map = { '1': 'nominal', '2': 'eebl', '3': 'ambulance', '4': 'roadworks', 'c': 'crash_ab', 'f': 'sybil_flood' };
  if (k === 'm') setViewMode(!document.body.classList.contains('mode-cockpit'));
  else if (k === 'v') road.cycleCameraMode();
  else if (map[k]) { stopTour(); applyChapter(map[k]); }
});

async function boot() {
  const res = await fetch('./demo/recorded-timeline.json', { cache: 'no-store' });
  const payload = await res.json();
  chapters = payload.chapters || {};

  const params = new URLSearchParams(window.location.search);
  const cam = params.get('cam');
  if (cam === 'orbit' || cam === 'top' || cam === 'chase') road.setCameraMode(cam);

  const scn = params.get('scn');
  if (scn && chapters[scn]) {
    if (scn === 'crash_ab' && chapters.eebl) {
      applyChapter('eebl');
      setTimeout(() => applyChapter('crash_ab'), 900);
    } else {
      applyChapter(scn);
    }
  } else {
    applyChapter('eebl');
  }

  // Keep illustrative recorded-replay oscilloscope pulses streaming cleanly without false Monolith flatlines
  setInterval(() => {
    simTickOffset += 11;
    const data = chapters[activeKey];
    if (!data?.qnx?.data) return;
    const cloned = {
      state: { ...data.qnx.data.state, tick_count: data.qnx.data.state.tick_count + simTickOffset },
      metrics: data.qnx.data.metrics,
    };
    const monoOk = Boolean(data.monolith && data.monolith.alive && data.monolith.data);
    const clonedMono = monoOk
      ? {
          state: { ...data.monolith.data.state, tick_count: data.monolith.data.state.tick_count + simTickOffset },
          metrics: data.monolith.data.metrics,
        }
      : null;
    scope.pushTelemetry(cloned, monoOk, clonedMono);
  }, 220);
}

function animate(nowMs) {
  road.render(nowMs);
  scope.render(nowMs);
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
