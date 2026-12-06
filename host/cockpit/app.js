(() => {
  const $ = (id) => document.getElementById(id);

  // Tab switching
  document.querySelectorAll('.tab').forEach((btn) => {
    btn.addEventListener('click', () => {
      document.querySelectorAll('.tab').forEach((b) => b.classList.remove('active'));
      document.querySelectorAll('.tab-body').forEach((p) => p.classList.remove('active'));
      btn.classList.add('active');
      $(`tab-${btn.dataset.tab}`).classList.add('active');
    });
  });

  // Scenario buttons
  document.querySelectorAll('button[data-scn]').forEach((btn) => {
    btn.addEventListener('click', async () => {
      const scn = btn.dataset.scn;
      $('scenario-status').textContent = `Running ${scn}...`;
      try {
        const res = await fetch(`/api/scenario/${scn}`, { method: 'POST' });
        const body = await res.json();
        $('scenario-status').textContent = body.ok ? `Triggered: ${scn}` : `Blocked: ${body.error}`;
      } catch (e) {
        $('scenario-status').textContent = `Error: ${e}`;
      }
    });
  });

  function causeLabel(cause, sub) {
    if (cause === 99 && sub === 1) return 'EEBL Hard Brake (99/1)';
    if (cause === 99) return `Dangerous Situation (99/${sub})`;
    if (cause === 95) return 'Emergency Vehicle (95)';
    if (cause === 3) return 'Roadworks (3)';
    if (cause === 2) return 'Accident (2)';
    return cause ? `Cause ${cause}/${sub}` : 'Nominal';
  }

  function roleLabel(type, role) {
    if (role === 1) return 'Emergency Vehicle';
    if (role === 2) return 'Roadworks Vehicle';
    if (type === 15) return 'Roadside Unit (RSU)';
    if (type === 8) return 'Heavy Truck';
    if (type === 4) return 'Motorcycle';
    return 'Passenger Car';
  }

  function renderCorridor(st, tracked) {
    const egoLat = st.ego_lat_1e7 || 481371540;
    const egoLon = st.ego_lon_1e7 || 115761240;
    const stopM = Math.max(0, Math.min(280, st.ego_stopping_m || 0));
    const pxPerM = 1.45;
    const stopW = Math.max(12, stopM * pxPerM);
    $('stopping-zone').setAttribute('width', stopW.toFixed(1));
    $('stopping-label').setAttribute('x', (266 + stopW / 2).toFixed(1));
    $('stopping-label').textContent = `Stopping: ${stopM.toFixed(1)} m`;

    const layer = $('entities-layer');
    layer.innerHTML = '';

    const items = [];
    for (const s of (tracked.stations || []).slice(0, 8)) {
      const dNorthM = (s.lat_1e7 - egoLat) * 1e-7 * 111195.0;
      const dEastM = (s.lon_1e7 - egoLon) * 1e-7 * 74300.0;
      const isEmergency = s.role === 1;
      const isBraking = s.accel_cmps2 <= -400;
      items.push({
        id: `CAM #${s.id}`,
        dAheadM: dNorthM,
        dLatM: dEastM,
        color: isEmergency ? '#22d3ee' : (isBraking ? '#ef4444' : '#94a3b8'),
        label: isEmergency ? `AMB ${s.dist_m}m` : (isBraking ? `BRAKE ${s.dist_m}m` : `CAR ${s.dist_m}m`),
        urgent: isEmergency || isBraking,
      });
    }
    for (const h of (tracked.hazards || []).slice(0, 6)) {
      const dNorthM = (h.lat_1e7 - egoLat) * 1e-7 * 111195.0;
      const dEastM = (h.lon_1e7 - egoLon) * 1e-7 * 74300.0;
      const isRw = h.cause === 3;
      items.push({
        id: `DENM #${h.origin_id}`,
        dAheadM: dNorthM,
        dLatM: dEastM,
        color: isRw ? '#fb923c' : '#ef4444',
        label: isRw ? `ROADWORKS ${h.dist_m}m` : `EEBL ${h.dist_m}m`,
        urgent: true,
      });
    }

    // Place within visible SVG band [-130m .. +295m] with lane separation to avoid label overlap.
    items.forEach((it, idx) => {
      if (it.dAheadM < -140 || it.dAheadM > 305) return;
      const x = Math.max(46, Math.min(675, 250 + it.dAheadM * pxPerM));
      const laneOffset = it.urgent ? 0 : ((idx % 2 === 0 ? -1 : 1) * 56);
      const y = 170 + laneOffset + Math.max(-50, Math.min(50, it.dLatM));
      const g = document.createElementNS('http://www.w3.org/2000/svg', 'g');
      g.setAttribute('transform', `translate(${x.toFixed(1)},${y.toFixed(1)})`);

      const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
      rect.setAttribute('x', '-18');
      rect.setAttribute('y', '-11');
      rect.setAttribute('width', '36');
      rect.setAttribute('height', '22');
      rect.setAttribute('rx', '5');
      rect.setAttribute('fill', it.color);
      rect.setAttribute('stroke', '#ffffff');
      rect.setAttribute('stroke-width', it.urgent ? '2' : '1');
      g.appendChild(rect);

      const txt = document.createElementNS('http://www.w3.org/2000/svg', 'text');
      txt.setAttribute('x', '0');
      txt.setAttribute('y', it.urgent ? '-18' : '25');
      txt.setAttribute('text-anchor', 'middle');
      txt.setAttribute('fill', '#f8fafc');
      txt.setAttribute('font-size', '11');
      txt.setAttribute('font-weight', '700');
      txt.setAttribute('font-family', 'ui-monospace, monospace');
      txt.textContent = it.label;
      g.appendChild(txt);

      layer.appendChild(g);
    });
  }

  function renderAdvisoryBanner(st) {
    const banner = $('advisory-banner');
    banner.className = 'advisory-banner';
    const holdSuffix = st.unverified_hold ? ' [UNVERIFIED — PARSER RECOVERING]' : '';

    $('advisory-kicker').textContent = `HEALTH: ${st.health} · EPOCH ${st.active_epoch}`;
    $('advisory-age').textContent = `${st.data_age_ms} ms age`;

    if (st.advisory === 'BRAKE_ADVISORY') {
      banner.classList.add('banner-brake');
      $('advisory-icon').textContent = '!';
      $('advisory-title').textContent = `BRAKE ADVISORY — ${st.trigger_distance_m.toFixed(1)} m ahead${holdSuffix}`;
      $('advisory-detail').textContent = `${causeLabel(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id} · TTC ${st.trigger_ttc_s ?? '--'} s · Advisory only`;
    } else if (st.advisory === 'EMERGENCY_VEHICLE') {
      banner.classList.add('banner-amb');
      $('advisory-icon').textContent = '+';
      $('advisory-title').textContent = `EMERGENCY VEHICLE — ${st.trigger_distance_m.toFixed(1)} m${holdSuffix}`;
      $('advisory-detail').textContent = `Closing at ${st.trigger_closing_mps.toFixed(1)} m/s · Station #${st.trigger_station_id} · Yield lane advisory`;
    } else if (st.advisory === 'ROADWORKS' || st.advisory === 'CAUTION') {
      banner.classList.add('banner-warn');
      $('advisory-icon').textContent = '▲';
      $('advisory-title').textContent = `${st.advisory} — ${st.trigger_distance_m.toFixed(1)} m ahead`;
      $('advisory-detail').textContent = `${causeLabel(st.trigger_cause, st.trigger_sub_cause)} · Station #${st.trigger_station_id}`;
    } else if (st.advisory === 'CLEAR_NOMINAL') {
      banner.classList.add('banner-clear');
      $('advisory-icon').textContent = '✓';
      $('advisory-title').textContent = 'CLEAR — NOMINAL V2X MONITORING';
      $('advisory-detail').textContent = 'All QNX 8.0 processes healthy under immutable secpol. No active hazards in corridor.';
    } else {
      banner.classList.add('banner-unknown');
      $('advisory-icon').textContent = '?';
      $('advisory-title').textContent = `DEGRADED — ${st.health}`;
      $('advisory-detail').textContent = 'Fail-conservative mode: never displays CLEAR when parser or ego telemetry is unverified.';
    }
  }

  function renderTables(tracked, metrics, secpol, timeline) {
    const tbody = $('stations-tbody');
    const rows = [];
    for (const h of (tracked.hazards || [])) {
      rows.push(`<tr>
        <td>DENM #${h.origin_id}:${h.seq}</td>
        <td>${causeLabel(h.cause, h.sub_cause)}</td>
        <td>${h.dist_m} m</td>
        <td>Stationary hazard</td>
        <td>Active</td>
      </tr>`);
    }
    for (const s of (tracked.stations || []).slice(0, 12)) {
      const kmh = (s.speed_cmps * 0.036).toFixed(0);
      const acc = (s.accel_cmps2 * 0.01).toFixed(1);
      rows.push(`<tr>
        <td>CAM #${s.id}</td>
        <td>${roleLabel(s.type, s.role)}</td>
        <td>${s.dist_m} m</td>
        <td>${kmh} km/h · ${acc} m/s²</td>
        <td>${s.age_ms} ms</td>
      </tr>`);
    }
    tbody.innerHTML = rows.length ? rows.join('') : '<tr><td colspan="5" class="muted">No ETSI stations tracked yet.</td></tr>';

    $('secpol-probes').innerHTML = Object.entries(secpol || {}).map(([k, v]) =>
      `<div class="secpol-item"><span>${k}</span><strong>${v}</strong></div>`
    ).join('');

    if (metrics) {
      $('metrics-summary').textContent =
        `accepted=${metrics.ingest_accepted} | rate_limited=${metrics.ingest_rate_limited} | ` +
        `rej_crc=${metrics.rejected_crc} | rej_epoch=${metrics.rejected_epoch} | rej_stale=${metrics.rejected_stale} | ` +
        `rej_bounds=${metrics.rejected_bounds} | evicted=${metrics.stations_evicted} | denm_cancelled=${metrics.hazards_cancelled}`;
    }

    $('timeline-list').innerHTML = (timeline || []).map((ev) =>
      `<li><span class="timeline-ts">${ev.ts}</span><span class="timeline-tag">${ev.kind}</span><span>${ev.msg}</span></li>`
    ).join('');
  }

  async function poll() {
    try {
      const res = await fetch('/api/live', { cache: 'no-store' });
      const payload = await res.json();

      const isReplay = payload.mode === 'INSPECT_REPLAY';
      $('mode-pill').textContent = isReplay ? 'INSPECT — RECORDED QNX 8.0' : 'LIVE QNX 8.0 SECPOL';
      $('mode-pill').className = `pill ${isReplay ? 'pill-replay' : 'pill-live'}`;
      document.querySelectorAll('button[data-scn]').forEach((b) => { b.disabled = isReplay; });

      const qnxOk = payload.qnx && payload.qnx.alive && payload.qnx.data;
      if (qnxOk) {
        const { state: st, tracked, metrics } = payload.qnx.data;
        $('tick-pill').textContent = `50 Hz · tick ${st.tick_count}`;
        $('jitter-pill').textContent = `max jitter ${metrics.max_tick_jitter_us} µs`;
        renderAdvisoryBanner(st);
        renderCorridor(st, tracked);

        const egoKmh = ((st.ego_speed_cmps || 0) * 0.036).toFixed(0);
        $('kpi-ego-speed').textContent = `${egoKmh} km/h`;
        $('kpi-stopping').textContent = `Stop dist: ${(st.ego_stopping_m || 0).toFixed(1)} m`;
        $('kpi-dist').textContent = st.trigger_station_id ? `${st.trigger_distance_m.toFixed(1)} m` : '-- m';
        $('kpi-station').textContent = st.trigger_station_id ? `Station #${st.trigger_station_id}` : 'No active trigger';
        $('kpi-ttc').textContent = st.trigger_ttc_s !== null ? `${st.trigger_ttc_s.toFixed(2)} s` : '-- s';
        $('kpi-closing').textContent = `Closing: ${(st.trigger_closing_mps || 0).toFixed(1)} m/s`;
        $('kpi-peers').textContent = `${st.stations_count} / 32`;
        $('kpi-hazards').textContent = `Active DENMs: ${st.hazards_count}`;

        const qCard = $('card-qnx');
        const degraded = st.health !== 'NOMINAL';
        qCard.className = `ab-card ${degraded ? 'ab-degraded' : 'ab-healthy'}`;
        $('qnx-alive-badge').textContent = degraded ? 'DEGRADED' : 'ALIVE';
        $('qnx-alive-badge').className = `status-tag ${degraded ? 'tag-warn' : 'tag-ok'}`;
        $('qnx-advisor-stat').textContent = `Tick #${st.tick_count} · Gen ${st.advisor_gen}`;
        $('qnx-parser-stat').textContent = `PID ${st.parser_pid || 'respawn'} · Ep ${st.active_epoch}`;
        const fWord = metrics.parser_crashes === 1 ? 'fault' : 'faults';
        $('qnx-crash-stat').textContent = `${metrics.parser_crashes} ${fWord} · ${(metrics.last_recovery_us / 1000).toFixed(1)} ms`;

        renderTables(tracked, metrics, payload.secpol, payload.timeline);
      }

      const mCard = $('card-mono');
      if (payload.monolith && payload.monolith.alive && payload.monolith.data) {
        const ms = payload.monolith.data.state;
        mCard.className = 'ab-card ab-healthy';
        $('mono-alive-badge').textContent = 'ALIVE';
        $('mono-alive-badge').className = 'status-tag tag-ok';
        $('mono-pid-stat').textContent = `PID ${ms.parser_pid} · #${ms.tick_count}`;
        $('mono-adv-stat').textContent = ms.advisory;
        $('mono-crash-stat').textContent = '1 process (no isolation)';
      } else {
        mCard.className = 'ab-card ab-dead';
        $('mono-alive-badge').textContent = 'DEAD (SIGSEGV)';
        $('mono-alive-badge').className = 'status-tag tag-dead';
        $('mono-pid-stat').textContent = 'TERMINATED (exit 139)';
        $('mono-adv-stat').textContent = 'LOST — 0 HEARTBEAT';
        $('mono-crash-stat').textContent = 'Warning system died';
      }
    } catch (_) {
      // transient network hiccup while QEMU boots
    }
  }

  poll();
  setInterval(poll, 350);
})();
