// 60 FPS 3D-Perspective Highway Visualizer (Rivian 2.5D ADAS / VW Car2X style).
// Zero external dependencies — pure pinhole camera projection on high-DPI HTML5 Canvas.

export class Road3DRenderer {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d');
    this.scrollM = 0;
    this.lastTs = performance.now();
    this.state = null;
    this.tracked = { stations: [], hazards: [] };
    this.smoothSpeedMps = 25;
    this.smoothStopM = 89.6;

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

  update(state, tracked) {
    this.state = state;
    this.tracked = tracked || { stations: [], hazards: [] };
  }

  // Pinhole camera behind & above Ego (Ego sits at x=0, z=0 on the road).
  project(wx, wy, wz) {
    const camY = 6.6;
    const camZ = -14.5;
    const dz = wz - camZ;
    if (dz <= 0.8) return null;
    const focal = Math.min(this.w, this.h) * 1.18;
    const horizonY = this.h * 0.34;
    const sx = (this.w * 0.5) + (wx / dz) * focal;
    const sy = horizonY + ((camY - wy) / dz) * focal;
    const scale = focal / dz;
    return { x: sx, y: sy, scale, dz };
  }

  _poly(pts, fill, stroke = null, lineWidth = 1) {
    const ctx = this.ctx;
    ctx.beginPath();
    pts.forEach((p, i) => (i === 0 ? ctx.moveTo(p.x, p.y) : ctx.lineTo(p.x, p.y)));
    ctx.closePath();
    if (fill) { ctx.fillStyle = fill; ctx.fill(); }
    if (stroke) { ctx.strokeStyle = stroke; ctx.lineWidth = lineWidth; ctx.stroke(); }
  }

  _drawRoadSurface(tSec) {
    const ctx = this.ctx;
    const w = this.w;
    const h = this.h;
    const horizonY = h * 0.34;

    // Sky / twilight horizon gradient
    const sky = ctx.createLinearGradient(0, 0, 0, horizonY + 24);
    sky.addColorStop(0, '#050608');
    sky.addColorStop(0.75, '#0b0e14');
    sky.addColorStop(1, '#151b26');
    ctx.fillStyle = sky;
    ctx.fillRect(0, 0, w, horizonY + 24);

    // Subtle ground plane below horizon
    const ground = ctx.createLinearGradient(0, horizonY, 0, h);
    ground.addColorStop(0, '#0c0f14');
    ground.addColorStop(1, '#07080b');
    ctx.fillStyle = ground;
    ctx.fillRect(0, horizonY, w, h - horizonY);

    // Subtle horizon glow line
    ctx.strokeStyle = 'rgba(56, 189, 248, 0.16)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(0, horizonY);
    ctx.lineTo(w, horizonY);
    ctx.stroke();

    // 3-lane Autobahn asphalt polygon (lane width = 3.7m -> total width = 12.2m incl shoulders)
    const pNearL = this.project(-6.4, 0, -10);
    const pNearR = this.project(6.4, 0, -10);
    const pFarR = this.project(6.4, 0, 320);
    const pFarL = this.project(-6.4, 0, 320);
    if (!pNearL || !pFarL) return;

    const asphalt = ctx.createLinearGradient(0, horizonY, 0, h);
    asphalt.addColorStop(0, '#10131a');
    asphalt.addColorStop(0.5, '#151921');
    asphalt.addColorStop(1, '#1a1f29');
    this._poly([pNearL, pNearR, pFarR, pFarL], asphalt);

    // Solid outer edge lines
    for (const edgeX of [-5.7, 5.7]) {
      const a = this.project(edgeX, 0, -10);
      const b = this.project(edgeX, 0, 310);
      if (a && b) {
        ctx.strokeStyle = 'rgba(228, 228, 231, 0.28)';
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        ctx.moveTo(a.x, a.y);
        ctx.lineTo(b.x, b.y);
        ctx.stroke();
      }
    }

    // Scrolling dashed lane dividers (x = -1.9m and +1.9m)
    const dashStep = 14;
    const dashLen = 5.5;
    const offset = this.scrollM % dashStep;
    for (const lx of [-1.9, 1.9]) {
      for (let z = -8 - offset; z < 260; z += dashStep) {
        const z0 = Math.max(-9, z);
        const z1 = z + dashLen;
        if (z1 <= -9) continue;
        const a = this.project(lx, 0, z0);
        const b = this.project(lx, 0, z1);
        if (!a || !b) continue;
        const alpha = Math.max(0.06, 0.42 * (1 - z0 / 260));
        ctx.strokeStyle = `rgba(212, 212, 216, ${alpha.toFixed(3)})`;
        ctx.lineWidth = Math.max(1, a.scale * 0.11);
        ctx.beginPath();
        ctx.moveTo(a.x, a.y);
        ctx.lineTo(b.x, b.y);
        ctx.stroke();
      }
    }

    // Scrolling German Autobahn delineator posts (Leitpfosten) every 40m
    const postStep = 40;
    const postOff = this.scrollM % postStep;
    for (let z = 5 - postOff; z < 260; z += postStep) {
      if (z < -4) continue;
      for (const side of [-7.4, 7.4]) {
        const base = this.project(side, 0, z);
        const top = this.project(side, 1.05, z);
        if (!base || !top) continue;
        const alpha = Math.max(0.1, 0.55 * (1 - z / 260));
        ctx.strokeStyle = `rgba(161, 161, 170, ${alpha.toFixed(3)})`;
        ctx.lineWidth = Math.max(1, base.scale * 0.12);
        ctx.beginPath();
        ctx.moveTo(base.x, base.y);
        ctx.lineTo(top.x, top.y);
        ctx.stroke();
      }
    }

    // Distance reference arcs painted subtly across the road (50m, 100m, 200m)
    for (const dm of [50, 100, 200]) {
      const l = this.project(-5.6, 0, dm);
      const r = this.project(5.6, 0, dm);
      if (!l || !r) continue;
      ctx.strokeStyle = 'rgba(113, 113, 122, 0.24)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(l.x, l.y);
      ctx.lineTo(r.x, r.y);
      ctx.stroke();
      ctx.fillStyle = 'rgba(161, 161, 170, 0.55)';
      ctx.font = '600 10px ui-monospace, monospace';
      ctx.fillText(`${dm} m`, r.x + 8, r.y + 3);
    }

    // Subtle Ego lane ADAS corridor guide rails (Rivian/Tesla soft blue edge glow)
    const isBrake = this.state && this.state.advisory === 'BRAKE_ADVISORY';
    for (const gx of [-1.85, 1.85]) {
      const ga = this.project(gx, 0.02, -4);
      const gb = this.project(gx, 0.02, 140);
      if (ga && gb) {
        const railGrad = ctx.createLinearGradient(0, ga.y, 0, gb.y);
        const rgb = isBrake ? '239, 68, 68' : '56, 189, 248';
        railGrad.addColorStop(0, `rgba(${rgb}, 0.52)`);
        railGrad.addColorStop(0.65, `rgba(${rgb}, 0.18)`);
        railGrad.addColorStop(1, `rgba(${rgb}, 0.0)`);
        ctx.strokeStyle = railGrad;
        ctx.lineWidth = 2.2;
        ctx.beginPath();
        ctx.moveTo(ga.x, ga.y);
        ctx.lineTo(gb.x, gb.y);
        ctx.stroke();
      }
    }

    // Glowing stopping-distance carpet projected onto Ego's center lane!
    if (this.smoothStopM > 4) {
      const zStop = Math.min(220, this.smoothStopM);
      const s0L = this.project(-1.55, 0.02, 2.8);
      const s0R = this.project(1.55, 0.02, 2.8);
      const s1R = this.project(1.55, 0.02, zStop);
      const s1L = this.project(-1.55, 0.02, zStop);
      if (s0L && s1L) {
        const carpetGrad = ctx.createLinearGradient(0, s0L.y, 0, s1L.y);
        if (isBrake) {
          carpetGrad.addColorStop(0, 'rgba(239, 68, 68, 0.36)');
          carpetGrad.addColorStop(1, 'rgba(239, 68, 68, 0.06)');
        } else {
          carpetGrad.addColorStop(0, 'rgba(245, 158, 11, 0.20)');
          carpetGrad.addColorStop(1, 'rgba(245, 158, 11, 0.02)');
        }
        this._poly([s0L, s0R, s1R, s1L], carpetGrad);

        // Animated forward flow chevrons inside the stopping carpet
        const chevRgb = isBrake ? '239, 68, 68' : '245, 158, 11';
        const chevStep = 14;
        const chevPhase = (tSec * (isBrake ? 24 : 12)) % chevStep;
        for (let cz = 8 + chevPhase; cz < zStop - 4; cz += chevStep) {
          const cl = this.project(-1.1, 0.03, cz);
          const cm = this.project(0, 0.03, cz + 3.0);
          const cr = this.project(1.1, 0.03, cz);
          if (cl && cm && cr) {
            const a = Math.max(0.05, 0.36 * (1 - cz / zStop));
            ctx.strokeStyle = `rgba(${chevRgb}, ${a.toFixed(3)})`;
            ctx.lineWidth = 1.6;
            ctx.beginPath();
            ctx.moveTo(cl.x, cl.y);
            ctx.lineTo(cm.x, cm.y);
            ctx.lineTo(cr.x, cr.y);
            ctx.stroke();
          }
        }

        ctx.strokeStyle = isBrake ? 'rgba(239, 68, 68, 0.90)' : 'rgba(245, 158, 11, 0.72)';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(s1L.x, s1L.y);
        ctx.lineTo(s1R.x, s1R.y);
        ctx.stroke();
      }
    }

    // Ego soft headlight beam cone on asphalt
    const h0L = this.project(-0.9, 0.02, 2.2);
    const h0R = this.project(0.9, 0.02, 2.2);
    const h1R = this.project(2.8, 0.02, 34);
    const h1L = this.project(-2.8, 0.02, 34);
    if (h0L && h1L) {
      const beam = ctx.createLinearGradient(0, h0L.y, 0, h1L.y);
      beam.addColorStop(0, 'rgba(56, 189, 248, 0.16)');
      beam.addColorStop(1, 'rgba(56, 189, 248, 0.0)');
      this._poly([h0L, h0R, h1R, h1L], beam);
    }

    void tSec;
  }

  _drawRfWave(wx, wz, colorRgb, tSec, phaseOffset = 0) {
    const ctx = this.ctx;
    for (let ring = 0; ring < 2; ring++) {
      const phase = ((tSec * 0.9 + phaseOffset + ring * 0.5) % 1);
      const radius = 2.5 + phase * 18;
      const alpha = (1 - phase) * 0.55;
      const pts = [];
      for (let i = 0; i < 24; i++) {
        const ang = (i / 24) * Math.PI * 2;
        const p = this.project(wx + Math.cos(ang) * radius * 0.55, 0.04, wz + Math.sin(ang) * radius);
        if (p) pts.push(p);
      }
      if (pts.length > 8) {
        ctx.strokeStyle = `rgba(${colorRgb}, ${alpha.toFixed(3)})`;
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        pts.forEach((p, idx) => (idx === 0 ? ctx.moveTo(p.x, p.y) : ctx.lineTo(p.x, p.y)));
        ctx.closePath();
        ctx.stroke();
      }
    }
  }

  _drawCar3D(wx, wz, opts) {
    const ctx = this.ctx;
    const hw = opts.halfW || 0.98;
    const hl = opts.halfL || 2.38;
    const bh = opts.bodyH || 0.78;
    const ch = opts.cabinH || 1.38;

    // Ground ambient occlusion drop shadow
    const sh = [
      this.project(wx - hw * 1.18, 0.01, wz - hl * 1.08),
      this.project(wx + hw * 1.18, 0.01, wz - hl * 1.08),
      this.project(wx + hw * 1.18, 0.01, wz + hl * 1.08),
      this.project(wx - hw * 1.18, 0.01, wz + hl * 1.08),
    ];
    if (sh.some((p) => !p)) return null;
    this._poly(sh, 'rgba(0, 0, 0, 0.68)');

    // Subtle red taillight reflection pool on the asphalt behind vehicle
    const refL = this.project(wx - hw * 1.05, 0.015, wz - hl - 2.6);
    const refR = this.project(wx + hw * 1.05, 0.015, wz - hl - 2.6);
    const refNL = this.project(wx - hw * 0.9, 0.015, wz - hl);
    const refNR = this.project(wx + hw * 0.9, 0.015, wz - hl);
    if (refL && refNL) {
      const rGrad = ctx.createLinearGradient(0, refNL.y, 0, refL.y);
      rGrad.addColorStop(0, opts.brakeGlow ? 'rgba(239, 68, 68, 0.42)' : 'rgba(239, 68, 68, 0.14)');
      rGrad.addColorStop(1, 'rgba(239, 68, 68, 0.0)');
      this._poly([refNL, refNR, refR, refL], rGrad);
    }

    // Rear wheels (dark low-profile tires visible under bumper)
    for (const side of [-1, 1]) {
      const tx0 = wx + side * hw * 0.88;
      const tx1 = wx + side * hw * 0.60;
      const wBL = this.project(Math.min(tx0, tx1), 0.02, wz - hl * 0.92);
      const wBR = this.project(Math.max(tx0, tx1), 0.02, wz - hl * 0.92);
      const wTR = this.project(Math.max(tx0, tx1), 0.34, wz - hl * 0.92);
      const wTL = this.project(Math.min(tx0, tx1), 0.34, wz - hl * 0.92);
      if (wBL && wTR) this._poly([wBL, wBR, wTR, wTL], '#090a0d');
    }

    // Sculpted lower body rear fascia + metallic hood/deck gradient
    const bRL = this.project(wx - hw, 0.24, wz - hl);
    const bRR = this.project(wx + hw, 0.24, wz - hl);
    const bRTopR = this.project(wx + hw * 0.96, bh, wz - hl * 0.96);
    const bRTopL = this.project(wx - hw * 0.96, bh, wz - hl * 0.96);
    const bFTopR = this.project(wx + hw * 0.90, bh * 0.92, wz + hl);
    const bFTopL = this.project(wx - hw * 0.90, bh * 0.92, wz + hl);
    if (!bRL || !bFTopL) return null;

    // Metallic body shading gradient (front-to-back)
    const bodyGrad = ctx.createLinearGradient(0, bFTopL.y, 0, bRL.y);
    bodyGrad.addColorStop(0, opts.topColor);
    bodyGrad.addColorStop(0.55, opts.rearColor);
    bodyGrad.addColorStop(1, '#0d1016');
    this._poly([bRTopL, bRTopR, bFTopR, bFTopL], bodyGrad, opts.edgeColor, 1.0);

    // Rear bumper fascia with recessed diffuse
    const fasciaGrad = ctx.createLinearGradient(0, bRTopL.y, 0, bRL.y);
    fasciaGrad.addColorStop(0, opts.rearColor);
    fasciaGrad.addColorStop(1, '#090b10');
    this._poly([bRL, bRR, bRTopR, bRTopL], fasciaGrad, opts.edgeColor, 1.0);

    // Sculpted aerodynamic cabin greenhouse + tinted fastback glass + sheen
    const cRL = this.project(wx - hw * 0.72, ch, wz - hl * 0.38);
    const cRR = this.project(wx + hw * 0.72, ch, wz - hl * 0.38);
    const cFL = this.project(wx - hw * 0.70, ch * 0.96, wz + hl * 0.38);
    const cFR = this.project(wx + hw * 0.70, ch * 0.96, wz + hl * 0.38);
    const wRL = this.project(wx - hw * 0.86, bh, wz - hl * 0.82);
    const wRR = this.project(wx + hw * 0.86, bh, wz - hl * 0.82);
    if (cRL && cFL && wRL) {
      const roofGrad = ctx.createLinearGradient(0, cFL.y, 0, cRL.y);
      roofGrad.addColorStop(0, opts.roofColor);
      roofGrad.addColorStop(1, '#111620');
      this._poly([cRL, cRR, cFR, cFL], roofGrad, opts.edgeColor, 0.9);

      // Sloped rear glass with subtle horizon specular glint
      const glassGrad = ctx.createLinearGradient(0, cRL.y, 0, wRL.y);
      glassGrad.addColorStop(0, '#1e293b');
      glassGrad.addColorStop(0.45, '#090d14');
      glassGrad.addColorStop(1, '#06080c');
      this._poly([wRL, wRR, cRR, cRL], glassGrad, 'rgba(255,255,255,0.16)', 0.8);
    }

    // Full-width OLED taillight bar with real volumetric bloom
    const tlL = this.project(wx - hw * 0.86, bh * 0.74, wz - hl - 0.02);
    const tlR = this.project(wx + hw * 0.86, bh * 0.74, wz - hl - 0.02);
    if (tlL && tlR) {
      ctx.save();
      ctx.shadowColor = '#ef4444';
      ctx.shadowBlur = opts.brakeGlow ? 22 : 8;
      ctx.strokeStyle = opts.brakeGlow ? '#ff3b30' : 'rgba(239, 68, 68, 0.80)';
      ctx.lineWidth = Math.max(2, tlL.scale * (opts.brakeGlow ? 0.16 : 0.10));
      ctx.lineCap = 'round';
      ctx.beginPath();
      ctx.moveTo(tlL.x, tlL.y);
      ctx.lineTo(tlR.x, tlR.y);
      ctx.stroke();
      ctx.restore();
    }

    // Roadworks animated amber chevron arrow board
    if (opts.roadworksBoard) {
      const pBL = this.project(wx - hw * 0.95, bh + 0.1, wz - hl * 0.1);
      const pBR = this.project(wx + hw * 0.95, bh + 0.1, wz - hl * 0.1);
      const pTR = this.project(wx + hw * 0.95, bh + 1.55, wz - hl * 0.1);
      const pTL = this.project(wx - hw * 0.95, bh + 1.55, wz - hl * 0.1);
      if (pBL && pTR) {
        this._poly([pBL, pBR, pTR, pTL], '#18181b', '#f59e0b', 1.6);
        const blink = Math.floor(opts.tSec * 3) % 2 === 0;
        const cx = (pBL.x + pTR.x) * 0.5;
        const cy = (pBL.y + pTR.y) * 0.5;
        ctx.fillStyle = blink ? '#fbbf24' : '#92400e';
        ctx.font = `800 ${Math.max(9, Math.round(pBL.scale * 0.75))}px ui-monospace, monospace`;
        ctx.textAlign = 'center';
        ctx.fillText('<<<', cx, cy + 4);
        ctx.textAlign = 'left';
      }
    }

    return this.project(wx, ch + (opts.roadworksBoard ? 0.9 : 0.35), wz);
  }

  _drawCallout(anchor, label, accent) {
    if (!anchor) return;
    const ctx = this.ctx;
    ctx.font = '700 11px ui-monospace, monospace';
    const tw = ctx.measureText(label).width;
    const bx = anchor.x - (tw + 14) * 0.5;
    const by = anchor.y - 28;

    ctx.strokeStyle = accent;
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(anchor.x, anchor.y - 2);
    ctx.lineTo(anchor.x, by + 20);
    ctx.stroke();

    ctx.fillStyle = 'rgba(10, 12, 16, 0.88)';
    ctx.fillRect(bx, by, tw + 14, 20);
    ctx.strokeStyle = accent;
    ctx.strokeRect(bx, by, tw + 14, 20);

    ctx.fillStyle = '#f4f4f5';
    ctx.fillText(label, bx + 7, by + 14);
  }

  _drawRearAmbulanceArc(amb, tSec) {
    const ctx = this.ctx;
    const egoRear = this.project(0, 0.05, -2.8);
    if (!egoRear) return;
    const cx = this.w * 0.5;
    const cy = this.h - 24;
    const pulse = (Math.sin(tSec * 10) + 1) * 0.5;

    ctx.save();
    for (let r = 0; r < 3; r++) {
      const rad = 36 + r * 22 + pulse * 10;
      ctx.strokeStyle = r % 2 === 0
        ? `rgba(56, 189, 248, ${(0.7 - r * 0.2).toFixed(2)})`
        : `rgba(239, 68, 68, ${(0.55 - r * 0.15).toFixed(2)})`;
      ctx.lineWidth = 2.4;
      ctx.beginPath();
      ctx.arc(cx, cy, rad, Math.PI * 1.18, Math.PI * 1.82);
      ctx.stroke();
    }
    const tag = `EMERGENCY APPROACHING BEHIND · ${amb.dist_m} m · ${(amb.speed_cmps * 0.036).toFixed(0)} km/h`;
    ctx.font = '700 11px ui-monospace, monospace';
    const tw = ctx.measureText(tag).width;
    ctx.fillStyle = 'rgba(8, 28, 42, 0.92)';
    ctx.fillRect(cx - tw * 0.5 - 10, cy - 30, tw + 20, 22);
    ctx.strokeStyle = '#38bdf8';
    ctx.strokeRect(cx - tw * 0.5 - 10, cy - 30, tw + 20, 22);
    ctx.fillStyle = '#e0f2fe';
    ctx.textAlign = 'center';
    ctx.fillText(tag, cx, cy - 15);
    ctx.textAlign = 'left';
    ctx.restore();
  }

  render(nowMs) {
    const dt = Math.min(0.05, (nowMs - this.lastTs) * 0.001);
    this.lastTs = nowMs;
    const tSec = nowMs * 0.001;

    const targetSpeed = this.state ? (this.state.ego_speed_cmps || 0) * 0.01 : 0;
    const targetStop = this.state ? (this.state.ego_stopping_m || 0) : 0;
    this.smoothSpeedMps += (targetSpeed - this.smoothSpeedMps) * Math.min(1, dt * 6);
    this.smoothStopM += (targetStop - this.smoothStopM) * Math.min(1, dt * 6);
    this.scrollM += this.smoothSpeedMps * dt;

    if (!this.w || !this.h) return;
    this.ctx.clearRect(0, 0, this.w, this.h);
    this._drawRoadSurface(tSec);

    const egoLat = this.state?.ego_lat_1e7 || 481371540;
    const egoLon = this.state?.ego_lon_1e7 || 115761240;

    // Collect renderable world objects sorted far-to-near (painter's order).
    const objects = [];
    let rearAmbulance = null;

    for (const h of (this.tracked.hazards || [])) {
      const dz = (h.lat_1e7 - egoLat) * 1e-7 * 111195.0;
      const dx = (h.lon_1e7 - egoLon) * 1e-7 * 74300.0;
      if (dz > 3 && dz < 310) {
        objects.push({ kind: h.cause === 3 ? 'roadworks' : 'eebl', dx, dz, dist: h.dist_m, id: h.origin_id });
      }
    }

    for (const s of (this.tracked.stations || [])) {
      const dz = (s.lat_1e7 - egoLat) * 1e-7 * 111195.0;
      const dx = (s.lon_1e7 - egoLon) * 1e-7 * 74300.0;
      if (s.role === 1 && dz < 0) {
        rearAmbulance = s;
        continue;
      }
      if (dz > 3 && dz < 310) {
        const isBraking = s.accel_cmps2 <= -400;
        objects.push({
          kind: s.role === 1 ? 'amb' : (isBraking ? 'eebl' : 'car'),
          dx: isBraking ? dx : (dx === 0 ? 3.7 : dx),
          dz,
          dist: s.dist_m,
          id: s.id,
        });
      }
    }

    objects.sort((a, b) => b.dz - a.dz);

    for (const obj of objects) {
      if (obj.kind === 'eebl') {
        this._drawRfWave(obj.dx, obj.dz, '239, 68, 68', tSec, 0);
        const top = this._drawCar3D(obj.dx, obj.dz, {
          topColor: '#2a161a', rearColor: '#3a1a20', roofColor: '#201014',
          edgeColor: '#ef4444', brakeGlow: true,
        });
        this._drawCallout(top, `EEBL #${obj.id} · ${obj.dist} m`, '#ef4444');
      } else if (obj.kind === 'roadworks') {
        this._drawRfWave(obj.dx, obj.dz, '245, 158, 11', tSec, 0.25);
        const top = this._drawCar3D(obj.dx, obj.dz, {
          halfW: 1.1, halfL: 2.8, bodyH: 0.95, cabinH: 1.0,
          topColor: '#3b240b', rearColor: '#4a2d0d', roofColor: '#2c1b08',
          edgeColor: '#f59e0b', roadworksBoard: true, tSec,
        });
        this._drawCallout(top, `ROADWORKS · ${obj.dist} m`, '#f59e0b');
      } else {
        this._drawRfWave(obj.dx, obj.dz, '56, 189, 248', tSec, 0.5);
        const top = this._drawCar3D(obj.dx, obj.dz, {
          topColor: '#1f2430', rearColor: '#272d3b', roofColor: '#181c26',
          edgeColor: '#71717a', brakeGlow: false,
        });
        this._drawCallout(top, `CAM #${obj.id} · ${obj.dist} m`, '#38bdf8');
      }
    }

    // Always draw Ego vehicle in foreground center lane (z = 0)
    const egoBrake = this.state && this.state.advisory === 'BRAKE_ADVISORY';
    this._drawCar3D(0, 0, {
      topColor: '#283244',
      rearColor: '#1e2635',
      roofColor: '#1b2230',
      edgeColor: '#38bdf8',
      brakeGlow: egoBrake,
    });

    if (rearAmbulance) {
      this._drawRearAmbulanceArc(rearAmbulance, tSec);
    }

    // Subtle degraded caution border inside viewport when parser fault/hold active
    if (this.state && (this.state.health !== 'NOMINAL' || this.state.unverified_hold)) {
      this.ctx.strokeStyle = 'rgba(245, 158, 11, 0.75)';
      this.ctx.lineWidth = 3;
      this.ctx.strokeRect(1.5, 1.5, this.w - 3, this.h - 3);
    }
  }
}
