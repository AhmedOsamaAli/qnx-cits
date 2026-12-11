// Continuous 60 Hz Composable Multi-Hazard IDM Autobahn Simulator for QNX-CITS Static Replay.
// Mirrors host/bridge/traffic_sim.hpp with an upgraded C2-continuous interruptible Quintic
// lane planner so arbitrary rapid sequences of 100+ actions never jump, pop, deadlock, or collide.

export const LANE_LEFT_X = -3.7;   // West = Viewer Left
export const LANE_CENTER_X = 0.0;
export const LANE_RIGHT_X = 3.7;   // East = Viewer Right
const VEHICLE_LENGTH_M = 5.4;
const HARD_MIN_GAP_Z = 9.0;
const LATERAL_OVERLAP_M = 2.25;

const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));

// Interruptible C2-continuous Quintic lane planner preserving current lateral velocity v0:
//   x(0) = x0, x'(0) = v0, x''(0) = 0, x(T) = x1, x'(T) = 0, x''(T) = 0
class InterruptibleQuinticPlanner {
  constructor() {
    this.startX = 0;
    this.targetX = 0;
    this.v0 = 0;
    this.elapsed = 0;
    this.duration = 2.0;
    this.active = false;
  }

  begin(curX, curVx, newTargetX) {
    if (Math.abs(newTargetX - curX) < 0.08 && Math.abs(curVx) < 0.05) {
      this.startX = newTargetX;
      this.targetX = newTargetX;
      this.v0 = 0;
      this.active = false;
      return;
    }
    if (this.active && Math.abs(this.targetX - newTargetX) < 0.08) return;
    this.startX = curX;
    this.targetX = newTargetX;
    this.v0 = clamp(curVx, -3.5, 3.5);
    this.elapsed = 0;
    const dist = Math.abs(newTargetX - curX);
    this.duration = clamp(dist * 0.58 + 0.35, 1.35, 2.55);
    this.active = true;
  }

  step(dt) {
    if (!this.active) return { x: this.targetX, vx: 0 };
    this.elapsed += dt;
    const T = this.duration;
    const u = clamp(this.elapsed / T, 0, 1);
    const u2 = u * u;
    const u3 = u2 * u;
    const u4 = u3 * u;
    const u5 = u4 * u;
    const dx = this.targetX - this.startX;
    const v0T = this.v0 * T;

    const c3 = 10 * dx - 6 * v0T;
    const c4 = -15 * dx + 8 * v0T;
    const c5 = 6 * dx - 3 * v0T;

    const x = this.startX + v0T * u + c3 * u3 + c4 * u4 + c5 * u5;
    const vx = (v0T + 3 * c3 * u2 + 4 * c4 * u3 + 5 * c5 * u4) / T;

    if (u >= 1) {
      this.active = false;
      this.v0 = 0;
      return { x: this.targetX, vx: 0 };
    }
    return { x, vx };
  }
}

function makeVehicle(id, relZ, eastX, speedMps, desiredMps, role, active) {
  return {
    id,
    denmSeq: 1,
    relZ,
    eastX,
    speedMps,
    desiredMps,
    accelMps2: 0,
    role,       // 0=car, 1=ambulance, 2=roadworks, 3=eebl
    active,
    releasing: false,
  };
}

export class ContinuousAutobahnSim {
  constructor() {
    this.egoEastX = 0.0;
    this.egoLatVel = 0.0;
    this.egoSpeedMps = 25.0; // 90 km/h Autobahn cruise
    this.egoYawRad = 0.0;
    this.egoAccelMps2 = 0.0;
    this.maneuver = 'CRUISE_CENTER';
    this.simTimeS = 0.0;

    this.lanePlan = new InterruptibleQuinticPlanner();
    this.bg = [
      makeVehicle(41001, 75.0, LANE_RIGHT_X, 20.5, 20.5, 0, true),
      makeVehicle(41002, -42.0, LANE_LEFT_X, 29.5, 29.5, 0, true),
    ];
    this.ambulances = [
      makeVehicle(91101, -125.0, LANE_CENTER_X, 36.5, 36.5, 1, false),
      makeVehicle(91102, -180.0, LANE_CENTER_X, 36.5, 36.5, 1, false),
      makeVehicle(91103, -235.0, LANE_CENTER_X, 36.5, 36.5, 1, false),
    ];
    this.roadworks = [
      makeVehicle(43005, 175.0, LANE_CENTER_X, 0.0, 0.0, 2, false),
      makeVehicle(43006, 290.0, LANE_RIGHT_X, 0.0, 0.0, 2, false),
      makeVehicle(43007, 405.0, LANE_CENTER_X, 0.0, 0.0, 2, false),
    ];
    this.eebl = makeVehicle(42007, 44.0, LANE_CENTER_X, 16.0, 10.0, 3, false);

    this.denmSeqCounter = 7;
    this.rwSpawnToggle = 0;

    // QNX-CITS vs Monolith live fault / flood state (never resets vehicles!)
    this.monolithAlive = true;
    this.monolithPid = 376856;
    this.parserPid = 372759;
    this.activeEpoch = 1;
    this.parserCrashes = 0;
    this.lastRecoveryUs = 0;
    this.recoveryHoldS = 0;      // Visible fail-conservative recovery beat (~0.85 s UI window; 16.4 ms QNX measured)
    this.heldAdvisory = null;
    this.sybilActiveS = 0;       // Auto-decays cleanly or toggled off by Cruise
    this.tickAccumulator = 0;
    this.qnxTickCount = 4452;
    this.monoTickCount = 3783;
    this.lastEventText = 'Autobahn cruise nominal · QNX 8.0 4-process secpol stack online';

    // Pre-allocated scratch buffers (ZERO per-frame object/array allocations in 60 Hz hot loop!)
    this._allBuf = [];
    this._carsBuf = Array.from({ length: 12 }, () => ({ id: 0, x: 0, z: 0, spd: 0, role: 0 }));
    this._simFrame = { ego_east: 0, ego_speed: 25, ego_yaw: 0, maneuver: 'CRUISE_CENTER', cars: this._carsBuf, count: 0 };
    this._stateBuf = {
      advisory: 'CLEAR_NOMINAL', health: 'NOMINAL', unverified_hold: false,
      active_epoch: 1, parser_pid: 372759, data_age_ms: 8, tick_count: 4452,
      ego_valid: true, ego_speed_cmps: 2500, ego_stopping_m: 66.8,
      trigger_station_id: 0, trigger_distance_m: null, trigger_ttc_s: null,
      trigger_closing_mps: 0, trigger_cause: 0, trigger_sub_cause: 0,
      nearest_station_id: 0, nearest_distance_m: null, nearest_ttc_s: null,
      nearest_closing_mps: 0, stations_count: 2, policy_id: 0xd0c05808,
    };
  }

  forEachActive(fn) {
    for (const c of this.bg) if (c.active) fn(c);
    for (const a of this.ambulances) if (a.active) fn(a);
    for (const r of this.roadworks) if (r.active) fn(r);
    if (this.eebl.active) fn(this.eebl);
  }

  activeAmbulanceCount() {
    let n = 0;
    for (const a of this.ambulances) if (a.active) n++;
    return n;
  }

  activeRoadworksCount() {
    let n = 0;
    for (const r of this.roadworks) if (r.active) n++;
    return n;
  }

  isEeblBraking() {
    return this.eebl.active && !this.eebl.releasing;
  }

  static snapLane(x) {
    if (x < -1.85) return LANE_LEFT_X;
    if (x > 1.85) return LANE_RIGHT_X;
    return LANE_CENTER_X;
  }

  static idmAccel(v, v0, gapM, dvClosing, aMax = 3.2, bComf = 4.5, s0 = 16.0, T = 1.25) {
    const freeTerm = v0 > 0.1 ? (1.0 - Math.pow(v / v0, 4.0)) : -1.0;
    let intTerm = 0.0;
    if (gapM < 140.0) {
      const safeGap = Math.max(1.0, gapM);
      const sStar = s0 + Math.max(0.0, v * T + (v * dvClosing) / (2.0 * Math.sqrt(aMax * bComf)));
      intTerm = (sStar / safeGap) * (sStar / safeGap);
    }
    return clamp(aMax * (freeTerm - intTerm), -8.0, aMax);
  }

  isLaneSafeForEgo(targetX) {
    let safe = true;
    this.forEachActive((v) => {
      if (!safe) return;
      if (Math.abs(v.eastX - targetX) >= LATERAL_OVERLAP_M + 0.35) return;
      if (v.relZ >= -24.0 && v.relZ <= 28.0) { safe = false; return; }
      const relV = v.speedMps - this.egoSpeedMps;
      for (let t = 0.5; t <= 3.0; t += 0.5) {
        const zFut = v.relZ + relV * t;
        if (zFut >= -16.0 && zFut <= 18.0) { safe = false; return; }
      }
    });
    return safe;
  }

  laneHasEmergencyCorridor(laneX) {
    for (const a of this.ambulances) {
      if (a.active && Math.abs(a.eastX - laneX) < 1.8 && a.relZ >= -165.0 && a.relZ <= 38.0) {
        return true;
      }
    }
    return false;
  }

  laneHasRoadworksAhead(laneX, maxZ = 140.0) {
    for (const r of this.roadworks) {
      if (r.active && Math.abs(r.eastX - laneX) < 1.8 && r.relZ >= -18.0 && r.relZ <= maxZ) {
        return true;
      }
    }
    return false;
  }

  laneHasEeblAhead(laneX) {
    return this.isEeblBraking()
      && Math.abs(this.eebl.eastX - laneX) < 1.8
      && this.eebl.relZ >= -12.0
      && this.eebl.relZ <= 115.0;
  }

  nearestFrontForEgo() {
    let bestGap = 999.0;
    let bestDv = 0.0;
    this.forEachActive((v) => {
      if (v.relZ <= 0.0) return;
      const overlapsCur = Math.abs(v.eastX - this.egoEastX) < LATERAL_OVERLAP_M;
      const overlapsTgt = this.lanePlan.active && Math.abs(v.eastX - this.lanePlan.targetX) < LATERAL_OVERLAP_M;
      if (!overlapsCur && !overlapsTgt) return;
      const gap = v.relZ - VEHICLE_LENGTH_M;
      if (gap < bestGap) {
        bestGap = gap;
        bestDv = this.egoSpeedMps - v.speedMps;
      }
    });
    return { gap: bestGap, dv: bestDv };
  }

  // Smooth composable triggers — NEVER teleport vehicles or hard-cut the camera!
  trigger(name) {
    if (name === 'nominal' || name === 'cancel_denm') {
      // Smoothly release active hazards instead of popping cars out of thin air:
      // - EEBL turns off brake lights and accelerates smoothly off ahead
      // - Close Roadworks stays physical until Ego smoothly passes it behind (-50m);
      //   distant unapproached Roadworks (>145m) cancels before entering close range
      // - Sybil flood clears cleanly; Monolith revives so A/B comparison can be re-tested
      if (this.eebl.active) {
        this.eebl.releasing = true;
        this.eebl.role = 0; // Tail lights & hazards turn off smoothly; accelerates away!
        this.eebl.desiredMps = 36.0;
      }
      for (const r of this.roadworks) {
        if (r.active && (r.relZ > 145.0 || r.relZ < -18.0)) {
          r.active = false;
        }
      }
      this.sybilActiveS = 0;
      this.recoveryHoldS = 0;
      this.heldAdvisory = null;
      if (!this.monolithAlive) {
        this.monolithAlive = true;
        this.monolithPid += 412;
      }
      this.lastEventText = 'Cleared hazards — EEBL releasing smoothly into Autobahn cruise';
      return { kind: 'nominal', message: this.lastEventText };
    }

    if (name === 'eebl') {
      const laneX = ContinuousAutobahnSim.snapLane(this.egoEastX);
      // If EEBL is already active and smoothly ahead in Ego's lane, re-arm braking in-place (ZERO teleport!)
      if (this.eebl.active && Math.abs(this.eebl.eastX - laneX) < 1.8 && this.eebl.relZ > 12.0 && this.eebl.relZ < 85.0) {
        this.eebl.releasing = false;
        this.eebl.role = 3;
        this.eebl.desiredMps = 10.0;
        this.denmSeqCounter = (this.denmSeqCounter % 60000) + 1;
        this.eebl.denmSeq = this.denmSeqCounter;
        this.lastEventText = `EEBL braking re-engaged ${Math.round(this.eebl.relZ)}m ahead in Ego lane`;
        return { kind: 'eebl', message: this.lastEventText };
      }
      this.denmSeqCounter = (this.denmSeqCounter % 60000) + 1;
      let spawnZ = 48.0;
      for (let tries = 0; tries < 8; tries++) {
        let clash = false;
        this.forEachActive((v) => {
          if (v === this.eebl) return;
          if (Math.abs(v.eastX - laneX) < LATERAL_OVERLAP_M && Math.abs(v.relZ - spawnZ) < 26.0) clash = true;
        });
        if (!clash) break;
        spawnZ += 28.0;
      }
      // Match Ego's current speed at spawn so it enters smoothly, then brakes hard at -6 m/s^2!
      const startSpd = clamp(Math.max(this.egoSpeedMps * 0.85, 16.0), 14.0, 26.0);
      Object.assign(this.eebl, makeVehicle(42007, spawnZ, laneX, startSpd, 10.0, 3, true));
      this.eebl.denmSeq = this.denmSeqCounter;
      this.lastEventText = `EEBL hard-braking lead vehicle detected ${Math.round(spawnZ)}m ahead`;
      return { kind: 'eebl', message: this.lastEventText };
    }

    if (name === 'ambulance') {
      let slot = null;
      let rearmostZ = -70.0;
      let convoyLane = LANE_LEFT_X;
      let hasConvoy = false;
      for (const a of this.ambulances) {
        if (a.active) {
          rearmostZ = Math.min(rearmostZ, a.relZ);
          convoyLane = a.eastX;
          hasConvoy = true;
        } else if (!slot) {
          slot = a;
        }
      }
      if (!slot) {
        // All 3 ambulance convoy slots already rolling smoothly — keep convoy uninterrupted!
        this.lastEventText = '3-Ambulance emergency convoy already active in corridor';
        return { kind: 'ambulance', message: this.lastEventText };
      }
      let ambLane = hasConvoy ? convoyLane : ContinuousAutobahnSim.snapLane(this.egoEastX);
      if (!hasConvoy && (this.laneHasRoadworksAhead(ambLane, 280.0) || this.laneHasEeblAhead(ambLane))) {
        ambLane = LANE_LEFT_X;
      }
      let spawnZ = this.activeAmbulanceCount() === 0 ? -125.0 : Math.min(-125.0, rearmostZ - 55.0);
      for (let tries = 0; tries < 8; tries++) {
        let clash = false;
        this.forEachActive((v) => {
          if (Math.abs(v.eastX - ambLane) < LATERAL_OVERLAP_M && Math.abs(v.relZ - spawnZ) < 28.0) clash = true;
        });
        if (!clash) break;
        spawnZ -= 35.0;
      }
      Object.assign(slot, makeVehicle(slot.id, spawnZ, ambLane, 36.5, 36.5, 1, true));
      const cnt = this.activeAmbulanceCount();
      const lname = ambLane < -1 ? 'left lane' : (ambLane > 1 ? 'right lane' : 'center lane');
      this.lastEventText = cnt > 1
        ? `Emergency convoy (${cnt} Ambulances) approaching ${lname}`
        : `Emergency Ambulance #${slot.id} approaching ${lname} (131 km/h)`;
      return { kind: 'ambulance', message: this.lastEventText };
    }

    if (name === 'roadworks') {
      let slot = null;
      let farthestZ = 60.0;
      for (const r of this.roadworks) {
        if (r.active) farthestZ = Math.max(farthestZ, r.relZ);
        else if (!slot) slot = r;
      }
      if (!slot) {
        this.lastEventText = '3 staggered Autobahn Roadworks zones already active ahead';
        return { kind: 'roadworks', message: this.lastEventText };
      }
      this.denmSeqCounter = (this.denmSeqCounter % 60000) + 1;
      const laneX = (this.rwSpawnToggle % 2 === 0) ? LANE_CENTER_X : LANE_RIGHT_X;
      this.rwSpawnToggle++;
      let spawnZ = this.activeRoadworksCount() === 0 ? 175.0 : Math.max(175.0, farthestZ + 115.0);
      for (let tries = 0; tries < 8; tries++) {
        let clash = false;
        this.forEachActive((v) => {
          if (Math.abs(v.eastX - laneX) < LATERAL_OVERLAP_M && Math.abs(v.relZ - spawnZ) < 28.0) clash = true;
        });
        if (!clash) break;
        spawnZ += 35.0;
      }
      Object.assign(slot, makeVehicle(slot.id, spawnZ, laneX, 0.0, 0.0, 2, true));
      slot.denmSeq = this.denmSeqCounter;
      const lname = laneX > 1 ? 'Right lane' : 'Center lane';
      this.lastEventText = `Autobahn Roadworks #${slot.id} ahead in ${lname} (${Math.round(spawnZ)}m)`;
      return { kind: 'roadworks', message: this.lastEventText };
    }

    if (name === 'crash_ab') {
      // In-place SIGSEGV injection onto the live moving traffic (ZERO teleport, ZERO reset!)
      const preAdv = this.evaluateSafetyState().advisory;
      this.monolithAlive = false;
      this.parserCrashes += 1;
      this.activeEpoch += 2;
      this.parserPid = 905218 + this.parserCrashes * 4096;
      // Measured QNX OS 8.0 SIGSEGV fast-path recovery distribution (10.93–24.86 ms, median 16.44 ms)
      const measuredUs = [16440, 14640, 13730, 16660, 15040, 17250, 12550, 16220, 14360, 13610];
      this.lastRecoveryUs = measuredUs[(this.parserCrashes - 1) % measuredUs.length];
      this.recoveryHoldS = 0.9; // Brief visible UNVERIFIED_HOLD beat while QNX holds active alert
      this.heldAdvisory = preAdv !== 'CLEAR_NOMINAL' ? preAdv : 'UNKNOWN_DEGRADED';
      this.lastEventText = `SIGSEGV injected -> Monolith DEAD (139); QNX respawned Ep ${this.activeEpoch} in ${(this.lastRecoveryUs / 1000).toFixed(2)} ms`;
      return { kind: 'crash_ab', message: this.lastEventText };
    }

    if (name === 'sybil_flood') {
      this.sybilActiveS = 14.0;
      this.lastEventText = '50x Sybil flood absorbed in-place -> 32-slot proximity guard held';
      return { kind: 'sybil_flood', message: this.lastEventText };
    }

    return { kind: 'nominal', message: this.lastEventText };
  }

  evaluateSafetyState() {
    const curLane = ContinuousAutobahnSim.snapLane(this.egoEastX);
    let advisory = 'CLEAR_NOMINAL';
    let triggerId = 0;
    let triggerDist = null;
    let triggerTtc = null;
    let triggerClosing = 0;
    let triggerCause = 0;
    let triggerSub = 0;

    let nearestId = 0;
    let nearestDist = 9999;
    let nearestClosing = 0;
    this.forEachActive((v) => {
      const d = Math.hypot(v.eastX - this.egoEastX, v.relZ);
      if (d < nearestDist) {
        nearestDist = d;
        nearestId = v.id;
        nearestClosing = v.relZ >= 0 ? (this.egoSpeedMps - v.speedMps) : (v.speedMps - this.egoSpeedMps);
      }
    });

    // Priority 1: EEBL Hard Brake ahead in corridor
    if (this.isEeblBraking() && this.eebl.relZ > -6 && this.eebl.relZ < 115) {
      const dist = Math.hypot(this.eebl.eastX - this.egoEastX, this.eebl.relZ);
      const closing = Math.max(0, this.egoSpeedMps - this.eebl.speedMps);
      advisory = 'BRAKE_ADVISORY';
      triggerId = this.eebl.id;
      triggerDist = dist;
      triggerClosing = closing;
      triggerTtc = closing > 0.35 ? Math.min(25, dist / closing) : null;
      triggerCause = 99;
      triggerSub = 1;
    }

    // Priority 2: Approaching Emergency Vehicle (Ambulance)
    if (advisory === 'CLEAR_NOMINAL') {
      let bestAmb = null;
      let bestD = 9999;
      for (const a of this.ambulances) {
        if (a.active && a.relZ >= -165 && a.relZ <= 42) {
          const d = Math.hypot(a.eastX - this.egoEastX, a.relZ);
          if (d < bestD) { bestD = d; bestAmb = a; }
        }
      }
      if (bestAmb) {
        const closing = bestAmb.relZ < 0 ? Math.max(0, bestAmb.speedMps - this.egoSpeedMps) : 0;
        advisory = 'EMERGENCY_VEHICLE';
        triggerId = bestAmb.id;
        triggerDist = bestD;
        triggerClosing = closing;
        triggerTtc = closing > 0.5 ? Math.min(25, bestD / closing) : null;
        triggerCause = 95;
        triggerSub = 0;
      }
    }

    // Priority 3: Roadworks ahead
    if (advisory === 'CLEAR_NOMINAL') {
      let bestRw = null;
      let bestD = 9999;
      for (const r of this.roadworks) {
        if (r.active && r.relZ >= -12 && r.relZ <= 190) {
          const d = Math.hypot(r.eastX - this.egoEastX, r.relZ);
          if (d < bestD) { bestD = d; bestRw = r; }
        }
      }
      if (bestRw) {
        const closing = Math.max(0, this.egoSpeedMps);
        advisory = 'ROADWORKS';
        triggerId = bestRw.id;
        triggerDist = bestD;
        triggerClosing = closing;
        triggerTtc = closing > 0.5 && Math.abs(bestRw.eastX - curLane) < 1.8 ? Math.min(25, bestD / closing) : null;
        triggerCause = 3;
        triggerSub = 0;
      }
    }

    // Fail-conservative hold during brief SIGSEGV recovery beat (NEVER false CLEAR!)
    const inRecovery = this.recoveryHoldS > 0;
    if (inRecovery && advisory === 'CLEAR_NOMINAL' && this.heldAdvisory) {
      advisory = this.heldAdvisory;
    }

    const v = this.egoSpeedMps;
    const stoppingM = v * 0.75 + (v * v) / (2.0 * 6.5);
    let activeCount = 0;
    this.forEachActive(() => { activeCount++; });
    const stationsCount = this.sybilActiveS > 0 ? 32 : Math.min(32, activeCount);

    const st = this._stateBuf;
    st.advisory = advisory;
    st.health = inRecovery ? 'DEGRADED_RECOVERY' : 'NOMINAL';
    st.unverified_hold = inRecovery;
    st.active_epoch = this.activeEpoch;
    st.parser_pid = inRecovery ? 0 : this.parserPid;
    st.data_age_ms = inRecovery ? 18 : 8;
    st.tick_count = this.qnxTickCount;
    st.ego_speed_cmps = Math.round(v * 100);
    st.ego_stopping_m = stoppingM;
    st.trigger_station_id = triggerId;
    st.trigger_distance_m = triggerDist;
    st.trigger_ttc_s = triggerTtc;
    st.trigger_closing_mps = triggerClosing;
    st.trigger_cause = triggerCause;
    st.trigger_sub_cause = triggerSub;
    st.nearest_station_id = nearestId;
    st.nearest_distance_m = nearestDist < 9000 ? nearestDist : null;
    st.nearest_ttc_s = null;
    st.nearest_closing_mps = nearestClosing;
    st.stations_count = stationsCount;
    return st;
  }

  activeKeys() {
    const keys = [];
    if (this.isEeblBraking()) keys.push('eebl');
    if (this.activeAmbulanceCount() > 0) keys.push('ambulance');
    if (this.activeRoadworksCount() > 0) keys.push('roadworks');
    if (!this.monolithAlive) keys.push('crash_ab');
    if (this.sybilActiveS > 0) keys.push('sybil_flood');
    if (keys.length === 0) keys.push('nominal');
    return keys;
  }

  step(dtRaw) {
    const dt = clamp(dtRaw, 0.001, 0.05);
    this.simTimeS += dt;
    if (this.recoveryHoldS > 0) this.recoveryHoldS = Math.max(0, this.recoveryHoldS - dt);
    if (this.sybilActiveS > 0) this.sybilActiveS = Math.max(0, this.sybilActiveS - dt);

    // Advance 50 Hz QNX & Monolith heartbeat counters smoothly
    this.tickAccumulator += dt * 50.0;
    const ticks = Math.floor(this.tickAccumulator);
    if (ticks > 0) {
      this.tickAccumulator -= ticks;
      this.qnxTickCount += ticks;
      if (this.monolithAlive) this.monoTickCount += ticks;
    }

    const curLane = ContinuousAutobahnSim.snapLane(this.egoEastX);
    const curHasRw = this.laneHasRoadworksAhead(curLane, 140.0);
    const curHasEb = this.laneHasEeblAhead(curLane);
    const curHasEmg = this.laneHasEmergencyCorridor(curLane);
    const emgActive = this.laneHasEmergencyCorridor(LANE_LEFT_X)
      || this.laneHasEmergencyCorridor(LANE_CENTER_X)
      || this.laneHasEmergencyCorridor(LANE_RIGHT_X);

    let desiredSpeed = 25.0;
    this.maneuver = 'CRUISE_CENTER';

    const canStepTo = (destX) => {
      if (Math.abs(destX - this.egoEastX) > 5.0 && !this.isLaneSafeForEgo(LANE_CENTER_X)) return false;
      return this.isLaneSafeForEgo(destX);
    };

    if (curHasEb) {
      desiredSpeed = 10.5; // Smooth moving 38 km/h safety buffer behind EEBL
      this.maneuver = emgActive ? 'BRAKE_HOLD_CORRIDOR' : 'EMERGENCY_BRAKING';
    } else {
      const lanes = [LANE_LEFT_X, LANE_CENTER_X, LANE_RIGHT_X];
      let bestLane = curLane;
      let bestCost = 1e9;
      for (const lx of lanes) {
        let cost = 0;
        if (this.laneHasEmergencyCorridor(lx)) cost += 1000;
        if (this.laneHasRoadworksAhead(lx, 140.0)) cost += 500;
        if (this.laneHasEeblAhead(lx)) cost += 600;
        if (emgActive && lx === LANE_RIGHT_X) cost -= 25;
        if (!emgActive && lx === LANE_CENTER_X) cost -= 15;
        if (Math.abs(lx - curLane) < 0.5) cost -= 5;
        if (cost < bestCost) { bestCost = cost; bestLane = lx; }
      }

      // If an active lane change is heading INTO a newly blocked lane, smoothly re-plan with C2 continuity!
      if (this.lanePlan.active) {
        const tgtBlocked = this.laneHasEmergencyCorridor(this.lanePlan.targetX)
          || this.laneHasRoadworksAhead(this.lanePlan.targetX, 110.0);
        if (tgtBlocked && bestCost < 400 && Math.abs(bestLane - this.lanePlan.targetX) > 0.5 && canStepTo(bestLane)) {
          this.lanePlan.begin(this.egoEastX, this.egoLatVel, bestLane);
        }
        desiredSpeed = emgActive ? 14.5 : 19.8;
        this.maneuver = this.lanePlan.targetX > this.lanePlan.startX ? 'YIELDING_RIGHT' : 'PASSING_LEFT';
      } else if (Math.abs(bestLane - curLane) > 0.5 && bestCost < 400) {
        if (canStepTo(bestLane)) {
          this.lanePlan.begin(this.egoEastX, this.egoLatVel, bestLane);
          desiredSpeed = emgActive ? 14.5 : 19.8;
          this.maneuver = bestLane > curLane ? 'YIELDING_RIGHT' : 'PASSING_LEFT';
        } else {
          desiredSpeed = (curHasRw || curHasEmg) ? 8.5 : 15.0;
          this.maneuver = bestLane > curLane ? 'WAIT_RIGHT_GAP' : 'WAIT_LEFT_GAP';
        }
      } else if (bestCost >= 400) {
        desiredSpeed = 6.5;
        this.maneuver = 'HOLD_FOR_CORRIDOR';
      } else if (emgActive && curLane === LANE_RIGHT_X) {
        desiredSpeed = 14.0;
        this.maneuver = 'YIELD_RIGHT_LANE';
      } else if (this.activeRoadworksCount() > 0 && curLane !== LANE_CENTER_X) {
        desiredSpeed = 20.0;
        this.maneuver = curLane === LANE_LEFT_X ? 'PASSING_LEFT' : 'PASSING_RIGHT';
      } else {
        desiredSpeed = 25.0;
        this.maneuver = 'CRUISE_CENTER';
      }
    }

    // 2. Step C2 Quintic lateral planner
    if (this.lanePlan.active) {
      const { x, vx } = this.lanePlan.step(dt);
      this.egoEastX = x;
      this.egoLatVel = vx;
    } else {
      this.egoLatVel = 0.0;
    }
    const targetYaw = Math.atan2(-this.egoLatVel, Math.max(this.egoSpeedMps, 6.0));
    this.egoYawRad += (targetYaw - this.egoYawRad) * Math.min(1.0, dt * 10.0);

    // 3. Step Ego longitudinal speed via IDM
    const front = this.nearestFrontForEgo();
    const idmS0 = curHasEb ? 10.0 : 16.0;
    const idmT = curHasEb ? 0.85 : 1.3;
    let aEgo = ContinuousAutobahnSim.idmAccel(this.egoSpeedMps, desiredSpeed, front.gap, front.dv, 3.6, 5.5, idmS0, idmT);
    if (curHasEb && (this.egoSpeedMps > desiredSpeed + 0.5 || front.gap < 18.0)) {
      aEgo = Math.min(aEgo, -6.2);
    }
    this.egoAccelMps2 = aEgo;
    this.egoSpeedMps = clamp(this.egoSpeedMps + aEgo * dt, 0.0, 34.0);

    // 4. Advance EEBL car (brakes cleanly to 36 km/h; when releasing, accelerates smoothly off horizon!)
    if (this.eebl.active) {
      let minGap = 999.0;
      let relDv = 0.0;
      for (const r of this.roadworks) {
        if (r.active && Math.abs(r.eastX - this.eebl.eastX) < LATERAL_OVERLAP_M && r.relZ > this.eebl.relZ) {
          const g = (r.relZ - this.eebl.relZ) - VEHICLE_LENGTH_M;
          if (g < minGap) { minGap = g; relDv = this.eebl.speedMps; }
        }
      }
      if (this.eebl.releasing) {
        for (const c of this.bg) {
          if (c.active && Math.abs(c.eastX - this.eebl.eastX) < LATERAL_OVERLAP_M && c.relZ > this.eebl.relZ) {
            const g = (c.relZ - this.eebl.relZ) - VEHICLE_LENGTH_M;
            if (g < minGap) { minGap = g; relDv = this.eebl.speedMps - c.speedMps; }
          }
        }
      }
      // Prevent permanent deadlock if a stationary Roadworks truck sits directly ahead of EEBL
      if (!this.eebl.releasing && minGap < 26.0) {
        this.eebl.releasing = true;
        this.eebl.role = 0;
      }
      if (this.eebl.releasing) {
        if (minGap < 40.0) {
          // Glide smoothly toward an open overtaking lane around slower/stationary traffic
          const passLane = this.eebl.eastX > 1.0 ? LANE_CENTER_X : LANE_LEFT_X;
          this.eebl.eastX += (passLane - this.eebl.eastX) * Math.min(1.0, dt * 2.4);
        }
        const aRel = ContinuousAutobahnSim.idmAccel(this.eebl.speedMps, 36.0, minGap, relDv, 4.5, 5.5, 14.0, 1.0);
        this.eebl.speedMps = clamp(this.eebl.speedMps + aRel * dt, 0.0, 38.0);
      } else {
        const aBase = this.eebl.speedMps > 10.0 ? -6.0 : 0.0;
        const aRw = ContinuousAutobahnSim.idmAccel(this.eebl.speedMps, 10.0, minGap, relDv, 3.0, 6.0, 12.0, 1.0);
        this.eebl.speedMps = clamp(this.eebl.speedMps + Math.min(aBase, aRw) * dt, 0.0, 28.0);
      }
      this.eebl.relZ += (this.eebl.speedMps - this.egoSpeedMps) * dt;
      if (this.eebl.relZ > 195.0 || this.eebl.relZ < (this.eebl.releasing ? -38.0 : -55.0)) {
        this.eebl.active = false;
        this.eebl.releasing = false;
      }
    }

    // 5. Advance active Ambulances with convoy IDM headway
    for (let i = 0; i < this.ambulances.length; i++) {
      const a = this.ambulances[i];
      if (!a.active) continue;
      let minGap = 999.0;
      let relDv = 0.0;
      const ambCheck = (fz, fx, fspd) => {
        if (Math.abs(fx - a.eastX) >= LATERAL_OVERLAP_M || fz <= a.relZ) return;
        const g = (fz - a.relZ) - VEHICLE_LENGTH_M;
        if (g < minGap) { minGap = g; relDv = a.speedMps - fspd; }
      };
      for (let j = 0; j < this.ambulances.length; j++) {
        if (i !== j && this.ambulances[j].active) ambCheck(this.ambulances[j].relZ, this.ambulances[j].eastX, this.ambulances[j].speedMps);
      }
      ambCheck(0.0, this.egoEastX, this.egoSpeedMps);
      if (this.eebl.active) ambCheck(this.eebl.relZ, this.eebl.eastX, this.eebl.speedMps);
      for (const c of this.bg) if (c.active) ambCheck(c.relZ, c.eastX, c.speedMps);
      for (const r of this.roadworks) if (r.active) ambCheck(r.relZ, r.eastX, 0.0);

      const aa = ContinuousAutobahnSim.idmAccel(a.speedMps, a.desiredMps, minGap, relDv, 4.0, 6.0, 18.0, 1.0);
      a.speedMps = clamp(a.speedMps + aa * dt, 0.0, 42.0);
      a.relZ += (a.speedMps - this.egoSpeedMps) * dt;
      if (a.relZ > 155.0) a.active = false;
    }

    // 6. Advance active Roadworks trucks (approach smoothly -> Ego passes -> auto-clear behind -50 m!)
    for (const r of this.roadworks) {
      if (!r.active) continue;
      r.relZ -= this.egoSpeedMps * dt;
      if (r.relZ < -50.0) r.active = false;
    }

    // 7. Advance background cruising traffic with full IDM + safe clear-slot wrapping
    for (let idx = 0; idx < this.bg.length; idx++) {
      const c = this.bg[idx];
      if (!c.active) continue;
      let minGap = 999.0;
      let relDv = 0.0;
      const checkFront = (fz, fx, fspd) => {
        if (Math.abs(fx - c.eastX) >= LATERAL_OVERLAP_M || fz <= c.relZ) return;
        const g = (fz - c.relZ) - VEHICLE_LENGTH_M;
        if (g < minGap) { minGap = g; relDv = c.speedMps - fspd; }
      };
      checkFront(0.0, this.egoEastX, this.egoSpeedMps);
      if (this.lanePlan.active) checkFront(0.0, this.lanePlan.targetX, this.egoSpeedMps);
      if (this.eebl.active) checkFront(this.eebl.relZ, this.eebl.eastX, this.eebl.speedMps);
      for (const r of this.roadworks) if (r.active) checkFront(r.relZ, r.eastX, 0.0);
      for (const a of this.ambulances) if (a.active) checkFront(a.relZ, a.eastX, a.speedMps);
      for (let j = 0; j < this.bg.length; j++) {
        if (j !== idx && this.bg[j].active) checkFront(this.bg[j].relZ, this.bg[j].eastX, this.bg[j].speedMps);
      }

      let v0 = c.desiredMps;
      for (const a of this.ambulances) {
        if (a.active && Math.abs(a.eastX - c.eastX) < LATERAL_OVERLAP_M && c.relZ > a.relZ && (c.relZ - a.relZ) < 60.0) {
          v0 = Math.max(v0, a.speedMps + 2.5);
        }
      }
      const acc = ContinuousAutobahnSim.idmAccel(c.speedMps, v0, minGap, relDv, 3.2, 5.5, 14.0, 1.2);
      c.accelMps2 = acc;
      c.speedMps = clamp(c.speedMps + acc * dt, 0.0, 42.0);
      c.relZ += (c.speedMps - this.egoSpeedMps) * dt;

      const isZClear = (zCand) => {
        if (Math.abs(c.eastX - this.egoEastX) < LATERAL_OVERLAP_M && Math.abs(zCand) < 35.0) return false;
        let ok = true;
        this.forEachActive((v) => {
          if (v === c) return;
          if (Math.abs(v.eastX - c.eastX) < LATERAL_OVERLAP_M && Math.abs(v.relZ - zCand) < 42.0) ok = false;
        });
        return ok;
      };
      if (c.relZ > 195.0) {
        for (const cand of [-52.0, -95.0, -140.0, -195.0]) {
          if (isZClear(cand)) { c.relZ = cand; c.speedMps = c.desiredMps; break; }
        }
      } else if (c.relZ < -68.0) {
        for (const cand of [185.0, 235.0, 290.0, 350.0]) {
          if (isZClear(cand)) { c.relZ = cand; c.speedMps = c.desiredMps; break; }
        }
      }
    }

    // 8. Global mathematical non-penetration solver (0 collisions guaranteed)
    this.enforceNonPenetration();
  }

  enforceNonPenetration() {
    const all = this._allBuf;
    all.length = 0;
    for (let i = 0; i < this.roadworks.length; i++) if (this.roadworks[i].active) all.push(this.roadworks[i]);
    if (this.eebl.active) all.push(this.eebl);
    for (let i = 0; i < this.ambulances.length; i++) if (this.ambulances[i].active) all.push(this.ambulances[i]);
    for (let i = 0; i < this.bg.length; i++) if (this.bg[i].active) all.push(this.bg[i]);

    for (let pass = 0; pass < 2; pass++) {
      for (const v of all) {
        if (Math.abs(v.eastX - this.egoEastX) < LATERAL_OVERLAP_M && Math.abs(v.relZ) < HARD_MIN_GAP_Z) {
          if (v.relZ >= 0.0) {
            v.relZ = HARD_MIN_GAP_Z;
            this.egoSpeedMps = Math.min(this.egoSpeedMps, v.speedMps);
          } else {
            v.relZ = -HARD_MIN_GAP_Z;
            v.speedMps = Math.min(v.speedMps, this.egoSpeedMps);
          }
        }
      }
      for (let i = 0; i < all.length; i++) {
        for (let j = i + 1; j < all.length; j++) {
          const a = all[i];
          const b = all[j];
          if (Math.abs(a.eastX - b.eastX) >= LATERAL_OVERLAP_M) continue;
          const dz = b.relZ - a.relZ;
          if (Math.abs(dz) >= HARD_MIN_GAP_Z) continue;
          if (a.role === 2 && b.role !== 2) {
            b.relZ = dz >= 0 ? (a.relZ + HARD_MIN_GAP_Z) : (a.relZ - HARD_MIN_GAP_Z);
            if (dz < 0) b.speedMps = 0.0;
          } else if (b.role === 2 && a.role !== 2) {
            a.relZ = dz >= 0 ? (b.relZ - HARD_MIN_GAP_Z) : (b.relZ + HARD_MIN_GAP_Z);
            if (dz > 0) a.speedMps = 0.0;
          } else if (dz >= 0) {
            a.relZ = b.relZ - HARD_MIN_GAP_Z;
            a.speedMps = Math.min(a.speedMps, b.speedMps);
          } else {
            b.relZ = a.relZ - HARD_MIN_GAP_Z;
            b.speedMps = Math.min(b.speedMps, a.speedMps);
          }
        }
      }
    }
  }

  hasCollision() {
    const boxes = [{ z: 0.0, x: this.egoEastX }];
    this.forEachActive((v) => boxes.push({ z: v.relZ, x: v.eastX }));
    for (let i = 0; i < boxes.length; i++) {
      for (let j = i + 1; j < boxes.length; j++) {
        if (Math.abs(boxes[i].x - boxes[j].x) < 2.0 && Math.abs(boxes[i].z - boxes[j].z) < 6.0) {
          return true;
        }
      }
    }
    return false;
  }

  toSimFrame() {
    const buf = this._carsBuf;
    let n = 0;
    const pushV = (v) => {
      const slot = buf[n++];
      slot.id = v.id; slot.x = v.eastX; slot.z = v.relZ; slot.spd = v.speedMps; slot.role = v.role;
    };
    for (let i = 0; i < this.bg.length; i++) if (this.bg[i].active) pushV(this.bg[i]);
    for (let i = 0; i < this.ambulances.length; i++) if (this.ambulances[i].active) pushV(this.ambulances[i]);
    for (let i = 0; i < this.roadworks.length; i++) if (this.roadworks[i].active) pushV(this.roadworks[i]);
    if (this.eebl.active) pushV(this.eebl);
    const sf = this._simFrame;
    sf.ego_east = this.egoEastX;
    sf.ego_speed = this.egoSpeedMps;
    sf.ego_yaw = this.egoYawRad;
    sf.maneuver = this.maneuver;
    sf.count = n;
    return sf;
  }
}
