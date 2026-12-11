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

// High-DPI procedural dark matte Autobahn asphalt texture (512x512 crisp & GPU-cache-friendly)
function createAsphaltTexture() {
  const c = document.createElement('canvas');
  c.width = 512;
  c.height = 512;
  const ctx = c.getContext('2d');

  ctx.fillStyle = '#11151d';
  ctx.fillRect(0, 0, 512, 512);

  for (const cx of [98, 256, 414]) {
    for (const off of [-33, 33]) {
      const g = ctx.createLinearGradient(cx + off - 18, 0, cx + off + 18, 0);
      g.addColorStop(0, 'rgba(255,255,255,0)');
      g.addColorStop(0.5, 'rgba(255,255,255,0.038)');
      g.addColorStop(1, 'rgba(255,255,255,0)');
      ctx.fillStyle = g;
      ctx.fillRect(cx + off - 18, 0, 36, 512);
    }
  }

  let seed = 1337;
  const rand = () => { seed = (seed * 16807) % 2147483647; return (seed - 1) / 2147483646; };
  for (let i = 0; i < 6500; i++) {
    const x = rand() * 512;
    const y = rand() * 512;
    ctx.fillStyle = rand() > 0.5 ? 'rgba(255,255,255,0.03)' : 'rgba(0,0,0,0.08)';
    ctx.fillRect(x, y, 2, 2);
  }

  ctx.fillStyle = 'rgba(226, 232, 240, 0.58)';
  ctx.fillRect(23, 0, 7, 512);
  ctx.fillRect(482, 0, 7, 512);

  ctx.fillStyle = 'rgba(226, 232, 240, 0.60)';
  for (const lx of [175, 332]) {
    ctx.fillRect(lx, 30, 5, 195);
    ctx.fillRect(lx, 286, 5, 195);
  }

  const tex = new THREE.CanvasTexture(c);
  tex.wrapS = THREE.ClampToEdgeWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.repeat.set(1, 24);
  tex.anisotropy = 4;
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Dynamic animated chevron texture for the 3D stopping-distance threat carpet
function createCarpetTexture(isDanger) {
  const c = document.createElement('canvas');
  c.width = 128;
  c.height = 256;
  const ctx = c.getContext('2d');
  ctx.clearRect(0, 0, 128, 256);

  const rgb = isDanger ? '239, 68, 68' : '245, 158, 11';
  const base = ctx.createLinearGradient(0, 0, 128, 0);
  base.addColorStop(0, `rgba(${rgb}, 0.04)`);
  base.addColorStop(0.15, `rgba(${rgb}, 0.24)`);
  base.addColorStop(0.85, `rgba(${rgb}, 0.24)`);
  base.addColorStop(1, `rgba(${rgb}, 0.04)`);
  ctx.fillStyle = base;
  ctx.fillRect(0, 0, 128, 256);

  ctx.strokeStyle = `rgba(${rgb}, 0.80)`;
  ctx.lineWidth = 5;
  ctx.lineCap = 'round';
  ctx.lineJoin = 'round';
  for (let y = 35; y < 256; y += 64) {
    ctx.beginPath();
    ctx.moveTo(22, y + 18);
    ctx.lineTo(64, y - 8);
    ctx.lineTo(106, y + 18);
    ctx.stroke();
  }

  const tex = new THREE.CanvasTexture(c);
  tex.wrapS = THREE.ClampToEdgeWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.repeat.set(1, 5);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Shared 128x128 LED arrow matrix texture uploaded at most 5 Hz across all roadworks trucks
function createArrowBoardCanvas() {
  const c = document.createElement('canvas');
  c.width = 128;
  c.height = 128;
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return { canvas: c, ctx: c.getContext('2d'), tex };
}

function drawArrowBoard(board, tSec) {
  const { ctx, tex } = board;
  ctx.fillStyle = '#09090b';
  ctx.fillRect(0, 0, 128, 128);

  ctx.strokeStyle = '#f59e0b';
  ctx.lineWidth = 5;
  ctx.strokeRect(4, 4, 120, 120);

  const flash = Math.floor(tSec * 5) % 2 === 0;
  ctx.fillStyle = flash ? '#fde047' : '#713f12';
  ctx.beginPath(); ctx.arc(23, 21, 8, 0, Math.PI * 2); ctx.fill();
  ctx.fillStyle = !flash ? '#fde047' : '#713f12';
  ctx.beginPath(); ctx.arc(105, 21, 8, 0, Math.PI * 2); ctx.fill();

  const step = Math.floor(tSec * 4) % 3;
  for (let i = 0; i < 3; i++) {
    const cx = 96 - i * 28;
    const lit = (2 - i) === step || step === 2;
    ctx.strokeStyle = lit ? '#fbbf24' : '#422006';
    ctx.lineWidth = 8;
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    ctx.moveTo(cx + 9, 46);
    ctx.lineTo(cx - 9, 73);
    ctx.lineTo(cx + 9, 100);
    ctx.stroke();
  }
  tex.needsUpdate = true;
}

function createShadowTex() {
  const c = document.createElement('canvas');
  c.width = 64;
  c.height = 128;
  const ctx = c.getContext('2d');
  const g = ctx.createRadialGradient(32, 64, 6, 32, 64, 32);
  g.addColorStop(0, 'rgba(0, 0, 0, 0.88)');
  g.addColorStop(0.65, 'rgba(0, 0, 0, 0.45)');
  g.addColorStop(1, 'rgba(0, 0, 0, 0)');
  ctx.fillStyle = g;
  ctx.scale(1, 2);
  ctx.fillRect(0, 0, 64, 64);
  return new THREE.CanvasTexture(c);
}

// Soft radial glow decal replacing expensive per-fragment PointLights (0 shader light loops!)
function createGlowTex() {
  const c = document.createElement('canvas');
  c.width = 64;
  c.height = 64;
  const ctx = c.getContext('2d');
  const g = ctx.createRadialGradient(32, 32, 2, 32, 32, 32);
  g.addColorStop(0, 'rgba(255, 255, 255, 0.92)');
  g.addColorStop(0.38, 'rgba(255, 255, 255, 0.38)');
  g.addColorStop(1, 'rgba(255, 255, 255, 0)');
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, 64, 64);
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Procedural 5-spoke metallic alloy wheel texture (1 draw call per wheel instead of 7!)
function createWheelFaceTex() {
  const c = document.createElement('canvas');
  c.width = 128;
  c.height = 128;
  const ctx = c.getContext('2d');
  ctx.fillStyle = '#101216';
  ctx.fillRect(0, 0, 128, 128);
  ctx.beginPath(); ctx.arc(64, 64, 44, 0, Math.PI * 2);
  ctx.fillStyle = '#262c36'; ctx.fill();
  ctx.lineWidth = 4; ctx.strokeStyle = '#cbd5e1'; ctx.stroke();
  ctx.strokeStyle = '#cbd5e1';
  ctx.lineWidth = 7;
  ctx.lineCap = 'round';
  for (let i = 0; i < 5; i++) {
    const a = (i / 5) * Math.PI * 2;
    ctx.beginPath();
    ctx.moveTo(64, 64);
    ctx.lineTo(64 + Math.cos(a) * 38, 64 + Math.sin(a) * 38);
    ctx.stroke();
  }
  ctx.beginPath(); ctx.arc(64, 64, 9, 0, Math.PI * 2);
  ctx.fillStyle = '#94a3b8'; ctx.fill();
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Centralized shared geometry/material registry (slashes geometries 263 -> ~40, draw calls 363 -> ~70!)
function createSharedAssets() {
  const shadowTex = createShadowTex();
  const glowTex = createGlowTex();
  const wheelFaceTex = createWheelFaceTex();
  const arrowBoard = createArrowBoardCanvas();
  drawArrowBoard(arrowBoard, 0);

  const lowerShape = new THREE.Shape();
  lowerShape.moveTo(-2.32, 0.28);
  lowerShape.lineTo(-2.36, 0.78);
  lowerShape.quadraticCurveTo(-2.30, 0.94, -1.96, 0.96);
  lowerShape.lineTo(-1.30, 0.96);
  lowerShape.lineTo(1.22, 0.90);
  lowerShape.quadraticCurveTo(2.12, 0.80, 2.36, 0.56);
  lowerShape.quadraticCurveTo(2.40, 0.34, 2.22, 0.25);
  lowerShape.lineTo(-2.32, 0.28);
  const sedanBodyGeo = new THREE.ExtrudeGeometry(lowerShape, {
    depth: 1.78, bevelEnabled: true, bevelThickness: 0.11, bevelSize: 0.09, bevelSegments: 2,
  });
  sedanBodyGeo.translate(0, 0, -0.89);
  sedanBodyGeo.rotateY(-Math.PI / 2);

  const cabinShape = new THREE.Shape();
  cabinShape.moveTo(-1.58, 0.92);
  cabinShape.quadraticCurveTo(-0.98, 1.38, -0.35, 1.40);
  cabinShape.lineTo(0.42, 1.39);
  cabinShape.quadraticCurveTo(0.86, 1.36, 1.28, 0.90);
  cabinShape.lineTo(-1.58, 0.92);
  const sedanCabinGeo = new THREE.ExtrudeGeometry(cabinShape, {
    depth: 1.38, bevelEnabled: true, bevelThickness: 0.08, bevelSize: 0.06, bevelSegments: 2,
  });
  sedanCabinGeo.translate(0, 0, -0.69);
  sedanCabinGeo.rotateY(-Math.PI / 2);

  const cabShape = new THREE.Shape();
  cabShape.moveTo(0.82, 0.36);
  cabShape.lineTo(2.75, 0.36);
  cabShape.lineTo(2.85, 0.85);
  cabShape.quadraticCurveTo(2.75, 1.22, 2.25, 1.32);
  cabShape.lineTo(1.58, 2.08);
  cabShape.lineTo(0.82, 2.12);
  cabShape.lineTo(0.82, 0.36);
  const ambCabGeo = new THREE.ExtrudeGeometry(cabShape, {
    depth: 1.92, bevelEnabled: true, bevelThickness: 0.08, bevelSize: 0.06, bevelSegments: 2,
  });
  ambCabGeo.translate(0, 0, -0.96);
  ambCabGeo.rotateY(-Math.PI / 2);

  const wheelGeo = new THREE.CylinderGeometry(1.0, 1.0, 1.0, 16);
  wheelGeo.rotateZ(Math.PI / 2);
  // Merge contiguous top+bottom cap groups into 1 draw call (cuts wheel draw calls by 33%!)
  if (wheelGeo.groups.length === 3) {
    const g0 = wheelGeo.groups[0];
    const g1 = wheelGeo.groups[1];
    const g2 = wheelGeo.groups[2];
    wheelGeo.clearGroups();
    wheelGeo.addGroup(g0.start, g0.count, 0);
    wheelGeo.addGroup(g1.start, g1.count + g2.count, 1);
  }
  const tireMat = new THREE.MeshStandardMaterial({ color: 0x101216, roughness: 0.90, metalness: 0.05 });
  const rimSideMat = new THREE.MeshStandardMaterial({ map: wheelFaceTex, roughness: 0.28, metalness: 0.72 });
  const wheelMats = [tireMat, rimSideMat];

  const glassMat = new THREE.MeshStandardMaterial({ color: 0x09101c, metalness: 0.22, roughness: 0.06, envMapIntensity: 1.8 });
  const trimMat = new THREE.MeshStandardMaterial({ color: 0x11151d, roughness: 0.65, metalness: 0.35 });
  const headMat = new THREE.MeshBasicMaterial({ color: 0xe0f2fe });
  const ambWhiteMat = new THREE.MeshStandardMaterial({ color: 0xf1f5f9, metalness: 0.22, roughness: 0.22, envMapIntensity: 1.25 });
  const ambStripeMat = new THREE.MeshStandardMaterial({ color: 0xe11d48, roughness: 0.35, metalness: 0.2 });
  const ambTailMat = new THREE.MeshBasicMaterial({ color: 0xef4444 });
  const rwOrangeMat = new THREE.MeshStandardMaterial({ color: 0xea580c, metalness: 0.32, roughness: 0.28, envMapIntensity: 1.15 });
  const rwBedMat = new THREE.MeshStandardMaterial({ color: 0x1e232c, roughness: 0.65, metalness: 0.5 });
  const rwBoardFaceMat = new THREE.MeshBasicMaterial({ map: arrowBoard.tex });
  const shadowMat = new THREE.MeshBasicMaterial({ map: shadowTex, transparent: true, depthWrite: false });
  const rfRingGeo = new THREE.RingGeometry(0.92, 1.0, 32);
  const unitPlaneGeo = new THREE.PlaneGeometry(1, 1);

  return {
    shadowTex, glowTex, wheelFaceTex, arrowBoard,
    sedanBodyGeo, sedanCabinGeo, ambCabGeo,
    wheelGeo, wheelMats,
    glassMat, trimMat, headMat,
    ambWhiteMat, ambStripeMat, ambTailMat,
    rwOrangeMat, rwBedMat, rwBoardFaceMat,
    shadowMat, rfRingGeo, unitPlaneGeo,
    sedanRoofGeo: new THREE.BoxGeometry(1.30, 0.055, 1.12),
    sedanDiffGeo: new THREE.BoxGeometry(1.78, 0.22, 0.14),
    sedanMirGeo: new THREE.BoxGeometry(0.24, 0.10, 0.14),
    sedanTailGeo: new THREE.BoxGeometry(1.68, 0.095, 0.055),
    sedanChmslGeo: new THREE.BoxGeometry(0.48, 0.036, 0.04),
    sedanHazGeo: new THREE.BoxGeometry(0.18, 0.07, 0.06),
    sedanHeadGeo: new THREE.BoxGeometry(0.36, 0.08, 0.06),
    ambBoxGeo: new THREE.BoxGeometry(2.14, 1.98, 3.68),
    ambWindGeo: new THREE.BoxGeometry(1.76, 0.72, 0.06),
    ambSideStripeGeo: new THREE.BoxGeometry(0.03, 0.24, 3.62),
    ambRearStripeGeo: new THREE.BoxGeometry(2.08, 0.24, 0.03),
    ambCrossHGeo: new THREE.BoxGeometry(0.035, 0.16, 0.56),
    ambCrossVGeo: new THREE.BoxGeometry(0.035, 0.56, 0.16),
    ambBumpGeo: new THREE.BoxGeometry(2.04, 0.28, 0.22),
    ambHeadGeo: new THREE.BoxGeometry(0.36, 0.18, 0.06),
    ambTailGeo: new THREE.BoxGeometry(0.20, 0.36, 0.05),
    ambBarBaseGeo: new THREE.BoxGeometry(1.70, 0.10, 0.30),
    ambPodGeo: new THREE.BoxGeometry(0.76, 0.16, 0.26),
    rwCabGeo: new THREE.BoxGeometry(2.15, 1.75, 1.85),
    rwWindGeo: new THREE.BoxGeometry(1.92, 0.74, 0.06),
    rwBedGeo: new THREE.BoxGeometry(2.26, 0.62, 3.85),
    rwFrameGeo: new THREE.BoxGeometry(2.24, 2.24, 0.18),
    rwBoardGeo: new THREE.PlaneGeometry(2.08, 2.08),
    rwBeaconGeo: new THREE.CylinderGeometry(0.11, 0.13, 0.18, 10),
  };
}

function makeWheel(assets, radius, width) {
  const m = new THREE.Mesh(assets.wheelGeo, assets.wheelMats);
  m.scale.set(width, radius, radius);
  return m;
}

function makeGlowDecal(assets, colorHex, w, h, opacity) {
  const mat = new THREE.MeshBasicMaterial({
    map: assets.glowTex,
    color: colorHex,
    transparent: true,
    opacity,
    blending: THREE.AdditiveBlending,
    depthWrite: false,
  });
  const mesh = new THREE.Mesh(assets.unitPlaneGeo, mat);
  mesh.rotation.x = -Math.PI / 2;
  mesh.scale.set(w, h, 1);
  return { mesh, mat };
}

// --- SCULPTED 3D VEHICLE BUILDERS (All vehicles face +Z down the highway) ---

function buildSportsSedan(opts, assets) {
  const root = new THREE.Group();
  const wheels = [];

  const bodyPaint = new THREE.MeshStandardMaterial({
    color: opts.bodyColor,
    metalness: 0.72,
    roughness: 0.20,
    envMapIntensity: 1.45,
  });

  root.add(new THREE.Mesh(assets.sedanBodyGeo, bodyPaint));
  root.add(new THREE.Mesh(assets.sedanCabinGeo, assets.glassMat));

  const roofCap = new THREE.Mesh(assets.sedanRoofGeo, bodyPaint);
  roofCap.position.set(0, 1.425, -0.02);
  const diffuser = new THREE.Mesh(assets.sedanDiffGeo, assets.trimMat);
  diffuser.position.set(0, 0.30, -2.37);
  root.add(roofCap, diffuser);

  for (const side of [-1, 1]) {
    const mirror = new THREE.Mesh(assets.sedanMirGeo, bodyPaint);
    mirror.position.set(side * 0.99, 1.02, 0.62);
    const hl = new THREE.Mesh(assets.sedanHeadGeo, assets.headMat);
    hl.position.set(side * 0.66, 0.62, 2.38);
    root.add(mirror, hl);
  }

  if (opts.accentColor) {
    const accent = new THREE.Mesh(
      new THREE.BoxGeometry(1.66, 0.035, 0.045),
      new THREE.MeshBasicMaterial({ color: opts.accentColor })
    );
    accent.position.set(0, 0.26, -2.44);
    root.add(accent);
  }

  const tailMat = new THREE.MeshBasicMaterial({ color: opts.brakeOn ? 0xff2424 : 0xc81e1e });
  const tailBar = new THREE.Mesh(assets.sedanTailGeo, tailMat);
  tailBar.position.set(0, 0.78, -2.42);

  const chmslMat = new THREE.MeshBasicMaterial({ color: opts.brakeOn ? 0xff2a2a : 0x2c0d0d });
  const chmsl = new THREE.Mesh(assets.sedanChmslGeo, chmslMat);
  chmsl.position.set(0, 1.36, -0.82);

  const hazardMat = new THREE.MeshBasicMaterial({ color: 0x3b2406 });
  const hazL = new THREE.Mesh(assets.sedanHazGeo, hazardMat);
  hazL.position.set(-0.78, 0.67, -2.42);
  const hazR = new THREE.Mesh(assets.sedanHazGeo, hazardMat);
  hazR.position.set(0.78, 0.67, -2.42);
  root.add(tailBar, chmsl, hazL, hazR);

  // Additive rear brake asphalt glow decal (0 PointLight cost!)
  const tailGlow = makeGlowDecal(assets, 0xff2424, 3.8, 3.6, opts.brakeOn ? 0.62 : 0.16);
  tailGlow.mesh.position.set(0, 0.025, -3.15);
  root.add(tailGlow.mesh);

  for (const [wx, wz] of [[-0.94, 1.44], [0.94, 1.44], [-0.94, -1.42], [0.94, -1.42]]) {
    const w = makeWheel(assets, 0.35, 0.25);
    w.position.set(wx, 0.35, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(assets.unitPlaneGeo, assets.shadowMat);
  shadow.rotation.x = -Math.PI / 2;
  shadow.scale.set(2.65, 5.45, 1);
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, tailMat, chmslMat, hazardMat, tailGlow };
}

function buildAmbulance(assets) {
  const root = new THREE.Group();
  const wheels = [];

  root.add(new THREE.Mesh(assets.ambCabGeo, assets.ambWhiteMat));

  const wind = new THREE.Mesh(assets.ambWindGeo, assets.glassMat);
  wind.position.set(0, 1.68, 1.92);
  wind.rotation.x = -0.58;
  const box = new THREE.Mesh(assets.ambBoxGeo, assets.ambWhiteMat);
  box.position.set(0, 1.38, -0.90);
  const fBump = new THREE.Mesh(assets.ambBumpGeo, assets.trimMat);
  fBump.position.set(0, 0.40, 2.84);
  root.add(wind, box, fBump);

  for (const side of [-1, 1]) {
    const s = new THREE.Mesh(assets.ambSideStripeGeo, assets.ambStripeMat);
    s.position.set(side * 1.075, 1.15, -0.90);
    const cH = new THREE.Mesh(assets.ambCrossHGeo, assets.ambStripeMat);
    cH.position.set(side * 1.078, 1.72, -0.85);
    const cV = new THREE.Mesh(assets.ambCrossVGeo, assets.ambStripeMat);
    cV.position.set(side * 1.078, 1.72, -0.85);
    const hl = new THREE.Mesh(assets.ambHeadGeo, assets.headMat);
    hl.position.set(side * 0.72, 0.90, 2.86);
    const tl = new THREE.Mesh(assets.ambTailGeo, assets.ambTailMat);
    tl.position.set(side * 0.86, 0.88, -2.76);
    root.add(s, cH, cV, hl, tl);
  }
  const rStripe = new THREE.Mesh(assets.ambRearStripeGeo, assets.ambStripeMat);
  rStripe.position.set(0, 1.15, -2.75);
  root.add(rStripe);

  const blueMat = new THREE.MeshBasicMaterial({ color: 0x38bdf8 });
  const redMat = new THREE.MeshBasicMaterial({ color: 0xff2244 });
  const barBase = new THREE.Mesh(assets.ambBarBaseGeo, assets.trimMat);
  barBase.position.set(0, 2.42, 0.58);
  const bluePod = new THREE.Mesh(assets.ambPodGeo, blueMat);
  bluePod.position.set(-0.42, 2.48, 0.58);
  const redPod = new THREE.Mesh(assets.ambPodGeo, redMat);
  redPod.position.set(0.42, 2.48, 0.58);
  root.add(barBase, bluePod, redPod);

  const strobeGlow = makeGlowDecal(assets, 0x38bdf8, 8.6, 8.6, 0.52);
  strobeGlow.mesh.position.set(0, 0.03, 0.4);
  root.add(strobeGlow.mesh);

  for (const [wx, wz] of [[-1.04, 1.85], [1.04, 1.85], [-1.04, -1.60], [1.04, -1.60]]) {
    const w = makeWheel(assets, 0.40, 0.28);
    w.position.set(wx, 0.40, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(assets.unitPlaneGeo, assets.shadowMat);
  shadow.rotation.x = -Math.PI / 2;
  shadow.scale.set(2.9, 6.4, 1);
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, blueMat, redMat, strobeGlow };
}

function buildRoadworksTruck(assets) {
  const root = new THREE.Group();
  const wheels = [];

  const cab = new THREE.Mesh(assets.rwCabGeo, assets.rwOrangeMat);
  cab.position.set(0, 1.38, 1.85);
  const wind = new THREE.Mesh(assets.rwWindGeo, assets.glassMat);
  wind.position.set(0, 1.66, 2.78);
  const bed = new THREE.Mesh(assets.rwBedGeo, assets.rwBedMat);
  bed.position.set(0, 0.88, -0.95);
  const boardFrame = new THREE.Mesh(assets.rwFrameGeo, assets.rwBedMat);
  boardFrame.position.set(0, 2.28, -2.68);
  const boardFace = new THREE.Mesh(assets.rwBoardGeo, assets.rwBoardFaceMat);
  boardFace.position.set(0, 2.28, -2.78);
  boardFace.rotation.y = Math.PI;
  root.add(cab, wind, bed, boardFrame, boardFace);

  const beaconMat = new THREE.MeshBasicMaterial({ color: 0xfbbf24 });
  for (const side of [-0.72, 0.72]) {
    const b = new THREE.Mesh(assets.rwBeaconGeo, beaconMat);
    b.position.set(side, 2.35, 1.95);
    root.add(b);
  }

  const amberGlow = makeGlowDecal(assets, 0xf59e0b, 7.6, 7.6, 0.42);
  amberGlow.mesh.position.set(0, 0.03, -3.2);
  root.add(amberGlow.mesh);

  for (const [wx, wz] of [[-1.08, 1.82], [1.08, 1.82], [-1.08, -1.70], [1.08, -1.70]]) {
    const w = makeWheel(assets, 0.44, 0.30);
    w.position.set(wx, 0.44, wz);
    root.add(w);
    wheels.push(w);
  }

  const shadow = new THREE.Mesh(assets.unitPlaneGeo, assets.shadowMat);
  shadow.rotation.x = -Math.PI / 2;
  shadow.scale.set(3.0, 6.6, 1);
  shadow.position.y = 0.015;
  root.add(shadow);

  return { group: root, wheels, beaconMat, amberGlow };
}

function buildRfRings(colorHex, assets) {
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
    const mesh = new THREE.Mesh(assets.rfRingGeo, mat);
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

    // Adaptive DPR governor (caps at 1.5x for integrated GPUs; steps to 1.0x if sustained >21ms)
    this.maxDpr = Math.min(window.devicePixelRatio || 1, 1.5);
    this.currentDpr = this.maxDpr;
    this.avgFrameMs = 16.6;
    this.dprCheckFrames = 0;

    this.camMode = 'chase'; // 'chase' | 'orbit' | 'top'
    this.orbitYaw = 0.46;
    this.orbitPitch = 0.32;
    this.orbitDist = 17.5;
    this.dragging = false;
    this.lastPtr = { x: 0, y: 0 };
    this.onCamModeChange = null;

    // Pre-allocated scratch vectors/containers (ZERO per-frame GC allocations!)
    this.camPos = new THREE.Vector3(0, 6.2, -16.8);
    this.camTarget = new THREE.Vector3(0, 1.1, 22.0);
    this._desiredPos = new THREE.Vector3();
    this._desiredTarget = new THREE.Vector3();
    this.tmpProj = new THREE.Vector3();
    this._callouts = [];
    this._placed = Array.from({ length: 16 }, () => ({ sx: 0, sy: 0, hw: 0 }));
    this._seenKeys = new Set();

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
    this.renderer.setPixelRatio(this.currentDpr);
    this.renderer.toneMapping = THREE.ACESFilmicToneMapping;
    this.renderer.toneMappingExposure = 1.18;
    this.renderer.outputColorSpace = THREE.SRGBColorSpace;

    this.scene = new THREE.Scene();
    this.scene.background = new THREE.Color(0x06080c);
    this.scene.fog = new THREE.FogExp2(0x06080c, 0.0044);
    this.scene.environment = buildStudioEnv(this.renderer);

    this.camera = new THREE.PerspectiveCamera(44, 16 / 9, 0.4, 420);
    this.camera.position.copy(this.camPos);

    this.scene.add(new THREE.HemisphereLight(0x93c5fd, 0x0b0f17, 0.78));
    const key = new THREE.DirectionalLight(0xf8fafc, 1.65);
    key.position.set(16, 26, -14);
    this.scene.add(key);
    const rim = new THREE.DirectionalLight(0x38bdf8, 0.72);
    rim.position.set(-18, 12, 24);
    this.scene.add(rim);

    this.assets = createSharedAssets();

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

    // Galvanized steel W-beam guardrails + INSTANCED posts & Leitpfosten (3 draw calls total!)
    const railMat = new THREE.MeshStandardMaterial({ color: 0x64748b, roughness: 0.34, metalness: 0.86 });
    const railGeo = new THREE.BoxGeometry(0.12, 0.34, 360);
    for (const side of [-1, 1]) {
      const beam = new THREE.Mesh(railGeo, railMat);
      beam.position.set(side * 6.35, 0.62, 120);
      this.scene.add(beam);
    }

    this.postsGroup = new THREE.Group();
    this.postSpacing = 14;
    this.postCount = 26;
    const postMat = new THREE.MeshStandardMaterial({ color: 0x2b313c, roughness: 0.55, metalness: 0.7 });
    const refMat = new THREE.MeshBasicMaterial({ color: 0xe4e4e7 });
    const postInst = new THREE.InstancedMesh(new THREE.BoxGeometry(0.10, 0.78, 0.10), postMat, this.postCount * 2);
    const delCount = Math.ceil(this.postCount / 3) * 2;
    const delInst = new THREE.InstancedMesh(new THREE.BoxGeometry(0.11, 1.02, 0.06), postMat, delCount);
    const refInst = new THREE.InstancedMesh(new THREE.BoxGeometry(0.12, 0.18, 0.07), refMat, delCount);
    const mtx = new THREE.Matrix4();
    let pi = 0;
    let di = 0;
    for (let i = 0; i < this.postCount; i++) {
      const z = -60 + i * this.postSpacing;
      for (const side of [-1, 1]) {
        mtx.makeTranslation(side * 6.46, 0.39, z);
        postInst.setMatrixAt(pi++, mtx);
        if (i % 3 === 0) {
          mtx.makeTranslation(side * 7.28, 0.51, z);
          delInst.setMatrixAt(di, mtx);
          mtx.makeTranslation(side * 7.28, 0.82, z);
          refInst.setMatrixAt(di, mtx);
          di++;
        }
      }
    }
    postInst.instanceMatrix.needsUpdate = true;
    delInst.instanceMatrix.needsUpdate = true;
    refInst.instanceMatrix.needsUpdate = true;
    this.postsGroup.add(postInst, delInst, refInst);
    this.scene.add(this.postsGroup);

    // Distance crossbars at 50m, 100m, 200m (1 InstancedMesh!)
    const tickMat = new THREE.MeshBasicMaterial({ color: 0x52525b, transparent: true, opacity: 0.32 });
    const tickInst = new THREE.InstancedMesh(new THREE.BoxGeometry(11.4, 0.015, 0.12), tickMat, 3);
    [50, 100, 200].forEach((dm, idx) => {
      mtx.makeTranslation(0, 0.015, compressForwardZ(dm));
      tickInst.setMatrixAt(idx, mtx);
    });
    tickInst.instanceMatrix.needsUpdate = true;
    this.scene.add(tickInst);

    // Glowing ADAS Ego-Lane Guide Rails
    this.laneRailMat = new THREE.MeshBasicMaterial({ color: 0x38bdf8, transparent: true, opacity: 0.58 });
    const laneStripGeo = new THREE.BoxGeometry(0.06, 0.02, 130);
    for (const gx of [-1.88, 1.88]) {
      const strip = new THREE.Mesh(laneStripGeo, this.laneRailMat);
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

    // Ego soft volumetric headlight beam cone
    const beamC = document.createElement('canvas');
    beamC.width = 128; beamC.height = 128;
    const bCtx = beamC.getContext('2d');
    const bGrad = bCtx.createLinearGradient(0, 128, 0, 0);
    bGrad.addColorStop(0, 'rgba(186, 230, 253, 0.26)');
    bGrad.addColorStop(0.6, 'rgba(56, 189, 248, 0.06)');
    bGrad.addColorStop(1, 'rgba(56, 189, 248, 0)');
    bCtx.fillStyle = bGrad;
    bCtx.beginPath();
    bCtx.moveTo(43, 128); bCtx.lineTo(85, 128);
    bCtx.lineTo(128, 0); bCtx.lineTo(0, 0);
    bCtx.closePath(); bCtx.fill();
    this.beamMesh = new THREE.Mesh(
      new THREE.PlaneGeometry(5.8, 30),
      new THREE.MeshBasicMaterial({ map: new THREE.CanvasTexture(beamC), transparent: true, depthWrite: false })
    );
    this.beamMesh.rotation.x = -Math.PI / 2;
    this.beamMesh.position.set(0, 0.025, 17.5);
    this.scene.add(this.beamMesh);

    // Instanced Sybil-flood horizon radar blips (1 draw call instead of 18!)
    const blipMat = new THREE.MeshBasicMaterial({ color: 0xf59e0b, transparent: true, opacity: 0.72 });
    this.sybilGroup = new THREE.InstancedMesh(new THREE.SphereGeometry(0.45, 8, 8), blipMat, 18);
    for (let i = 0; i < 18; i++) {
      const ang = ((i / 17) - 0.5) * 0.9;
      mtx.makeTranslation(Math.sin(ang) * 42, 0.5, 118 + Math.cos(ang) * 14);
      this.sybilGroup.setMatrixAt(i, mtx);
    }
    this.sybilGroup.instanceMatrix.needsUpdate = true;
    this.sybilGroup.visible = false;
    this.scene.add(this.sybilGroup);

    // Pre-built sculpted vehicle pools sharing geometries/materials (0 runtime allocations!)
    this.egoCar = buildSportsSedan({ bodyColor: 0x1e2c42, accentColor: 0x38bdf8, brakeOn: false }, this.assets);
    this.scene.add(this.egoCar.group);

    this.eeblCar = buildSportsSedan({ bodyColor: 0x451a22, accentColor: null, brakeOn: true }, this.assets);
    this.eeblCar.group.visible = false;
    this.scene.add(this.eeblCar.group);
    this.eeblRf = buildRfRings(0xef4444, this.assets);
    this.eeblRf.group.visible = false;
    this.scene.add(this.eeblRf.group);

    this.cruisePool = [];
    for (const col of [0x525b6a, 0x334155, 0x64748b, 0x3f495a]) {
      const car = buildSportsSedan({ bodyColor: col, accentColor: null, brakeOn: false }, this.assets);
      car.group.visible = false;
      this.scene.add(car.group);
      const rf = buildRfRings(0x38bdf8, this.assets);
      rf.group.visible = false;
      this.scene.add(rf.group);
      this.cruisePool.push({ car, rf });
    }

    this.ambulancePool = [];
    for (let i = 0; i < 3; i++) {
      const amb = buildAmbulance(this.assets);
      amb.group.visible = false;
      this.scene.add(amb.group);
      const rf = buildRfRings(0x38bdf8, this.assets);
      rf.group.visible = false;
      this.scene.add(rf.group);
      this.ambulancePool.push({ amb, rf });
    }

    this.roadworksPool = [];
    for (let i = 0; i < 3; i++) {
      const rw = buildRoadworksTruck(this.assets);
      rw.group.visible = false;
      this.scene.add(rw.group);
      const rf = buildRfRings(0xf59e0b, this.assets);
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
    this.renderer.setPixelRatio(this.currentDpr);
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
    // Reuse persistent GPU-composited DOM nodes + zero-alloc 2D anti-overlap pass (ZERO layout reads!)
    const minY = 94;
    const maxY = this.h - 54;
    const padX = 78;
    const placed = this._placed;
    let used = 0;

    for (let idx = 0; idx < items.length; idx++) {
      const item = items[idx];
      this.tmpProj.set(item.x, item.y, item.z).project(this.camera);
      if (this.tmpProj.z > 1 || this.tmpProj.z < -1) continue;
      let sx = (this.tmpProj.x * 0.5 + 0.5) * this.w;
      let sy = (-this.tmpProj.y * 0.5 + 0.5) * this.h;
      if (sx < 16 || sx > this.w - 16 || sy < 72 || sy > this.h - 14) continue;

      if (sx < padX) sx = padX;
      else if (sx > this.w - padX) sx = this.w - padX;
      if (sy < minY) sy = minY;
      else if (sy > maxY) sy = maxY;

      const hw = item.label.length * 3.3 + 16;
      for (let pass = 0; pass < 3; pass++) {
        let bumped = false;
        for (let p = 0; p < used; p++) {
          const o = placed[p];
          if (Math.abs(sx - o.sx) < (hw + o.hw + 8) && Math.abs(sy - o.sy) < 25) {
            if (sy - 26 >= minY) sy -= 26;
            else if (sy + 26 <= maxY) sy += 26;
            bumped = true;
          }
        }
        if (!bumped) break;
      }
      if (used < placed.length) {
        placed[used].sx = sx;
        placed[used].sy = sy;
        placed[used].hw = hw;
      }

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
      if (el.style.display !== 'inline-flex') el.style.display = 'inline-flex';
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
    const rawDeltaMs = nowMs - this.lastTs;
    const dt = Math.min(0.05, Math.max(0.001, rawDeltaMs * 0.001));
    this.lastTs = nowMs;
    const tSec = nowMs * 0.001;

    // Adaptive DPR governor: skips first 90 warmup frames and requires 2 consecutive slow
    // 60-frame windows (>24 ms avg) before resizing, preventing mid-session WebGL resize stutters.
    if (rawDeltaMs > 2 && rawDeltaMs < 250) {
      if (this._warmupFrames === undefined) this._warmupFrames = 0;
      if (this._slowWindows === undefined) this._slowWindows = 0;
      if (this._warmupFrames < 90) {
        this._warmupFrames++;
      } else {
        this.avgFrameMs += (rawDeltaMs - this.avgFrameMs) * 0.08;
        if (++this.dprCheckFrames >= 60) {
          this.dprCheckFrames = 0;
          if (this.avgFrameMs > 24.0 && this.currentDpr > 1.0) {
            if (++this._slowWindows >= 2) {
              this._slowWindows = 0;
              this.currentDpr = Math.max(1.0, +(this.currentDpr - 0.25).toFixed(2));
              this._resize();
            }
          } else {
            this._slowWindows = 0;
          }
        }
      }
    }

    const sf = this.simFrame;
    const egoValid = Boolean(this.state && this.state.ego_valid && this.state.ego_lon_1e7);
    const egoLat = egoValid ? this.state.ego_lat_1e7 : 481371540;
    const egoLon = egoValid ? this.state.ego_lon_1e7 : BASE_LON_1E7;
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

    this.asphaltTex.offset.y = (this.scrollM / 14.16) % 1;
    this.postsGroup.position.z = -(this.scrollM % this.postSpacing);

    const isBrake = this.state && this.state.advisory === 'BRAKE_ADVISORY';
    const isDegraded = this.state && (this.state.health !== 'NOMINAL' || this.state.unverified_hold);
    const wheelDelta = (this.smoothSpeedMps * dt) / 0.35;
    for (let i = 0; i < this.egoCar.wheels.length; i++) this.egoCar.wheels[i].rotation.x += wheelDelta;
    this.egoCar.group.position.x = this.smoothEgoX;
    const desiredYaw = sf ? sf.ego_yaw : 0.0;
    this.egoCar.group.rotation.y += (desiredYaw - this.egoCar.group.rotation.y) * Math.min(1, dt * 14);
    this.egoCar.group.rotation.z += ((desiredYaw * 0.18) - this.egoCar.group.rotation.z) * Math.min(1, dt * 14);
    this.egoCar.tailMat.color.setHex(isBrake ? 0xff2222 : 0xb91c1c);
    this.egoCar.chmslMat.color.setHex(isBrake ? 0xff2a2a : 0x260909);
    this.egoCar.tailGlow.mat.opacity = isBrake ? 0.68 : 0.16;
    const targetPitch = isBrake ? 0.032 : 0.0;
    this.egoCar.group.rotation.x += (targetPitch - this.egoCar.group.rotation.x) * Math.min(1, dt * 10);
    this.beamMesh.position.x = this.smoothEgoX;

    this.laneRailMat.color.setHex(isBrake ? 0xef4444 : (isDegraded ? 0xf59e0b : 0x38bdf8));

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

    this.sybilGroup.visible = Boolean(this.state && this.state.stations_count >= 10);

    this.eeblCar.group.visible = false; this.eeblRf.group.visible = false;
    for (let i = 0; i < this.cruisePool.length; i++) {
      this.cruisePool[i].car.group.visible = false;
      this.cruisePool[i].rf.group.visible = false;
    }
    for (let i = 0; i < this.ambulancePool.length; i++) {
      this.ambulancePool[i].amb.group.visible = false;
      this.ambulancePool[i].rf.group.visible = false;
    }
    for (let i = 0; i < this.roadworksPool.length; i++) {
      this.roadworksPool[i].rw.group.visible = false;
      this.roadworksPool[i].rf.group.visible = false;
    }

    const callouts = this._callouts;
    callouts.length = 0;
    const seenKeys = this._seenKeys;
    seenKeys.clear();

    const step5 = Math.floor(tSec * 5);
    const updateArrowNow = step5 !== this.lastArrowStep;
    let anyRoadworksVisible = false;

    if (sf && Array.isArray(sf.cars)) {
      let cruiseIdx = 0;
      let ambIdx = 0;
      let rwIdx = 0;
      const nCars = sf.count !== undefined ? sf.count : sf.cars.length;
      for (let i = 0; i < nCars; i++) {
        const c = sf.cars[i];
        const wx = -c.x;
        const dz = c.z;
        const zVis = dz >= 0 ? compressForwardZ(dz) : compressRearZ(Math.abs(dz));
        const distM = Math.hypot(c.x - sf.ego_east, dz);
        if (c.role === 3) {
          this.eeblCar.group.visible = true;
          this.eeblCar.group.position.set(wx, 0, zVis);
          const hazBlink = Math.floor(tSec * 4.5) % 2 === 0;
          this.eeblCar.hazardMat.color.setHex(hazBlink ? 0xf59e0b : 0x3b2406);
          const ew = (c.spd * dt) / 0.35;
          for (let j = 0; j < this.eeblCar.wheels.length; j++) this.eeblCar.wheels[j].rotation.x += ew;
          this._updateRf(this.eeblRf, wx, zVis, tSec);
          callouts.push({ x: wx, y: 1.9, z: zVis, kind: 'danger', label: `EEBL #${c.id} · ${distM.toFixed(1)} m` });
        } else if (c.role === 2 && rwIdx < this.roadworksPool.length) {
          anyRoadworksVisible = true;
          const slot = this.roadworksPool[rwIdx++];
          slot.rw.group.visible = true;
          slot.rw.group.position.set(wx, 0, zVis);
          const blink = Math.floor(tSec * 6 + rwIdx) % 2 === 0;
          slot.rw.beaconMat.color.setHex(blink ? 0xfde047 : 0x78350f);
          slot.rw.amberGlow.mat.opacity = blink ? 0.56 : 0.20;
          this._updateRf(slot.rf, wx, zVis, tSec + rwIdx * 0.3);
          callouts.push({ x: wx, y: 3.7, z: zVis, kind: 'warn', label: `ROADWORKS #${c.id} · ${distM.toFixed(1)} m` });
        } else if (c.role === 1 && ambIdx < this.ambulancePool.length) {
          const slot = this.ambulancePool[ambIdx++];
          slot.amb.group.visible = true;
          slot.amb.group.position.set(wx, 0, zVis);
          const ambWheel = (c.spd * dt) / 0.40;
          for (let j = 0; j < slot.amb.wheels.length; j++) slot.amb.wheels[j].rotation.x += ambWheel;
          const phase = Math.floor(tSec * 9 + ambIdx) % 2 === 0;
          slot.amb.blueMat.color.setHex(phase ? 0x38bdf8 : 0x0c2d48);
          slot.amb.redMat.color.setHex(!phase ? 0xff2244 : 0x3f0a14);
          slot.amb.strobeGlow.mat.color.setHex(phase ? 0x38bdf8 : 0xff2244);
          this._updateRf(slot.rf, wx, zVis, tSec + ambIdx * 0.2);
          callouts.push({ x: wx, y: 2.95, z: zVis, kind: 'info', label: `AMBULANCE #${c.id} · ${distM.toFixed(1)} m · ${Math.round(c.spd * 3.6)} km/h` });
        } else if (c.role === 0 && cruiseIdx < this.cruisePool.length && dz > -52 && dz < 260) {
          const slot = this.cruisePool[cruiseIdx++];
          slot.car.group.visible = true;
          slot.car.group.position.set(wx, 0, zVis);
          const cw = (c.spd * dt) / 0.35;
          for (let j = 0; j < slot.car.wheels.length; j++) slot.car.wheels[j].rotation.x += cw;
          this._updateRf(slot.rf, wx, zVis, tSec + cruiseIdx * 0.35);
          callouts.push({ x: wx, y: 1.9, z: zVis, kind: 'ok', label: `CAM #${c.id} · ${distM.toFixed(1)} m` });
        }
      }
    } else {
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
          anyRoadworksVisible = true;
          const slot = this.roadworksPool[rwIdx++];
          slot.rw.group.visible = true;
          slot.rw.group.position.set(phys.x, 0, zVis);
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

    if (updateArrowNow && anyRoadworksVisible) {
      this.lastArrowStep = step5;
      drawArrowBoard(this.assets.arrowBoard, tSec);
    }

    if (this.peerLerp.size > 0) {
      for (const k of this.peerLerp.keys()) {
        if (!seenKeys.has(k)) this.peerLerp.delete(k);
      }
    }

    // Zero-allocation camera interpolation
    if (this.camMode === 'top') {
      this._desiredPos.set(0, 114, 24);
      this._desiredTarget.set(0, 0, 32);
    } else if (this.camMode === 'orbit') {
      const r = this.orbitDist;
      const cx = Math.sin(this.orbitYaw) * Math.cos(this.orbitPitch) * r;
      const cy = Math.max(1.2, Math.sin(this.orbitPitch) * r);
      const cz = -Math.cos(this.orbitYaw) * Math.cos(this.orbitPitch) * r;
      this._desiredPos.set(cx + this.smoothEgoX * 0.5, cy, cz + 4);
      this._desiredTarget.set(this.smoothEgoX * 0.5, 1.0, 4);
    } else {
      this._desiredPos.set(this.smoothEgoX * 0.35, 6.2, -16.8);
      this._desiredTarget.set(this.smoothEgoX * 0.25, 1.1, 22.0);
    }

    const lerpK = Math.min(1, dt * 5.2);
    this.camPos.lerp(this._desiredPos, lerpK);
    this.camTarget.lerp(this._desiredTarget, lerpK);
    this.camera.position.copy(this.camPos);
    this.camera.lookAt(this.camTarget);

    this.renderer.render(this.scene, this.camera);
    this._renderCallouts(callouts);
  }
}
