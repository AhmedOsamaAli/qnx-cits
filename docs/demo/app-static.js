// Static GitHub Pages Interactive Replay Driver for QNX-CITS.
// Replays 100% genuine recorded QNX OS 8.0 KVM QEMU captures (./demo/recorded-timeline.json)
// with zero backend required — clearly badged as INSPECT · RECORDED QNX 8.0.

import { Road3DRenderer } from './road3d.js';
import { HeartbeatScope } from './scope.js';

const $ = (id) => document.getElementById(id);

const road = new Road3DRenderer($('road-canvas'), $('callout-layer'));
const scope = new HeartbeatScope($('scope-canvas'));

let chapters = {};
let activeKey = 'eebl';
let simTickOffset = 0;
let packetDotX = 134;
let lastTraceHash = '';
let tourTimer = null;

function syncCamButtons(mode) {
  document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
    b.classList.toggle('active', b.dataset.cam === mode);
  });
}
road.onCamModeChange = syncCamButtons;
document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
  b.addEventListener('click', () => road.setCameraMode(b.dataset.cam));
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

  $('hud-speed-val').textContent = Math.round((st.ego_speed_cmps || 0) * 0.036);
  $('hud-stop-val').textContent = `STOP ${(st.ego_stopping_m || 0).toFixed(1)} m`;
  $('hud-dist').textContent = st.trigger_station_id ? `${st.trigger_distance_m.toFixed(1)} m` : '-- m';
  $('hud-ttc').textContent = st.trigger_ttc_s !== null ? `${st.trigger_ttc_s.toFixed(2)} s` : '-- s';
  $('hud-closing').textContent = `${(st.trigger_closing_mps || 0).toFixed(1)} m/s`;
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
  } else if (st.advisory === 'ROADWORKS') {
    box.classList.add('state-warn');
    $('hud-alert-glyph').textContent = '▲';
    $('hud-alert-title').textContent = `ROADWORKS · ${st.trigger_distance_m.toFixed(1)} m`;
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id}`;
  } else {
    box.classList.add('state-clear');
    $('hud-alert-glyph').textContent = '✓';
    $('hud-alert-title').textContent = 'CORRIDOR CLEAR';
    $('hud-alert-sub').textContent = 'QNX 8.0 4-process secpol stack nominal · 0 active hazards';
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
  $('scope-qnx-readout').textContent = `${st.health} · tick ${st.tick_count}`;

  // 3D viewport + Oscilloscope
  road.update(st, qnx.tracked);
  const clonedQnx = {
    state: { ...st, tick_count: st.tick_count + simTickOffset },
    metrics: mt,
  };
  scope.pushTelemetry(clonedQnx, monoOk, data.monolith?.data);

  // Inspector tabs
  const hash = JSON.stringify(data.traces || []);
  if (hash !== lastTraceHash) {
    lastTraceHash = hash;
    $('trace-list').innerHTML = (data.traces || []).map((tr, i) => `
      <details class="trace-item sev-${tr.severity}" ${i === 0 ? 'open' : ''}>
        <summary>
          <div class="trace-row-top">
            <span class="trace-proto">${tr.proto} · BTP ${tr.btp_port} · Eth ${tr.ethertype}</span>
            <span>${tr.ts}</span>
          </div>
          <div class="trace-summary">${tr.summary}</div>
        </summary>
        <pre class="trace-fields">${JSON.stringify(tr.fields, null, 2)}</pre>
      </details>
    `).join('');
  }
  $('secpol-list').innerHTML = Object.entries(data.secpol || {}).map(([k, v]) =>
    `<div class="audit-row"><span>${k}</span><strong>${v}</strong></div>`
  ).join('');
  $('metrics-strip').textContent =
    `accepted=${mt.ingest_accepted}  rate_limited=${mt.ingest_rate_limited}  evicted=${mt.stations_evicted}\n` +
    `rej_crc=${mt.rejected_crc}  rej_epoch=${mt.rejected_epoch}  rej_stale=${mt.rejected_stale}  rej_bounds=${mt.rejected_bounds}\n` +
    `denm_cancelled=${mt.hazards_cancelled}  parser_crashes=${mt.parser_crashes}  last_sig=${mt.last_parser_signal}`;
  if (data.slog2 && data.slog2.length > 0) {
    $('slog2-view').textContent = data.slog2.join('\n');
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

  // Keep oscilloscope pulses streaming cleanly in recorded playback
  setInterval(() => {
    simTickOffset += 11;
    const data = chapters[activeKey];
    if (!data?.qnx?.data) return;
    const cloned = {
      state: { ...data.qnx.data.state, tick_count: data.qnx.data.state.tick_count + simTickOffset },
      metrics: data.qnx.data.metrics,
    };
    const monoOk = Boolean(data.monolith && data.monolith.alive && data.monolith.data);
    scope.pushTelemetry(cloned, monoOk, data.monolith?.data);
  }, 220);
}

function animate(nowMs) {
  road.render(nowMs);
  scope.render(nowMs);
  packetDotX += 0.9;
  if (packetDotX > 170) packetDotX = 132;
  const dot = $('ipc-packet-dot');
  if (dot) dot.setAttribute('cx', packetDotX.toFixed(1));
  requestAnimationFrame(animate);
}

boot();
requestAnimationFrame(animate);
