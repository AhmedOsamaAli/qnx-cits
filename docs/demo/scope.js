// 60 FPS High-DPI Dual-Channel Real-Time Heartbeat Oscilloscope.
// Channel 1 (Emerald): QNX-CITS 50 Hz cits-advisor pulse (survives SIGSEGV + shows 11ms fault marker).
// Channel 2 (Crimson): Monolith Baseline pulse (snaps to red FLATLINE on exact same SIGSEGV!).

export class HeartbeatScope {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d');
    this.maxSamples = 480;
    this.qnxBuf = new Float32Array(this.maxSamples);
    this.monoBuf = new Float32Array(this.maxSamples);
    this.qnxStateBuf = new Uint8Array(this.maxSamples);  // 0=dead, 1=ok, 2=degraded
    this.monoStateBuf = new Uint8Array(this.maxSamples); // 0=dead, 1=alive
    this.markers = [];
    this.phase = 0;

    this.qnxAlive = false;
    this.monoAlive = false;
    this.qnxDegraded = false;
    this.lastQnxTick = -1;
    this.lastMonoTick = -1;
    this.lastCrashCount = -1;
    this.wasMonoAlive = false;
    this.sampleAcc = 0;
    this.lastTs = performance.now();

    this._resize = this._resize.bind(this);
    window.addEventListener('resize', this._resize);
    this._resize();
  }

  _resize() {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const rect = this.canvas.getBoundingClientRect();
    if (rect.width < 10 || rect.height < 10) return;
    this.w = rect.width;
    this.h = rect.height;
    this.canvas.width = Math.round(rect.width * dpr);
    this.canvas.height = Math.round(rect.height * dpr);
    this.ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  }

  pushTelemetry(qnxData, monoAlive, monoData) {
    if (qnxData && qnxData.state && qnxData.metrics) {
      const st = qnxData.state;
      const mt = qnxData.metrics;
      const firstFrame = (this.lastQnxTick === -1);
      this.qnxAlive = (st.tick_count !== this.lastQnxTick) || firstFrame;
      this.lastQnxTick = st.tick_count;
      this.qnxDegraded = (st.health !== 'NOMINAL');

      // On first connect to an already-beating QNX advisor, pre-seed prior 50Hz pulses
      // so the oscilloscope displays full-width steady pulses immediately at t=0.
      if (firstFrame && st.tick_count > 40) {
        let ph = this.phase;
        for (let i = 0; i < this.maxSamples; i++) {
          ph = (ph + 0.045) % 1.0;
          const pv = this._pulseShape(ph);
          this.qnxBuf[i] = pv;
          this.qnxStateBuf[i] = this.qnxDegraded ? 2 : 1;
          if (monoAlive) {
            this.monoBuf[i] = pv;
            this.monoStateBuf[i] = 1;
          }
        }
        this.phase = ph;
      }

      if (this.lastCrashCount >= 0 && mt.parser_crashes > this.lastCrashCount) {
        const recMs = (mt.last_recovery_us / 1000).toFixed(1);
        const sigName = mt.last_parser_signal === 11 ? 'SIGSEGV' : `SIG ${mt.last_parser_signal}`;
        this.markers.push({
          ageSamples: 0,
          channel: 1,
          label: `${sigName} -> Ep ${st.active_epoch} (${recMs}ms)`,
          color: '#f59e0b',
        });
      }
      this.lastCrashCount = mt.parser_crashes;
    } else {
      this.qnxAlive = false;
    }

    if (monoAlive && monoData && monoData.state) {
      const mTick = monoData.state.tick_count;
      // Require actual Monolith tick progress (not just stale HTTP 200!)
      this.monoAlive = (this.lastMonoTick === -1) || (mTick !== this.lastMonoTick) || this.monoStalePolls < 4;
      this.monoStalePolls = (mTick === this.lastMonoTick) ? (this.monoStalePolls || 0) + 1 : 0;
      this.lastMonoTick = mTick;
      this.wasMonoAlive = this.monoAlive;
    } else {
      if (this.wasMonoAlive) {
        this.markers.push({
          ageSamples: 0,
          channel: 2,
          label: 'MONOLITH DEAD (EXIT 139)',
          color: '#ef4444',
        });
      }
      this.monoAlive = false;
      this.wasMonoAlive = false;
    }
  }

  _pulseShape(p) {
    // Crisp ECG/real-time heartbeat waveform over phase [0..1)
    if (p < 0.08) return Math.sin((p / 0.08) * Math.PI) * 0.22;
    if (p < 0.14) return -0.18;
    if (p < 0.20) return 0.96;
    if (p < 0.25) return -0.34;
    if (p < 0.36) return Math.sin(((p - 0.25) / 0.11) * Math.PI) * 0.25;
    return 0.0;
  }

  _stepSample() {
    this.qnxBuf.copyWithin(0, 1);
    this.monoBuf.copyWithin(0, 1);
    this.qnxStateBuf.copyWithin(0, 1);
    this.monoStateBuf.copyWithin(0, 1);

    this.phase = (this.phase + 0.045) % 1.0;
    const pVal = this._pulseShape(this.phase);

    this.qnxBuf[this.maxSamples - 1] = this.qnxAlive ? pVal : 0.0;
    this.monoBuf[this.maxSamples - 1] = this.monoAlive ? pVal : 0.0;
    this.qnxStateBuf[this.maxSamples - 1] = !this.qnxAlive ? 0 : (this.qnxDegraded ? 2 : 1);
    this.monoStateBuf[this.maxSamples - 1] = this.monoAlive ? 1 : 0;

    for (const m of this.markers) m.ageSamples += 1;
    while (this.markers.length > 0 && this.markers[0].ageSamples > this.maxSamples) {
      this.markers.shift();
    }
  }

  render(nowMs) {
    const dt = Math.min(0.05, (nowMs - this.lastTs) * 0.001);
    this.lastTs = nowMs;
    this.sampleAcc += dt * 30; // 30 samples/sec -> 16-second visible oscilloscope window
    while (this.sampleAcc >= 1) {
      this._stepSample();
      this.sampleAcc -= 1;
    }

    if (!this.w || !this.h) return;
    const ctx = this.ctx;
    const w = this.w;
    const h = this.h;
    const half = h * 0.5;

    ctx.clearRect(0, 0, w, h);

    // Subtle oscilloscope graticule grid
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.045)';
    ctx.lineWidth = 1;
    for (let x = 0; x < w; x += 48) {
      ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, h); ctx.stroke();
    }
    ctx.strokeStyle = '#1f232b';
    ctx.beginPath(); ctx.moveTo(0, half); ctx.lineTo(w, half); ctx.stroke();

    // Vertical fault / crash markers — strictly separated into CH1 (top) and CH2 (bottom) lanes!
    for (const m of this.markers) {
      const mx = w - (m.ageSamples / this.maxSamples) * w;
      const y0 = m.channel === 1 ? 0 : half;
      const y1 = m.channel === 1 ? half : h;
      ctx.strokeStyle = m.color;
      ctx.lineWidth = 1.2;
      ctx.setLineDash([3, 3]);
      ctx.beginPath(); ctx.moveTo(mx, y0); ctx.lineTo(mx, y1); ctx.stroke();
      ctx.setLineDash([]);

      ctx.font = '700 9.5px ui-monospace, monospace';
      const tw = ctx.measureText(m.label).width;
      const lx = Math.max(4, Math.min(w - tw - 14, mx + 5));
      const ly = m.channel === 1 ? 4 : half + 4;
      ctx.fillStyle = 'rgba(8, 9, 12, 0.88)';
      ctx.fillRect(lx - 3, ly, tw + 8, 14);
      ctx.strokeStyle = m.color;
      ctx.lineWidth = 0.8;
      ctx.strokeRect(lx - 3, ly, tw + 8, 14);
      ctx.fillStyle = m.color;
      ctx.fillText(m.label, lx + 1, ly + 10.5);
    }

    // Channel 1: QNX-CITS (per-sample color so emerald pulses transition smoothly across faults)
    this._drawSegmentedTrace(this.qnxBuf, this.qnxStateBuf, half * 0.68, half * 0.44,
      { 0: '#52525b', 1: '#22c55e', 2: '#f59e0b' });

    // Channel 2: Monolith Baseline (cyan heartbeats turn into crimson flatline right at SIGSEGV!)
    this._drawSegmentedTrace(this.monoBuf, this.monoStateBuf, half + half * 0.68, half * 0.44,
      { 0: '#ef4444', 1: '#38bdf8' });

    if (!this.monoAlive) {
      const deadTxt = 'FLATLINE · 0 Hz · SIGSEGV (EXIT 139)';
      ctx.font = '700 10px ui-monospace, monospace';
      const tw = ctx.measureText(deadTxt).width;
      const badgeLeft = w - tw - 22;
      const ch2MarkerNearRight = this.markers.some((m) => {
        if (m.channel !== 2) return false;
        const mx = w - (m.ageSamples / this.maxSamples) * w;
        return (mx + 185) > badgeLeft;
      });
      if (!ch2MarkerNearRight) {
        ctx.fillStyle = 'rgba(40, 8, 12, 0.88)';
        ctx.fillRect(w - tw - 18, half + 4, tw + 12, 15);
        ctx.fillStyle = '#fca5a5';
        ctx.fillText(deadTxt, w - tw - 12, half + 15);
      }
    }
  }

  _drawSegmentedTrace(buf, stateBuf, baseY, amp, palette) {
    const ctx = this.ctx;
    const w = this.w;
    let segStart = 0;
    while (segStart < buf.length - 1) {
      const st = stateBuf[segStart];
      let segEnd = segStart + 1;
      while (segEnd < buf.length && stateBuf[segEnd] === st) segEnd++;
      const color = palette[st] || '#71717a';
      const endIdx = Math.min(buf.length - 1, segEnd);
      // Fast dual-pass glow (eliminates expensive per-frame 2D canvas Gaussian shadowBlur!)
      ctx.beginPath();
      for (let i = segStart; i <= endIdx; i++) {
        const x = (i / (buf.length - 1)) * w;
        const y = baseY - buf[i] * amp;
        if (i === segStart) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.globalAlpha = 0.22;
      ctx.strokeStyle = color;
      ctx.lineWidth = 4.5;
      ctx.stroke();
      ctx.globalAlpha = 1.0;
      ctx.lineWidth = st === 0 ? 2.0 : 1.75;
      ctx.stroke();
      segStart = segEnd;
    }
  }
}
