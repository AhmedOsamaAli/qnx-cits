// QNX-CITS WebGL OEM 3D Highway Renderer (Three.js r170, 100% local offline MIT bundle).
// Automotive studio ADAS style (QNX Cabin / MBUX Surround Navigation / Rivian highway view):
// - Procedural studio softbox IBL reflections (zero external HDRI files)
// - Sculpted 3D extruded vehicles: Ego sports-fastback, Peer/EEBL sedan, European Rescue
//   Ambulance (strobing blue/red lightbar), Autobahn Roadworks truck (animated LED arrow board)
// - Galvanized steel W-beam guardrails, Autobahn Leitpfosten, glowing ADAS corridor rails,
//   dynamic 3D stopping-distance threat carpet, volumetric V2X RF wavefront rings
// - Interactive 3D cameras: Chase (auto rear-corridor framing for Ambulance), Orbit 360°, Top Map
// - Zero-distortion projected 2D DOM callouts pinned accurately to 3D world positions

import * as THREE from './vendor/three.module.min.js';

// Monotonic corridor distance compression so distant 110m-280m targets remain sculpted & legible
// while their HUD / 3D callout tags always display exact QNX-computed meters.
function compressForwardZ(dzMeters) {
  if (dzMeters <= 50) return dzMeters;
  return 50 + Math.log1p((dzMeters - 50) / 30) * 34;
}

function compressRearZ(absDzMeters) {
  if (absDzMeters <= 12) return -absDzMeters;
  return -(12 + Math.log1p((absDzMeters - 12) / 28) * 6.5);
}

const BASE_LON_1E7 = 115761240; // Center lane reference longitude (Munich Autobahn)

// Procedural studio softbox reflection environment (PMREM) — crisp clearcoat car reflections.
function buildStudioEnv(renderer) {
  const pmrem = new THREE.PMREMGenerator(renderer);
  const envScene = new THREE.Scene();
  envScene.background = new THREE.Color(0x0a0e16);

  const stripBright = new THREE.MeshBasicMaterial({ color: 0xe2e8f0 });
  const stripCyan = new THREE.MeshBasicMaterial({ color: 0x38bdf8 });
  const stripSoft = new THREE.MeshBasicMaterial({ color: 0x94a3b8 });

  // Overhead automotive showroom softbox lightbars (creates real specular ribbons on hood/roof)
  for (const x of [-4.2, 0, 4.2]) {
    const bar = new THREE.Mesh(new THREE.BoxGeometry(0.95, 0.15, 24), x === 0 ? stripBright : stripSoft);
    bar.position.set(x, 8.5, 0);
    envScene.add(bar);
  }
  // Subtle cool-cyan horizon rim reflectors
  for (const side of [-1, 1]) {
    const wall = new THREE.Mesh(new THREE.BoxGeometry(0.2, 2.4, 26), stripCyan);
    wall.position.set(side * 12, 3.2, 0);
    envScene.add(wall);
  }
  const rt = pmrem.fromScene(envScene, 0.04);
  // Dispose temporary PMREM studio scene resources (zero WebGL memory leak!)
  envScene.traverse((obj) => {
    if (obj.geometry) obj.geometry.dispose();
    if (obj.material) obj.material.dispose();
  });
  pmrem.dispose();
  return rt.texture;
}

// High-DPI procedural dark matte Autobahn asphalt texture (micro-grain + lanes + shoulders)
function createAsphaltTexture() {
  const c = document.createElement('canvas');
  c.width = 1024;
  c.height = 1024;
  const ctx = c.getContext('2d');

  ctx.fillStyle = '#11151d';
  ctx.fillRect(0, 0, 1024, 1024);

  // Subtle tire-track wear sheen in each of the 3 lanes
  for (const cx of [196, 512, 828]) {
    for (const off of [-66, 66]) {
      const g = ctx.createLinearGradient(cx + off - 36, 0, cx + off + 36, 0);
      g.addColorStop(0, 'rgba(255,255,255,0)');
      g.addColorStop(0.5, 'rgba(255,255,255,0.036)');
      g.addColorStop(1, 'rgba(255,255,255,0)');
      ctx.fillStyle = g;
      ctx.fillRect(cx + off - 36, 0, 72, 1024);
    }
  }

  // Deterministic fine mineral micro-speckle
  let seed = 1337;
  const rand = () => { seed = (seed * 16807) % 2147483647; return (seed - 1) / 2147483646; };
  for (let i = 0; i < 18000; i++) {
    const x = rand() * 1024;
    const y = rand() * 1024;
    ctx.fillStyle = rand() > 0.5 ? 'rgba(255,255,255,0.03)' : 'rgba(0,0,0,0.08)';
    ctx.fillRect(x, y, 2, 2);
  }

  // Solid outer shoulder lines
  ctx.fillStyle = 'rgba(226, 232, 240, 0.58)';
  ctx.fillRect(46, 0, 14, 1024);
  ctx.fillRect(964, 0, 14, 1024);

  // Dashed lane dividers (±1.88m)
  ctx.fillStyle = 'rgba(226, 232, 240, 0.60)';
  for (const lx of [350, 664]) {
    ctx.fillRect(lx, 60, 10, 390);
    ctx.fillRect(lx, 572, 10, 390);
  }

  const tex = new THREE.CanvasTexture(c);
  tex.wrapS = THREE.ClampToEdgeWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.repeat.set(1, 24);
  tex.anisotropy = 8;
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Dynamic animated chevron texture for the 3D stopping-distance threat carpet
function createCarpetTexture(isDanger) {
  const c = document.createElement('canvas');
  c.width = 256;
  c.height = 512;
  const ctx = c.getContext('2d');
  ctx.clearRect(0, 0, 256, 512);

  const rgb = isDanger ? '239, 68, 68' : '245, 158, 11';
  const base = ctx.createLinearGradient(0, 0, 256, 0);
  base.addColorStop(0, `rgba(${rgb}, 0.04)`);
  base.addColorStop(0.15, `rgba(${rgb}, 0.24)`);
  base.addColorStop(0.85, `rgba(${rgb}, 0.24)`);
  base.addColorStop(1, `rgba(${rgb}, 0.04)`);
  ctx.fillStyle = base;
  ctx.fillRect(0, 0, 256, 512);

  ctx.strokeStyle = `rgba(${rgb}, 0.78)`;
  ctx.lineWidth = 10;
  ctx.lineCap = 'round';
  ctx.lineJoin = 'round';
  for (let y = 70; y < 512; y += 128) {
    ctx.beginPath();
    ctx.moveTo(44, y + 36);
    ctx.lineTo(128, y - 16);
    ctx.lineTo(212, y + 36);
    ctx.stroke();
  }

  const tex = new THREE.CanvasTexture(c);
  tex.wrapS = THREE.ClampToEdgeWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.repeat.set(1, 5);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Animated LED matrix texture for Autobahn Roadworks safety trailer arrow board
function createArrowBoardCanvas() {
  const c = document.createElement('canvas');
  c.width = 256;
  c.height = 256;
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return { canvas: c, ctx: c.getContext('2d'), tex };
}

function drawArrowBoard(board, tSec) {
  const { ctx, tex } = board;
  ctx.fillStyle = '#09090b';
  ctx.fillRect(0, 0, 256, 256);

  ctx.strokeStyle = '#f59e0b';
  ctx.lineWidth = 10;
  ctx.strokeRect(8, 8, 240, 240);

  const flash = Math.floor(tSec * 5) % 2 === 0;
  ctx.fillStyle = flash ? '#fde047' : '#713f12';
  ctx.beginPath(); ctx.arc(46, 42, 16, 0, Math.PI * 2); ctx.fill();
  ctx.fillStyle = !flash ? '#fde047' : '#713f12';
  ctx.beginPath(); ctx.arc(210, 42, 16, 0, Math.PI * 2); ctx.fill();

  const step = Math.floor(tSec * 4) % 3;
  for (let i = 0; i < 3; i++) {
    const cx = 192 - i * 56;
    const lit = (2 - i) === step || step === 2;
    ctx.strokeStyle = lit ? '#fbbf24' : '#422006';
    ctx.lineWidth = 16;
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    ctx.moveTo(cx + 18, 92);
    ctx.lineTo(cx - 18, 146);
    ctx.lineTo(cx + 18, 200);
    ctx.stroke();
  }
  tex.needsUpdate = true;
}

// Ground ambient-occlusion drop shadow texture
function createShadowTex() {
  const c = document.createElement('canvas');
  c.width = 128;
  c.height = 256;
  const ctx = c.getContext('2d');
  const g = ctx.createRadialGradient(64, 128, 12, 64, 128, 64);
  g.addColorStop(0, 'rgba(0, 0, 0, 0.88)');
  g.addColorStop(0.65, 'rgba(0, 0, 0, 0.45)');
  g.addColorStop(1, 'rgba(0, 0, 0, 0)');
  ctx.fillStyle = g;
  ctx.scale(1, 2);
  ctx.fillRect(0, 0, 128, 128);
  return new THREE.CanvasTexture(c);
}

// Reusable sculpted 3D wheel (tire + 5-spoke metallic alloy rim + brake rotor)
function buildWheel(radius = 0.35, width = 0.25) {
  const g = new THREE.Group();
  const tireMat = new THREE.MeshStandardMaterial({ color: 0x101216, roughness: 0.90, metalness: 0.05 });
  const rimMat = new THREE.MeshStandardMaterial({ color: 0xcbd5e1, roughness: 0.20, metalness: 0.92 });
  const discMat = new THREE.MeshStandardMaterial({ color: 0x262c36, roughness: 0.45, metalness: 0.72 });

  const tire = new THREE.Mesh(new THREE.CylinderGeometry(radius, radius, width, 24), tireMat);
  tire.rotation.z = Math.PI / 2;
  g.add(tire);

  const rim = new THREE.Mesh(new THREE.CylinderGeometry(radius * 0.68, radius * 0.68, width + 0.012, 18), discMat);
  rim.rotation.z = Math.PI / 2;
  g.add(rim);

  for (let i = 0; i < 5; i++) {
    const ang = (i / 5) * Math.PI * 2;
    const spoke = new THREE.Mesh(new THREE.BoxGeometry(width + 0.024, radius * 0.58, 0.055), rimMat);
    spoke.position.set(0, Math.cos(ang) * radius * 0.3, Math.sin(ang) * radius * 0.3);
    spoke.rotation.x = ang;
    g.add(spoke);
  }
  return g;
}

// --- SCULPTED 3D VEHICLE BUILDERS (All vehicles face +Z down the highway) ---

function buildSportsSedan(opts, shadowTex) {
  const root = new THREE.Group();
  const wheels = [];

  const bodyPaint = new THREE.MeshPhysicalMaterial({
    color: opts.bodyColor,
    metalness: 0.72,
    roughness: 0.22,
    clearcoat: 1.0,
    clearcoatRoughness: 0.08,
    envMapIntensity: 1.4,
  });
  const glassMat = new THREE.MeshPhysicalMaterial({
    color: 0x09101c,
    metalness: 0.18,
    roughness: 0.05,
    clearcoat: 1.0,
    envMapIntensity: 1.9,
  });
  const trimMat = new THREE.MeshStandardMaterial({ color: 0x0e1117, roughness: 0.65, metalness: 0.35 });

  // Aerodynamic side profile (z from -2.36 rear to +2.36 front)
  const lowerShape = new THREE.Shape();
  lowerShape.moveTo(-2.32, 0.28);
  lowerShape.lineTo(-2.36, 0.78);
  lowerShape.quadraticCurveTo(-2.30, 0.94, -1.96, 0.96);
  lowerShape.lineTo(-1.30, 0.96);
  lowerShape.lineTo(1.22, 0.90);
  lowerShape.quadraticCurveTo(2.12, 0.80, 2.36, 0.56);
  lowerShape.quadraticCurveTo(2.40, 0.34, 2.22, 0.25);
  lowerShape.lineTo(-2.32, 0.28);

  const bodyGeo = new THREE.ExtrudeGeometry(lowerShape, {
    depth: 1.78, bevelEnabled: true, bevelThickness: 0.11, bevelSize: 0.09, bevelSegments: 4,
  });
  bodyGeo.translate(0, 0, -0.89);
  bodyGeo.rotateY(-Math.PI / 2);
  root.add(new THREE.Mesh(bodyGeo, bodyPaint));

  // Tapered fastback greenhouse cabin
  const cabinShape = new THREE.Shape();
  cabinShape.moveTo(-1.58, 0.92);
  cabinShape.quadraticCurveTo(-0.98, 1.38, -0.35, 1.40);
  cabinShape.lineTo(0.42, 1.39);
  cabinShape.quadraticCurveTo(0.86, 1.36, 1.28, 0.90);
  cabinShape.lineTo(-1.58, 0.92);

  const cabinGeo = new THREE.ExtrudeGeometry(cabinShape, {
    depth: 1.38, bevelEnabled: true, bevelThickness: 0.08, bevelSize: 0.06, bevelSegments: 3,
  });
  cabinGeo.translate(0, 0, -0.69);
  cabinGeo.rotateY(-Math.PI / 2);
  root.add(new THREE.Mesh(cabinGeo, glassMat));

  // Painted roof cap + rear diffuser + side mirrors
  const roofCap = new THREE.Mesh(new THREE.BoxGeometry(1.30, 0.055, 1.12), bodyPaint);
  roofCap.position.set(0, 1.425, -0.02);
  root.add(roofCap);

  const diffuser = new THREE.Mesh(new THREE.BoxGeometry(1.78, 0.22, 0.14), trimMat);
  diffuser.position.set(0, 0.30, -2.37);
  root.add(diffuser);

  for (const side of [-1, 1]) {
    const mirror = new THREE.Mesh(new THREE.BoxGeometry(0.24, 0.10, 0.14), bodyPaint);
    mirror.position.set(side * 0.99, 1.02, 0.62);
    root.add(mirror);
  }

  // Subtle QNX cyan diffuser signature accent for Ego
  if (opts.accentColor) {
    const accent = new THREE.Mesh(
      new THREE.BoxGeometry(1.66, 0.035, 0.045),
      new THREE.MeshBasicMaterial({ color: opts.accentColor })
    );
    accent.position.set(0, 0.26, -2.44);
    root.add(accent);
  }

  // Full-width OLED taillight bar + 3rd brake light + hazard blinkers
  const tailMat = new THREE.MeshBasicMaterial({ color: opts.brakeOn ? 0xff2424 : 0xc81e1e });
  const tailBar = new THREE.Mesh(new THREE.BoxGeometry(1.68, 0.095, 0.055), tailMat);
  tailBar.position.set(0, 0.78, -2.42);
  root.add(tailBar);

  const chmslMat = new THREE.MeshBasicMaterial({ color: opts.brakeOn ? 0xff2a2a : 0x2c0d0d });
  const chmsl = new THREE.Mesh(new THREE.BoxGeometry(0.48, 0.036, 0.04), chmslMat);
  chmsl.position.set(0, 1.36, -0.82);
  root.add(chmsl);

  const hazardMat = new THREE.MeshBasicMaterial({ color: 0x3b2406 });
  const hazL = new THREE.Mesh(new THREE.BoxGeometry(0.18, 0.07, 0.06), hazardMat);
  hazL.position.set(-0.78, 0.67, -2.42);
  const hazR = hazL.clone();
  hazR.position.x = 0.78;
  root.add(hazL, hazR);

  // Front LED headlights
  const headMat = new THREE.MeshBasicMaterial({ color: 0xe0f2fe });
  for (const side of [-0.66, 0.66]) {
    const hl = new THREE.Mesh(new THREE.BoxGeometry(0.36, 0.08, 0.06), headMat);
    hl.position.set(side, 0.62, 2.38);
    root.add(hl);
  }

  const tailLight = new THREE.PointLight(0xff2222, opts.brakeOn ? 7.5 : 1.4, 10.5, 1.6);
  tailLight.position.set(0, 0.65, -2.85);
  root.add(tailLight);

  for (const [wx, wz] of [[-0.94, 1.44], [0.94, 1.44], [-0.94, -1.42], [0.94, -1.42]]) {
    const w = buildWheel(0.35, 0.25);
    w.position.set(wx, 0.35, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(
    new THREE.PlaneGeometry(2.65, 5.45),
    new THREE.MeshBasicMaterial({ map: shadowTex, transparent: true, depthWrite: false })
  );
  shadow.rotation.x = -Math.PI / 2;
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, tailMat, chmslMat, hazardMat, tailLight };
}

function buildAmbulance(shadowTex) {
  const root = new THREE.Group();
  const wheels = [];

  const whitePaint = new THREE.MeshPhysicalMaterial({
    color: 0xf1f5f9,
    metalness: 0.22,
    roughness: 0.22,
    clearcoat: 0.9,
    envMapIntensity: 1.25,
  });
  const stripeMat = new THREE.MeshStandardMaterial({ color: 0xe11d48, roughness: 0.35, metalness: 0.2 });
  const glassMat = new THREE.MeshPhysicalMaterial({ color: 0x0a111c, roughness: 0.08, metalness: 0.2, clearcoat: 1.0 });
  const trimMat = new THREE.MeshStandardMaterial({ color: 0x181c24, roughness: 0.7 });

  // Sculpted van front cab
  const cabShape = new THREE.Shape();
  cabShape.moveTo(0.82, 0.36);
  cabShape.lineTo(2.75, 0.36);
  cabShape.lineTo(2.85, 0.85);
  cabShape.quadraticCurveTo(2.75, 1.22, 2.25, 1.32);
  cabShape.lineTo(1.58, 2.08);
  cabShape.lineTo(0.82, 2.12);
  cabShape.lineTo(0.82, 0.36);
  const cabGeo = new THREE.ExtrudeGeometry(cabShape, {
    depth: 1.92, bevelEnabled: true, bevelThickness: 0.08, bevelSize: 0.06, bevelSegments: 3,
  });
  cabGeo.translate(0, 0, -0.96);
  cabGeo.rotateY(-Math.PI / 2);
  root.add(new THREE.Mesh(cabGeo, whitePaint));

  const wind = new THREE.Mesh(new THREE.BoxGeometry(1.76, 0.72, 0.06), glassMat);
  wind.position.set(0, 1.68, 1.92);
  wind.rotation.x = -0.58;
  root.add(wind);

  // High-roof European rescue box module
  const box = new THREE.Mesh(new THREE.BoxGeometry(2.14, 1.98, 3.68), whitePaint);
  box.position.set(0, 1.38, -0.90);
  root.add(box);

  // Rescue red stripes + red cross emblems (both sides + rear doors)
  for (const side of [-1, 1]) {
    const s = new THREE.Mesh(new THREE.BoxGeometry(0.03, 0.24, 3.62), stripeMat);
    s.position.set(side * 1.075, 1.15, -0.90);
    const cH = new THREE.Mesh(new THREE.BoxGeometry(0.035, 0.16, 0.56), stripeMat);
    cH.position.set(side * 1.078, 1.72, -0.85);
    const cV = new THREE.Mesh(new THREE.BoxGeometry(0.035, 0.56, 0.16), stripeMat);
    cV.position.set(side * 1.078, 1.72, -0.85);
    root.add(s, cH, cV);
  }
  const rStripe = new THREE.Mesh(new THREE.BoxGeometry(2.08, 0.24, 0.03), stripeMat);
  rStripe.position.set(0, 1.15, -2.75);
  const rcH = new THREE.Mesh(new THREE.BoxGeometry(0.56, 0.16, 0.035), stripeMat);
  rcH.position.set(0, 1.74, -2.75);
  const rcV = new THREE.Mesh(new THREE.BoxGeometry(0.16, 0.56, 0.035), stripeMat);
  rcV.position.set(0, 1.74, -2.75);
  root.add(rStripe, rcH, rcV);

  const fBump = new THREE.Mesh(new THREE.BoxGeometry(2.04, 0.28, 0.22), trimMat);
  fBump.position.set(0, 0.40, 2.84);
  root.add(fBump);

  const headMat = new THREE.MeshBasicMaterial({ color: 0xf0f9ff });
  const tailMat = new THREE.MeshBasicMaterial({ color: 0xef4444 });
  for (const side of [-1, 1]) {
    const hl = new THREE.Mesh(new THREE.BoxGeometry(0.36, 0.18, 0.06), headMat);
    hl.position.set(side * 0.72, 0.90, 2.86);
    const tl = new THREE.Mesh(new THREE.BoxGeometry(0.20, 0.36, 0.05), tailMat);
    tl.position.set(side * 0.86, 0.88, -2.76);
    root.add(hl, tl);
  }

  // Rooftop dual-zone LED Lightbar (alternating Blue / Red strobes + real colored PointLight)
  const blueMat = new THREE.MeshBasicMaterial({ color: 0x38bdf8 });
  const redMat = new THREE.MeshBasicMaterial({ color: 0xff2244 });
  const barBase = new THREE.Mesh(new THREE.BoxGeometry(1.70, 0.10, 0.30), trimMat);
  barBase.position.set(0, 2.42, 0.58);
  const bluePod = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.16, 0.26), blueMat);
  bluePod.position.set(-0.42, 2.48, 0.58);
  const redPod = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.16, 0.26), redMat);
  redPod.position.set(0.42, 2.48, 0.58);
  const rearBlueL = new THREE.Mesh(new THREE.BoxGeometry(0.36, 0.15, 0.14), blueMat);
  rearBlueL.position.set(-0.80, 2.44, -2.66);
  const rearRedR = new THREE.Mesh(new THREE.BoxGeometry(0.36, 0.15, 0.14), redMat);
  rearRedR.position.set(0.80, 2.44, -2.66);
  root.add(barBase, bluePod, redPod, rearBlueL, rearRedR);

  const strobeLight = new THREE.PointLight(0x38bdf8, 22, 26, 1.4);
  strobeLight.position.set(0, 3.2, 0.4);
  root.add(strobeLight);

  for (const [wx, wz] of [[-1.04, 1.85], [1.04, 1.85], [-1.04, -1.60], [1.04, -1.60]]) {
    const w = buildWheel(0.40, 0.28);
    w.position.set(wx, 0.40, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(
    new THREE.PlaneGeometry(2.9, 6.4),
    new THREE.MeshBasicMaterial({ map: shadowTex, transparent: true, depthWrite: false })
  );
  shadow.rotation.x = -Math.PI / 2;
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, blueMat, redMat, strobeLight };
}

function buildRoadworksTruck(shadowTex) {
  const root = new THREE.Group();
  const wheels = [];

  const orangePaint = new THREE.MeshPhysicalMaterial({
    color: 0xea580c,
    metalness: 0.35,
    roughness: 0.30,
    clearcoat: 0.75,
    envMapIntensity: 1.15,
  });
  const bedMat = new THREE.MeshStandardMaterial({ color: 0x1e232c, roughness: 0.65, metalness: 0.5 });
  const glassMat = new THREE.MeshPhysicalMaterial({ color: 0x090f19, roughness: 0.08, clearcoat: 1.0 });

  const cab = new THREE.Mesh(new THREE.BoxGeometry(2.15, 1.75, 1.85), orangePaint);
  cab.position.set(0, 1.38, 1.85);
  const wind = new THREE.Mesh(new THREE.BoxGeometry(1.92, 0.74, 0.06), glassMat);
  wind.position.set(0, 1.66, 2.78);
  const bed = new THREE.Mesh(new THREE.BoxGeometry(2.26, 0.62, 3.85), bedMat);
  bed.position.set(0, 0.88, -0.95);
  root.add(cab, wind, bed);

  // Tall illuminated Autobahn LED Arrow Matrix Board facing approaching Ego (-Z)
  const arrowBoard = createArrowBoardCanvas();
  const boardFrame = new THREE.Mesh(new THREE.BoxGeometry(2.24, 2.24, 0.18), bedMat);
  boardFrame.position.set(0, 2.28, -2.68);
  const boardFace = new THREE.Mesh(
    new THREE.PlaneGeometry(2.08, 2.08),
    new THREE.MeshBasicMaterial({ map: arrowBoard.tex })
  );
  boardFace.position.set(0, 2.28, -2.78);
  boardFace.rotation.y = Math.PI;
  root.add(boardFrame, boardFace);

  const beaconMat = new THREE.MeshBasicMaterial({ color: 0xfbbf24 });
  for (const side of [-0.72, 0.72]) {
    const b = new THREE.Mesh(new THREE.CylinderGeometry(0.11, 0.13, 0.18, 14), beaconMat);
    b.position.set(side, 2.35, 1.95);
    root.add(b);
  }
  const amberLight = new THREE.PointLight(0xf59e0b, 16, 20, 1.5);
  amberLight.position.set(0, 2.9, -3.1);
  root.add(amberLight);

  for (const [wx, wz] of [[-1.08, 1.82], [1.08, 1.82], [-1.08, -1.70], [1.08, -1.70]]) {
    const w = buildWheel(0.44, 0.30);
    w.position.set(wx, 0.44, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(
    new THREE.PlaneGeometry(3.0, 6.6),
    new THREE.MeshBasicMaterial({ map: shadowTex, transparent: true, depthWrite: false })
  );
  shadow.rotation.x = -Math.PI / 2;
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, arrowBoard, beaconMat, amberLight };
}

// Expanding 3D V2X RF wavefront ring group placed around transmitting peers
function buildRfRings(colorHex) {
  const grp = new THREE.Group();
  const rings = [];
  for (let i = 0; i < 2; i++) {
    const mat = new THREE.MeshBasicMaterial({
      color: colorHex,
      transparent: true,
      opacity: 0.5,
      side: THREE.DoubleSide,
      depthWrite: false,
    });
    const mesh = new THREE.Mesh(new THREE.RingGeometry(0.92, 1.0, 40), mat);
    mesh.rotation.x = -Math.PI / 2;
    mesh.position.y = 0.04;
    grp.add(mesh);
    rings.push({ mesh, mat, offset: i * 0.5 });
  }
  return { group: grp, rings };
}

export class Road3DRenderer {
  constructor(canvas, calloutLayer) {
    this.canvas = canvas;
    this.calloutLayer = calloutLayer;
    this.state = null;
    this.tracked = { stations: [], hazards: [] };
    this.scrollM = 0;
    this.smoothSpeedMps = 25;
    this.smoothStopM = 89.6;
    this.smoothEgoX = 0;
    this.prevEgoX = 0;
    this.peerLerp = new Map(); // station/hazard id -> { x, z } for silky 60 FPS motion
    this.lastArrowStep = -1;   // throttle LED arrow board canvas upload to 5 Hz (zero 60Hz GPU upload!)
    this.calloutPool = [];     // persistent DOM elements (zero innerHTML thrashing at 60 FPS!)
    this.lastTs = performance.now();

    this.camMode = 'chase'; // 'chase' | 'orbit' | 'top'
    this.orbitYaw = 0.46;
    this.orbitPitch = 0.32;
    this.orbitDist = 17.5;
    this.dragging = false;
    this.lastPtr = { x: 0, y: 0 };
    this.onCamModeChange = null;

    this.camPos = new THREE.Vector3(0, 5.2, -12.8);
    this.camTarget = new THREE.Vector3(0, 1.1, 22.0);
    this.tmpProj = new THREE.Vector3();

    this._initWebGL();
    this._bindInteractions();
    this._resize = this._resize.bind(this);
    window.addEventListener('resize', this._resize);
    this._resize();
  }

  _initWebGL() {
    this.renderer = new THREE.WebGLRenderer({
      canvas: this.canvas,
      antialias: true,
      powerPreference: 'high-performance',
    });
    this.renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    this.renderer.toneMapping = THREE.ACESFilmicToneMapping;
    this.renderer.toneMappingExposure = 1.16;
    this.renderer.outputColorSpace = THREE.SRGBColorSpace;

    this.scene = new THREE.Scene();
    this.scene.background = new THREE.Color(0x06080c);
    this.scene.fog = new THREE.FogExp2(0x06080c, 0.0044);
    this.scene.environment = buildStudioEnv(this.renderer);

    this.camera = new THREE.PerspectiveCamera(44, 16 / 9, 0.4, 420);
    this.camera.position.copy(this.camPos);

    this.scene.add(new THREE.HemisphereLight(0x93c5fd, 0x0b0f17, 0.74));
    const key = new THREE.DirectionalLight(0xf8fafc, 1.6);
    key.position.set(16, 26, -14);
    this.scene.add(key);
    const rim = new THREE.DirectionalLight(0x38bdf8, 0.68);
    rim.position.set(-18, 12, 24);
    this.scene.add(rim);

    // Subtle dark studio ground plane
    const ground = new THREE.Mesh(
      new THREE.PlaneGeometry(540, 540),
      new THREE.MeshStandardMaterial({ color: 0x080a0f, roughness: 0.96, metalness: 0.05 })
    );
    ground.rotation.x = -Math.PI / 2;
    ground.position.set(0, -0.02, 120);
    this.scene.add(ground);

    // 3-lane Autobahn slab
    this.asphaltTex = createAsphaltTexture();
    const road = new THREE.Mesh(
      new THREE.PlaneGeometry(12.2, 360),
      new THREE.MeshStandardMaterial({
        map: this.asphaltTex,
        roughness: 0.66,
        metalness: 0.14,
        envMapIntensity: 0.68,
      })
    );
    road.rotation.x = -Math.PI / 2;
    road.position.set(0, 0, 120);
    this.scene.add(road);

    // Galvanized steel W-beam guardrails + scrolling I-posts + Autobahn Leitpfosten
    const railMat = new THREE.MeshStandardMaterial({ color: 0x64748b, roughness: 0.34, metalness: 0.86 });
    const postMat = new THREE.MeshStandardMaterial({ color: 0x2b313c, roughness: 0.55, metalness: 0.7 });
    const refMat = new THREE.MeshBasicMaterial({ color: 0xe4e4e7 });
    for (const side of [-1, 1]) {
      const beam = new THREE.Mesh(new THREE.BoxGeometry(0.12, 0.34, 360), railMat);
      beam.position.set(side * 6.35, 0.62, 120);
      this.scene.add(beam);
    }

    this.postsGroup = new THREE.Group();
    this.postSpacing = 14;
    this.postCount = 26;
    const postGeo = new THREE.BoxGeometry(0.10, 0.78, 0.10);
    const delGeo = new THREE.BoxGeometry(0.11, 1.02, 0.06);
    const refGeo = new THREE.BoxGeometry(0.12, 0.18, 0.07);
    for (let i = 0; i < this.postCount; i++) {
      const z = -60 + i * this.postSpacing;
      for (const side of [-1, 1]) {
        const p = new THREE.Mesh(postGeo, postMat);
        p.position.set(side * 6.46, 0.39, z);
        this.postsGroup.add(p);
        if (i % 3 === 0) {
          const d = new THREE.Mesh(delGeo, postMat);
          d.position.set(side * 7.28, 0.51, z);
          const r = new THREE.Mesh(refGeo, refMat);
          r.position.set(side * 7.28, 0.82, z);
          this.postsGroup.add(d, r);
        }
      }
    }
    this.scene.add(this.postsGroup);

    // Subtle distance crossbars at 50m, 100m, 200m (using exact same corridor projection)
    const tickMat = new THREE.MeshBasicMaterial({ color: 0x52525b, transparent: true, opacity: 0.32 });
    for (const dm of [50, 100, 200]) {
      const bar = new THREE.Mesh(new THREE.BoxGeometry(11.4, 0.015, 0.12), tickMat);
      bar.position.set(0, 0.015, compressForwardZ(dm));
      this.scene.add(bar);
    }

    // Glowing ADAS Ego-Lane Guide Rails
    this.laneRailMat = new THREE.MeshBasicMaterial({ color: 0x38bdf8, transparent: true, opacity: 0.58 });
    for (const gx of [-1.88, 1.88]) {
      const strip = new THREE.Mesh(new THREE.BoxGeometry(0.06, 0.02, 130), this.laneRailMat);
      strip.position.set(gx, 0.02, 60);
      this.scene.add(strip);
    }

    // Dynamic 3D Stopping-Distance Threat Carpet
    this.carpetTexWarn = createCarpetTexture(false);
    this.carpetTexDanger = createCarpetTexture(true);
    this.carpetMat = new THREE.MeshBasicMaterial({
      map: this.carpetTexWarn,
      transparent: true,
      opacity: 0.92,
      depthWrite: false,
    });
    this.carpetMesh = new THREE.Mesh(new THREE.PlaneGeometry(3.1, 1.0), this.carpetMat);
    this.carpetMesh.rotation.x = -Math.PI / 2;
    this.carpetMesh.position.set(0, 0.03, 10);
    this.scene.add(this.carpetMesh);

    this.stopLineMat = new THREE.MeshBasicMaterial({ color: 0xf59e0b });
    this.stopLineMesh = new THREE.Mesh(new THREE.BoxGeometry(3.3, 0.03, 0.22), this.stopLineMat);
    this.stopLineMesh.position.set(0, 0.035, 50);
    this.scene.add(this.stopLineMesh);

    // Ego soft volumetric headlight beam cone (follows Ego during lane changes!)
    const beamC = document.createElement('canvas');
    beamC.width = 256; beamC.height = 256;
    const bCtx = beamC.getContext('2d');
    const bGrad = bCtx.createLinearGradient(0, 256, 0, 0);
    bGrad.addColorStop(0, 'rgba(186, 230, 253, 0.26)');
    bGrad.addColorStop(0.6, 'rgba(56, 189, 248, 0.06)');
    bGrad.addColorStop(1, 'rgba(56, 189, 248, 0)');
    bCtx.fillStyle = bGrad;
    bCtx.beginPath();
    bCtx.moveTo(86, 256); bCtx.lineTo(170, 256);
    bCtx.lineTo(256, 0); bCtx.lineTo(0, 0);
    bCtx.closePath(); bCtx.fill();
    this.beamMesh = new THREE.Mesh(
      new THREE.PlaneGeometry(5.8, 30),
      new THREE.MeshBasicMaterial({ map: new THREE.CanvasTexture(beamC), transparent: true, depthWrite: false })
    );
    this.beamMesh.rotation.x = -Math.PI / 2;
    this.beamMesh.position.set(0, 0.025, 17.5);
    this.scene.add(this.beamMesh);

    // Distant Sybil-flood horizon radar blips (shown when >12 distant stations flood table)
    this.sybilGroup = new THREE.Group();
    const blipMat = new THREE.MeshBasicMaterial({ color: 0xf59e0b, transparent: true, opacity: 0.72 });
    const blipGeo = new THREE.SphereGeometry(0.45, 8, 8);
    for (let i = 0; i < 18; i++) {
      const m = new THREE.Mesh(blipGeo, blipMat);
      const ang = ((i / 17) - 0.5) * 0.9;
      m.position.set(Math.sin(ang) * 42, 0.5, 118 + Math.cos(ang) * 14);
      this.sybilGroup.add(m);
    }
    this.sybilGroup.visible = false;
    this.scene.add(this.sybilGroup);

    // Pre-built sculpted vehicle pool (zero runtime geometry allocations!)
    const shadowTex = createShadowTex();

    this.egoCar = buildSportsSedan({ bodyColor: 0x1e2c42, accentColor: 0x38bdf8, brakeOn: false }, shadowTex);
    this.scene.add(this.egoCar.group);

    this.eeblCar = buildSportsSedan({ bodyColor: 0x451a22, accentColor: null, brakeOn: true }, shadowTex);
    this.eeblCar.group.visible = false;
    this.scene.add(this.eeblCar.group);
    this.eeblRf = buildRfRings(0xef4444);
    this.eeblRf.group.visible = false;
    this.scene.add(this.eeblRf.group);

    // Pool of 4 simultaneous multi-car Autobahn traffic sedans (distinct metallic OEM paints!)
    this.cruisePool = [];
    for (const col of [0x525b6a, 0x334155, 0x64748b, 0x3f495a]) {
      const car = buildSportsSedan({ bodyColor: col, accentColor: null, brakeOn: false }, shadowTex);
      car.group.visible = false;
      this.scene.add(car.group);
      const rf = buildRfRings(0x38bdf8);
      rf.group.visible = false;
      this.scene.add(rf.group);
      this.cruisePool.push({ car, rf });
    }

    // Pre-allocated 3-Ambulance convoy pool & 3-Roadworks staggered zone pool (ZERO runtime allocs!)
    this.ambulancePool = [];
    for (let i = 0; i < 3; i++) {
      const amb = buildAmbulance(shadowTex);
      amb.group.visible = false;
      this.scene.add(amb.group);
      const rf = buildRfRings(0x38bdf8);
      rf.group.visible = false;
      this.scene.add(rf.group);
      this.ambulancePool.push({ amb, rf });
    }

    this.roadworksPool = [];
    for (let i = 0; i < 3; i++) {
      const rw = buildRoadworksTruck(shadowTex);
      rw.group.visible = false;
      this.scene.add(rw.group);
      const rf = buildRfRings(0xf59e0b);
      rf.group.visible = false;
      this.scene.add(rf.group);
      this.roadworksPool.push({ rw, rf });
    }
  }

  _bindInteractions() {
    this.canvas.addEventListener('pointerdown', (e) => {
      this.dragging = true;
      this.lastPtr = { x: e.clientX, y: e.clientY };
      if (this.camMode !== 'orbit') this.setCameraMode('orbit');
    });
    window.addEventListener('pointerup', () => { this.dragging = false; });
    window.addEventListener('pointermove', (e) => {
      if (!this.dragging) return;
      const dx = e.clientX - this.lastPtr.x;
      const dy = e.clientY - this.lastPtr.y;
      this.lastPtr = { x: e.clientX, y: e.clientY };
      this.orbitYaw += dx * 0.007;
      this.orbitPitch = Math.max(0.10, Math.min(1.38, this.orbitPitch + dy * 0.006));
    });
    this.canvas.addEventListener('wheel', (e) => {
      e.preventDefault();
      if (this.camMode !== 'orbit') this.setCameraMode('orbit');
      this.orbitDist = Math.max(7.5, Math.min(68, this.orbitDist + e.deltaY * 0.015));
    }, { passive: false });
  }

  setCameraMode(mode) {
    this.camMode = mode;
    if (this.onCamModeChange) this.onCamModeChange(mode);
  }

  cycleCameraMode() {
    const order = ['chase', 'orbit', 'top'];
    this.setCameraMode(order[(order.indexOf(this.camMode) + 1) % order.length]);
  }

  _resize() {
    const rect = this.canvas.parentElement.getBoundingClientRect();
    if (rect.width < 10 || rect.height < 10) return;
    this.w = rect.width;
    this.h = rect.height;
    this.renderer.setSize(rect.width, rect.height, false);
    this.camera.aspect = rect.width / rect.height;
    this.camera.updateProjectionMatrix();
  }

  update(state, tracked, simFrame = null) {
    this.state = state;
    this.tracked = tracked || { stations: [], hazards: [] };
    this.simFrame = simFrame;
  }

  _updateRf(rfObj, x, z, tSec) {
    rfObj.group.visible = true;
    rfObj.group.position.set(x, 0, z);
    for (const r of rfObj.rings) {
      const p = (tSec * 0.85 + r.offset) % 1;
      const s = 2.6 + p * 12.5;
      r.mesh.scale.set(s, s, 1);
      r.mat.opacity = (1 - p) * 0.64;
    }
  }

  _renderCallouts(items) {
    if (!this.calloutLayer || !this.w || !this.h) return;
    // Reuse persistent GPU-composited DOM nodes (ZERO innerHTML thrashing at 60 FPS!)
    let used = 0;
    for (const item of items) {
      this.tmpProj.set(item.x, item.y, item.z).project(this.camera);
      if (this.tmpProj.z > 1 || this.tmpProj.z < -1) continue;
      const sx = (this.tmpProj.x * 0.5 + 0.5) * this.w;
      const sy = (-this.tmpProj.y * 0.5 + 0.5) * this.h;
      if (sx < 16 || sx > this.w - 16 || sy < 86 || sy > this.h - 28) continue;

      let el = this.calloutPool[used];
      if (!el) {
        el = document.createElement('div');
        el.innerHTML = '<span class="v3d-dot"></span><span class="v3d-txt"></span>';
        this.calloutLayer.appendChild(el);
        this.calloutPool.push(el);
      }
      const cls = `v3d-tag tag-${item.kind}`;
      if (el.className !== cls) el.className = cls;
      const txtEl = el.lastChild;
      if (txtEl.textContent !== item.label) txtEl.textContent = item.label;
      el.style.display = 'inline-flex';
      el.style.transform = `translate3d(${sx.toFixed(1)}px,${sy.toFixed(1)}px,0) translate(-50%,-100%)`;
      used++;
    }
    for (let i = used; i < this.calloutPool.length; i++) {
      if (this.calloutPool[i].style.display !== 'none') {
        this.calloutPool[i].style.display = 'none';
      }
    }
  }

  _smoothPeerPhysical(key, tx, tdz, relVelMps, dt) {
    let cur = this.peerLerp.get(key);
    if (!cur || Math.abs(tdz - cur.dz) > 65) {
      cur = { x: tx, dz: tdz };
      this.peerLerp.set(key, cur);
      return cur;
    }
    // Dead-reckon & interpolate strictly in PHYSICAL meters first, THEN compress to 3D Z!
    cur.dz += relVelMps * dt;
    cur.x += (tx - cur.x) * Math.min(1, dt * 10);
    cur.dz += (tdz - cur.dz) * Math.min(1, dt * 7);
    return cur;
  }

  render(nowMs) {
    const dt = Math.min(0.05, (nowMs - this.lastTs) * 0.001);
    this.lastTs = nowMs;
    const tSec = nowMs * 0.001;

    const sf = this.simFrame;
    const egoValid = Boolean(this.state && this.state.ego_valid && this.state.ego_lon_1e7);
    const egoLat = egoValid ? this.state.ego_lat_1e7 : 481371540;
    const egoLon = egoValid ? this.state.ego_lon_1e7 : BASE_LON_1E7;
    // Use exact 60 Hz C++20 physics when live, falling back cleanly to QNX GPS in static replay!
    const targetEgoX = sf
      ? -sf.ego_east
      : (egoValid ? Math.max(-4.1, Math.min(4.1, -((egoLon - BASE_LON_1E7) * 1e-7 * 74300.0))) : 0);
    const targetSpeed = sf ? sf.ego_speed : (this.state ? (this.state.ego_speed_cmps || 0) * 0.01 : 0);
    const targetStop = this.state ? (this.state.ego_stopping_m || 0) : 0;

    this.smoothSpeedMps += (targetSpeed - this.smoothSpeedMps) * Math.min(1, dt * 14);
    this.smoothStopM += (targetStop - this.smoothStopM) * Math.min(1, dt * 10);
    this.prevEgoX = this.smoothEgoX;
    this.smoothEgoX += (targetEgoX - this.smoothEgoX) * Math.min(1, dt * 18);
    this.scrollM += this.smoothSpeedMps * dt;

    // Seamless highway & guardrail scroll synced to Ego velocity
    this.asphaltTex.offset.y = (this.scrollM / 14.16) % 1;
    this.postsGroup.position.z = -(this.scrollM % this.postSpacing);

    // Ego position, wheel spin, cinema-smooth analytical Quintic steering yaw & subtle roll!
    const isBrake = this.state && this.state.advisory === 'BRAKE_ADVISORY';
    const isDegraded = this.state && (this.state.health !== 'NOMINAL' || this.state.unverified_hold);
    const wheelDelta = (this.smoothSpeedMps * dt) / 0.35;
    for (const w of this.egoCar.wheels) w.rotation.x += wheelDelta;
    this.egoCar.group.position.x = this.smoothEgoX;
    const desiredYaw = sf ? sf.ego_yaw : 0.0;
    this.egoCar.group.rotation.y += (desiredYaw - this.egoCar.group.rotation.y) * Math.min(1, dt * 14);
    this.egoCar.group.rotation.z += ((desiredYaw * 0.18) - this.egoCar.group.rotation.z) * Math.min(1, dt * 14);
    this.egoCar.tailMat.color.setHex(isBrake ? 0xff2222 : 0xb91c1c);
    this.egoCar.chmslMat.color.setHex(isBrake ? 0xff2a2a : 0x260909);
    this.egoCar.tailLight.intensity = isBrake ? 8.5 : 1.5;
    const targetPitch = isBrake ? 0.032 : 0.0;
    this.egoCar.group.rotation.x += (targetPitch - this.egoCar.group.rotation.x) * Math.min(1, dt * 10);
    this.beamMesh.position.x = this.smoothEgoX;

    // ADAS corridor rails tint by QNX safety authority state
    this.laneRailMat.color.setHex(isBrake ? 0xef4444 : (isDegraded ? 0xf59e0b : 0x38bdf8));

    // Dynamic 3D Stopping-Distance Threat Carpet (tracks Ego laterally across lanes!)
    if (this.smoothStopM > 3.5) {
      const zStopVis = compressForwardZ(this.smoothStopM);
      const len = Math.max(4, zStopVis - 2.6);
      this.carpetMesh.visible = true;
      this.stopLineMesh.visible = true;
      this.carpetMesh.scale.set(1, len, 1);
      this.carpetMesh.position.set(this.smoothEgoX, 0.03, 2.6 + len * 0.5);
      const activeTex = isBrake ? this.carpetTexDanger : this.carpetTexWarn;
      if (this.carpetMat.map !== activeTex) {
        this.carpetMat.map = activeTex;
        this.carpetMat.needsUpdate = true;
      }
      activeTex.offset.y = -((tSec * (isBrake ? 2.4 : 1.1)) % 1);
      activeTex.repeat.set(1, Math.max(2, len / 10));
      this.stopLineMesh.position.set(this.smoothEgoX, 0.035, 2.6 + len);
      this.stopLineMat.color.setHex(isBrake ? 0xef4444 : 0xf59e0b);
    } else {
      this.carpetMesh.visible = false;
      this.stopLineMesh.visible = false;
    }

    // Distant Sybil flood perimeter radar dots when table absorbs high-volume peers
    this.sybilGroup.visible = Boolean(this.state && this.state.stations_count >= 10);

    // Reset peer visibility each frame
    this.eeblCar.group.visible = false; this.eeblRf.group.visible = false;
    for (const slot of this.cruisePool) {
      slot.car.group.visible = false;
      slot.rf.group.visible = false;
    }
    for (const slot of this.ambulancePool) {
      slot.amb.group.visible = false;
      slot.rf.group.visible = false;
    }
    for (const slot of this.roadworksPool) {
      slot.rw.group.visible = false;
      slot.rf.group.visible = false;
    }

    const callouts = [];
    const seenKeys = new Set();
    const step5 = Math.floor(tSec * 5);
    const updateArrowNow = step5 !== this.lastArrowStep;
    if (updateArrowNow) this.lastArrowStep = step5;

    // Render from exact 60 Hz C++20 IDM sim_frame when live (butter-smooth 60 FPS, multi-convoy & multi-roadworks!),
    // or fall back seamlessly to QNX tracked stations/hazards in offline recorded replay!
    if (sf && Array.isArray(sf.cars)) {
      let cruiseIdx = 0;
      let ambIdx = 0;
      let rwIdx = 0;
      for (const c of sf.cars) {
        const wx = -c.x; // east + -> viewer right (-X); west - -> viewer left (+X)
        const dz = c.z;
        const zVis = dz >= 0 ? compressForwardZ(dz) : compressRearZ(Math.abs(dz));
        const distM = Math.hypot(c.x - sf.ego_east, dz);
        if (c.role === 3) {
          this.eeblCar.group.visible = true;
          this.eeblCar.group.position.set(wx, 0, zVis);
          const hazBlink = Math.floor(tSec * 4.5) % 2 === 0;
          this.eeblCar.hazardMat.color.setHex(hazBlink ? 0xf59e0b : 0x3b2406);
          this._updateRf(this.eeblRf, wx, zVis, tSec);
          callouts.push({ x: wx, y: 1.9, z: zVis, kind: 'danger', label: `EEBL #${c.id} · ${distM.toFixed(1)} m` });
        } else if (c.role === 2 && rwIdx < this.roadworksPool.length) {
          const slot = this.roadworksPool[rwIdx++];
          slot.rw.group.visible = true;
          slot.rw.group.position.set(wx, 0, zVis);
          if (updateArrowNow) drawArrowBoard(slot.rw.arrowBoard, tSec + rwIdx * 0.25);
          const blink = Math.floor(tSec * 6 + rwIdx) % 2 === 0;
          slot.rw.beaconMat.color.setHex(blink ? 0xfde047 : 0x78350f);
          slot.rw.amberLight.intensity = blink ? 18 : 6;
          this._updateRf(slot.rf, wx, zVis, tSec + rwIdx * 0.3);
          callouts.push({ x: wx, y: 3.7, z: zVis, kind: 'warn', label: `ROADWORKS #${c.id} · ${distM.toFixed(1)} m` });
        } else if (c.role === 1 && ambIdx < this.ambulancePool.length) {
          const slot = this.ambulancePool[ambIdx++];
          slot.amb.group.visible = true;
          slot.amb.group.position.set(wx, 0, zVis);
          const ambWheel = (c.spd * dt) / 0.40;
          for (const w of slot.amb.wheels) w.rotation.x += ambWheel;
          const phase = Math.floor(tSec * 9 + ambIdx) % 2 === 0;
          slot.amb.blueMat.color.setHex(phase ? 0x38bdf8 : 0x0c2d48);
          slot.amb.redMat.color.setHex(!phase ? 0xff2244 : 0x3f0a14);
          slot.amb.strobeLight.color.setHex(phase ? 0x38bdf8 : 0xff2244);
          slot.amb.strobeLight.intensity = 24;
          this._updateRf(slot.rf, wx, zVis, tSec + ambIdx * 0.2);
          callouts.push({ x: wx, y: 2.95, z: zVis, kind: 'info', label: `AMBULANCE #${c.id} · ${distM.toFixed(1)} m · ${Math.round(c.spd * 3.6)} km/h` });
        } else if (c.role === 0 && cruiseIdx < this.cruisePool.length && dz > -52 && dz < 260) {
          const slot = this.cruisePool[cruiseIdx++];
          slot.car.group.visible = true;
          slot.car.group.position.set(wx, 0, zVis);
          const cw = (c.spd * dt) / 0.35;
          for (const w of slot.car.wheels) w.rotation.x += cw;
          this._updateRf(slot.rf, wx, zVis, tSec + cruiseIdx * 0.35);
          callouts.push({ x: wx, y: 1.9, z: zVis, kind: 'ok', label: `CAM #${c.id} · ${distM.toFixed(1)} m` });
        }
      }
    } else {
      // Static replay fallback from QNX tracked tables
      let rwIdx = 0;
      for (const h of (this.tracked.hazards || [])) {
        const dz = (h.lat_1e7 - egoLat) * 1e-7 * 111195.0;
        const worldX = -((h.lon_1e7 - BASE_LON_1E7) * 1e-7 * 74300.0);
        if (dz < -55 || dz > 400) continue;
        const key = `H_${h.origin_id}_${h.cause}`;
        seenKeys.add(key);
        const relVel = (h.cause === 3 ? -this.smoothSpeedMps : (2.0 - this.smoothSpeedMps));
        const phys = this._smoothPeerPhysical(key, worldX, dz, relVel, dt);
        const zVis = phys.dz >= 0 ? compressForwardZ(phys.dz) : compressRearZ(Math.abs(phys.dz));
        if (h.cause === 3 && rwIdx < this.roadworksPool.length) {
          const slot = this.roadworksPool[rwIdx++];
          slot.rw.group.visible = true;
          slot.rw.group.position.set(phys.x, 0, zVis);
          if (updateArrowNow) drawArrowBoard(slot.rw.arrowBoard, tSec);
          this._updateRf(slot.rf, phys.x, zVis, tSec + 0.3);
          callouts.push({ x: phys.x, y: 3.7, z: zVis, kind: 'warn', label: `ROADWORKS #${h.origin_id} · ${h.dist_m.toFixed(1)} m` });
        } else if (h.cause !== 3) {
          this.eeblCar.group.visible = true;
          this.eeblCar.group.position.set(phys.x, 0, zVis);
          this._updateRf(this.eeblRf, phys.x, zVis, tSec);
          callouts.push({ x: phys.x, y: 1.9, z: zVis, kind: 'danger', label: `EEBL #${h.origin_id} · ${h.dist_m.toFixed(1)} m` });
        }
      }
      let cruiseIdx = 0;
      let ambIdx = 0;
      for (const s of (this.tracked.stations || [])) {
        if (s.id === 42007 && this.eeblCar.group.visible) continue;
        const dz = (s.lat_1e7 - egoLat) * 1e-7 * 111195.0;
        const worldX = -((s.lon_1e7 - BASE_LON_1E7) * 1e-7 * 74300.0);
        if (dz < -160 || dz > 360) continue;
        if (s.role === 1 && ambIdx < this.ambulancePool.length) {
          const slot = this.ambulancePool[ambIdx++];
          const zVis = dz >= 0 ? compressForwardZ(dz) : compressRearZ(Math.abs(dz));
          slot.amb.group.visible = true;
          slot.amb.group.position.set(worldX, 0, zVis);
          this._updateRf(slot.rf, worldX, zVis, tSec + 0.15);
          callouts.push({ x: worldX, y: 2.95, z: zVis, kind: 'info', label: `AMBULANCE #${s.id} · ${s.dist_m.toFixed(1)} m` });
        } else if (s.role !== 1 && cruiseIdx < this.cruisePool.length && dz > -52 && dz < 260) {
          const slot = this.cruisePool[cruiseIdx++];
          const zVis = dz >= 0 ? compressForwardZ(dz) : compressRearZ(Math.abs(dz));
          slot.car.group.visible = true;
          slot.car.group.position.set(worldX, 0, zVis);
          this._updateRf(slot.rf, worldX, zVis, tSec + cruiseIdx * 0.35);
          callouts.push({ x: worldX, y: 1.9, z: zVis, kind: 'ok', label: `CAM #${s.id} · ${s.dist_m.toFixed(1)} m` });
        }
      }
    }

    for (const k of this.peerLerp.keys()) {
      if (!seenKeys.has(k)) this.peerLerp.delete(k);
    }

    // ROCK-SOLID OEM Highway Chase Camera — NEVER jumps or yanks view on Ambulance!
    let desiredPos, desiredTarget;
    if (this.camMode === 'top') {
      desiredPos = new THREE.Vector3(0, 114, 24);
      desiredTarget = new THREE.Vector3(0, 0, 32);
    } else if (this.camMode === 'orbit') {
      const r = this.orbitDist;
      const cx = Math.sin(this.orbitYaw) * Math.cos(this.orbitPitch) * r;
      const cy = Math.max(1.2, Math.sin(this.orbitPitch) * r);
      const cz = -Math.cos(this.orbitYaw) * Math.cos(this.orbitPitch) * r;
      desiredPos = new THREE.Vector3(cx + this.smoothEgoX * 0.5, cy, cz + 4);
      desiredTarget = new THREE.Vector3(this.smoothEgoX * 0.5, 1.0, 4);
    } else {
      desiredPos = new THREE.Vector3(this.smoothEgoX * 0.35, 6.2, -16.8);
      desiredTarget = new THREE.Vector3(this.smoothEgoX * 0.25, 1.1, 22.0);
    }

    const lerpK = Math.min(1, dt * 5.2);
    this.camPos.lerp(desiredPos, lerpK);
    this.camTarget.lerp(desiredTarget, lerpK);
    this.camera.position.copy(this.camPos);
    this.camera.lookAt(this.camTarget);

    this.renderer.render(this.scene, this.camera);
    this._renderCallouts(callouts);
  }
}
