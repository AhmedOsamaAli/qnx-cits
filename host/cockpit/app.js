import { Road3DRenderer } from '/road3d.js';
import { HeartbeatScope } from '/scope.js';

const $ = (id) => document.getElementById(id);

const road = new Road3DRenderer($('road-canvas'), $('callout-layer'));
const scope = new HeartbeatScope($('scope-canvas'));

function syncCamButtons(mode) {
  document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
    b.classList.toggle('active', b.dataset.cam === mode);
  });
}
road.onCamModeChange = syncCamButtons;
document.querySelectorAll('.cseg[data-cam]').forEach((b) => {
  b.addEventListener('click', () => road.setCameraMode(b.dataset.cam));
});
const initCam = new URLSearchParams(window.location.search).get('cam');
if (initCam === 'orbit' || initCam === 'top' || initCam === 'chase') {
  road.setCameraMode(initCam);
}

let isReplayMode = false;
let packetDotX = 134;
let lastTraceHash = '';
let lastSecpolHash = '';
let lastSlogHash = '';

// View Mode Toggle (Workbench Split vs Cockpit Focus)
function setViewMode(cockpit) {
  document.body.classList.toggle('mode-cockpit', cockpit);
  document.body.classList.toggle('mode-lab', !cockpit);
  $('btn-view-cockpit').classList.toggle('active', cockpit);
  $('btn-view-lab').classList.toggle('active', !cockpit);
  requestAnimationFrame(() => {
    window.dispatchEvent(new Event('resize'));
  });
}

$('btn-view-lab').addEventListener('click', () => setViewMode(false));
$('btn-view-cockpit').addEventListener('click', () => setViewMode(true));

// Inspector tabs
document.querySelectorAll('.itab').forEach((btn) => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.itab').forEach((b) => b.classList.remove('active'));
    document.querySelectorAll('.itab-body').forEach((p) => p.classList.remove('active'));
    btn.classList.add('active');
    $(`itab-${btn.dataset.tab}`).classList.add('active');
  });
});

// Scenario triggers (with CSRF-protective X-CITS-Action header!)
async function triggerScenario(scn) {
  if (isReplayMode) return;
  $('cmd-status').textContent = `TX ${scn}...`;
  try {
    const res = await fetch(`/api/scenario/${scn}`, {
      method: 'POST',
      headers: { 'X-CITS-Action': '1' },
    });
    const body = await res.json();
    $('cmd-status').textContent = body.ok ? `ACTIVE: ${scn.toUpperCase()}` : `ERR: ${body.error}`;
  } catch (e) {
    $('cmd-status').textContent = 'BRIDGE ERR';
  }
}

document.querySelectorAll('button[data-scn]').forEach((btn) => {
  btn.addEventListener('click', () => triggerScenario(btn.dataset.scn));
});

// Pro keyboard shortcuts (1-5, C, H, F, R, M)
window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA') return;
  const k = e.key.toLowerCase();
  const map = {
    '1': 'nominal',
    '2': 'eebl',
    '3': 'ambulance',
    '4': 'roadworks',
    '5': 'cancel_denm',
    'c': 'crash_ab',
    'h': 'hang_parser',
    'f': 'sybil_flood',
    'r': 'restart_monolith',
  };
  if (k === 'm') {
    setViewMode(!document.body.classList.contains('mode-cockpit'));
  } else if (k === 'v') {
    road.cycleCameraMode();
  } else if (map[k]) {
    triggerScenario(map[k]);
  }
});

function causeName(cause, sub) {
  if (cause === 99 && sub === 1) return 'EEBL Hard Brake (99/1)';
  if (cause === 95) return 'Emergency Vehicle (95)';
  if (cause === 3) return 'Autobahn Roadworks (3)';
  if (cause === 2) return 'Accident (2)';
  return cause ? `ETSI Cause ${cause}/${sub}` : 'ETSI Nominal';
}

function updateHudAlert(st) {
  const box = $('hud-alert');
  box.className = 'hud-alert';
  const hold = st.unverified_hold ? ' [UNVERIFIED HOLD]' : '';
  $('hud-alert-kicker').textContent = `${st.health} · EPOCH ${st.active_epoch}`;
  $('hud-alert-age').textContent = `${st.data_age_ms} ms`;

  if (st.advisory === 'BRAKE_ADVISORY') {
    box.classList.add('state-brake');
    $('hud-alert-glyph').textContent = '!';
    $('hud-alert-title').textContent = `BRAKE ADVISORY · ${st.trigger_distance_m.toFixed(1)} m${hold}`;
    $('hud-alert-sub').textContent = `${causeName(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id} · TTC ${st.trigger_ttc_s ?? '--'} s`;
  } else if (st.advisory === 'EMERGENCY_VEHICLE') {
    box.classList.add('state-amb');
    $('hud-alert-glyph').textContent = '+';
    $('hud-alert-title').textContent = `EMERGENCY VEHICLE · ${st.trigger_distance_m.toFixed(1)} m${hold}`;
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
}

function updateAirlockSvg(st, mt, monoAlive, monoData) {
  const parserDegraded = st.health !== 'NOMINAL';
  $('box-parser').setAttribute('stroke', parserDegraded ? '#ef4444' : '#38bdf8');
  $('svg-parser-meta').textContent = `uid 2002 | Ep ${st.active_epoch}`;
  $('svg-parser-pid').textContent = st.parser_pid ? `PID ${st.parser_pid}` : 'RESPAWNING...';

  $('svg-advisor-tick').textContent = `tick #${st.tick_count} · NO NET`;
  const fw = mt.parser_crashes === 1 ? 'fault' : 'faults';
  $('svg-sup-stat').textContent = `${mt.parser_crashes} ${fw} · ${(mt.last_recovery_us / 1000).toFixed(1)} ms`;

  $('airlock-status').textContent = parserDegraded ? 'PARSER RECOVERING' : '4 PROCS · SECPOL ON';
  $('airlock-status').className = `mono ${parserDegraded ? 'tag-warn' : 'tag-ok'}`;

  if (monoAlive && monoData && monoData.state) {
    $('box-monolith').setAttribute('stroke', '#22c55e');
    $('svg-mono-stat').setAttribute('fill', '#22c55e');
    $('svg-mono-stat').textContent = `ALIVE · PID ${monoData.state.parser_pid}`;
    $('scope-mono-readout').textContent = `ALIVE · tick ${monoData.state.tick_count}`;
  } else {
    $('box-monolith').setAttribute('stroke', '#ef4444');
    $('svg-mono-stat').setAttribute('fill', '#ef4444');
    $('svg-mono-stat').textContent = 'DEAD · SIGSEGV (139)';
    $('scope-mono-readout').textContent = 'DEAD · 0 Hz (SIGSEGV)';
  }
  $('scope-qnx-readout').textContent = `${st.health} · tick ${st.tick_count}`;
}

const ALLOWED_SEV = new Set(['ok', 'info', 'warn', 'danger']);

function renderInspector(traces, secpol, metrics, slog2) {
  // Zero-XSS DOM construction (strictly createElement + textContent; never innerHTML!)
  const hash = JSON.stringify(traces || []);
  if (hash !== lastTraceHash) {
    lastTraceHash = hash;
    const list = $('trace-list');
    list.replaceChildren();
    if (!traces || traces.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'empty-msg mono';
      empty.textContent = 'Trigger a Linux Vanetza scenario below (keys 1–5, C, H, F) to dissect live ETSI frames.';
      list.appendChild(empty);
    } else {
      traces.forEach((tr, i) => {
        const sev = ALLOWED_SEV.has(tr.severity) ? tr.severity : 'info';
        const det = document.createElement('details');
        det.className = `trace-item sev-${sev}`;
        if (i === 0) det.open = true;

        const sum = document.createElement('summary');
        const top = document.createElement('div');
        top.className = 'trace-row-top';
        const proto = document.createElement('span');
        proto.className = 'trace-proto';
        proto.textContent = `${tr.proto} · BTP ${tr.btp_port} · Eth ${tr.ethertype}`;
        const ts = document.createElement('span');
        ts.textContent = String(tr.ts || '');
        top.append(proto, ts);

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
  }

  const spHash = JSON.stringify(secpol || {});
  if (spHash !== lastSecpolHash) {
    lastSecpolHash = spHash;
    const spList = $('secpol-list');
    spList.replaceChildren();
    for (const [k, v] of Object.entries(secpol || {})) {
      const row = document.createElement('div');
      row.className = 'audit-row';
      const s = document.createElement('span');
      s.textContent = String(k);
      const st = document.createElement('strong');
      st.textContent = String(v);
      row.append(s, st);
      spList.appendChild(row);
    }
  }

  if (metrics) {
    $('metrics-strip').textContent =
      `accepted=${metrics.ingest_accepted}  rate_limited=${metrics.ingest_rate_limited}  evicted=${metrics.stations_evicted}\n` +
      `rej_crc=${metrics.rejected_crc}  rej_epoch=${metrics.rejected_epoch}  rej_stale=${metrics.rejected_stale}  rej_bounds=${metrics.rejected_bounds}\n` +
      `denm_cancelled=${metrics.hazards_cancelled}  parser_crashes=${metrics.parser_crashes}  last_sig=${metrics.last_parser_signal}`;
  }

  if (slog2 && slog2.length > 0) {
    // Ensure newest QNX slog2 lines always appear at the top of the side log!
    const slText = slog2.join('\n');
    if (slText !== lastSlogHash) {
      lastSlogHash = slText;
      $('slog2-view').textContent = slText;
      const pane = $('itab-slog2');
      if (pane) pane.scrollTop = 0;
    }
  }
}

function applyLiveData(data) {
  isReplayMode = data.mode === 'INSPECT_REPLAY';
  const qnxOk = Boolean(data.qnx && data.qnx.alive && data.qnx.data);
  const monoOk = Boolean(data.monolith && data.monolith.alive && data.monolith.data);

  $('mode-label').textContent = !qnxOk
    ? 'QNX 8.0 OFFLINE'
    : (isReplayMode ? 'INSPECT · RECORDED QNX 8.0' : 'LIVE QNX OS 8.0');
  $('live-dot').className = `led ${!qnxOk ? 'led-dead' : (isReplayMode ? 'led-warn' : 'led-ok')}`;
  document.querySelectorAll('button[data-scn]').forEach((b) => { b.disabled = isReplayMode; });

  if (!qnxOk) {
    // Fail-conservative UI: NEVER leave a stale CLEAR banner when QNX telemetry is unreachable!
    const box = $('hud-alert');
    box.className = 'hud-alert state-degraded';
    $('hud-alert-glyph').textContent = '!';
    $('hud-alert-kicker').textContent = 'TELEMETRY LINK LOST';
    $('hud-alert-age').textContent = '-- ms';
    $('hud-alert-title').textContent = 'QNX TELEMETRY OFFLINE';
    $('hud-alert-sub').textContent = 'Waiting for QNX OS 8.0 /dev/cits/state (:9100)';
    $('hud-dist').textContent = '-- m';
    $('hud-ttc').textContent = '-- s';
    $('hud-closing').textContent = '-- m/s';
    $('hud-peers').textContent = '0 / 32';
    scope.pushTelemetry(null, monoOk, data.monolith?.data);
    return;
  }

  const { state: st, tracked, metrics } = data.qnx.data;
  if (st.policy_id) {
    const phex = `0x${(Number(st.policy_id) >>> 0).toString(16).padStart(8, '0')}`;
    $('policy-label').textContent = `secpol ${phex} (immutable)`;
    if ($('svg-secpol-title')) {
      $('svg-secpol-title').textContent = `QNX 8.0 MICROKERNEL · SECPOL ${phex}`;
    }
  }
  const lTag = st.left_lane_clear === false ? 'L:OCC' : 'L:CLR';
  const rTag = st.right_lane_clear === false ? 'R:OCC' : 'R:CLR';
  const missed = metrics.missed_deadlines ?? 0;
  $('jitter-label').textContent = `50 Hz · ${lTag} ${rTag} · miss ${missed} · jitter ${metrics.max_tick_jitter_us} µs`;
  $('hud-speed-val').textContent = Math.round((st.ego_speed_cmps || 0) * 0.036);
  $('hud-stop-val').textContent = `STOP ${(st.ego_stopping_m || 0).toFixed(1)} m`;

  // Show active hazard kinematics when a warning triggers; otherwise show live NEAREST tracked V2X peer
  // computed by QNX cits-advisor so DISTANCE / TTC / CLOSING are ALWAYS live and meaningful!
  const hasTrig = Boolean(st.trigger_station_id);
  const hasNear = Boolean(st.nearest_station_id);
  if (hasTrig) {
    $('hud-dist').textContent = `${st.trigger_distance_m.toFixed(1)} m`;
    $('hud-ttc').textContent = st.trigger_ttc_s !== null ? `${st.trigger_ttc_s.toFixed(2)} s` : 'HOLD';
    $('hud-closing').textContent = `${(st.trigger_closing_mps || 0).toFixed(1)} m/s`;
  } else if (hasNear) {
    $('hud-dist').textContent = `${(st.nearest_distance_m || 0).toFixed(1)} m`;
    $('hud-ttc').textContent = st.nearest_ttc_s !== null && st.nearest_ttc_s !== undefined
      ? `${st.nearest_ttc_s.toFixed(2)} s`
      : 'SAFE';
    const cl = st.nearest_closing_mps || 0;
    $('hud-closing').textContent = `${cl >= 0 ? '+' : ''}${cl.toFixed(1)} m/s`;
  } else {
    $('hud-dist').textContent = '-- m';
    $('hud-ttc').textContent = '-- s';
    $('hud-closing').textContent = '0.0 m/s';
  }
  $('hud-peers').textContent = `${st.stations_count} / 32`;
  if (data.maneuver) {
    $('cmd-status').textContent = `${(data.scenario || '').toUpperCase()} · ${data.maneuver}`;
  }

  updateHudAlert(st);
  updateAirlockSvg(st, metrics, monoOk, data.monolith?.data);
  road.update(st, tracked, data.sim_frame || null);
  scope.pushTelemetry(data.qnx.data, monoOk, data.monolith?.data);
  renderInspector(data.traces, data.secpol, metrics, data.slog2);

  // Rear-approach radar indicator showing ALL closing ambulances behind camera!
  const rPill = $('rear-radar-pill');
  if (rPill) {
    const rearAmbs = (data.sim_frame?.cars || []).filter((c) => c.role === 1 && c.z < -12).sort((a, b) => b.z - a.z);
    if (rearAmbs.length > 0) {
      rPill.hidden = false;
      const closest = rearAmbs[0];
      const prefix = rearAmbs.length > 1 ? `${rearAmbs.length}× AMBULANCE CONVOY` : 'AMBULANCE CLOSING REAR LEFT';
      $('rear-radar-txt').textContent = `${prefix} · ${Math.abs(closest.z).toFixed(0)} m · ${Math.round(closest.spd * 3.6)} km/h`;
    } else {
      rPill.hidden = true;
    }
  }
  const pcapBtn = $('btn-export-pcap');
  if (pcapBtn && typeof data.pcap_count === 'number') {
    pcapBtn.textContent = data.pcap_count > 0 ? `↓ Export .pcap (${data.pcap_count})` : '↓ Export .pcap';
  }
}

let pollBusy = false;
async function pollLive() {
  if (pollBusy) return;
  pollBusy = true;
  try {
    const res = await fetch('/api/live', { cache: 'no-store' });
    applyLiveData(await res.json());
  } catch (_) {
    $('live-dot').className = 'led led-dead';
  } finally {
    pollBusy = false;
  }
}

// Prefer single persistent Server-Sent Events (/api/stream) TCP connection -> ZERO TCP connect storms!
function startStream() {
  if (typeof EventSource === 'undefined') {
    pollLive();
    setInterval(pollLive, 110);
    return;
  }
  const es = new EventSource('/api/stream');
  es.onmessage = (ev) => {
    try {
      applyLiveData(JSON.parse(ev.data));
    } catch (_) {}
  };
  es.onerror = () => {
    $('live-dot').className = 'led led-dead';
  };
}

// 60 FPS animation loop (3D highway + live dual oscilloscope + animated IPC airlock packet)
function animate(nowMs) {
  road.render(nowMs);
  scope.render(nowMs);

  packetDotX += 0.9;
  if (packetDotX > 170) packetDotX = 132;
  const dot = $('ipc-packet-dot');
  if (dot) dot.setAttribute('cx', packetDotX.toFixed(1));

  requestAnimationFrame(animate);
}

pollLive();
startStream();
requestAnimationFrame(animate);
