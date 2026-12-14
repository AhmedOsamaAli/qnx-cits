#!/usr/bin/env node
// QNX-CITS Web 3D Workbench Regression, Architecture & Real GPU Performance Benchmark Suite.
//
// Usage:
//   node tests/web/test_demo_regression.mjs            # Fast CI gate (~1s): 5,000-action Monte Carlo + lifecycle + asset/arch hygiene
//   node tests/web/test_demo_regression.mjs --browser  # Full local Chrome GPU benchmark (1920x1080 @ 2x DPR) + 100 random UI clicks E2E

import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import { spawn } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';
import vm from 'node:vm';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, '..', '..');
const DOCS_DIR = path.join(REPO_ROOT, 'docs');
const RUN_BROWSER = process.argv.includes('--browser');

function assert(cond, msg) {
  if (!cond) throw new Error(`REGRESSION FAIL: ${msg}`);
}

const simMod = await import(pathToFileURL(path.join(DOCS_DIR, 'demo', 'traffic-sim.js')).href);
const { ContinuousAutobahnSim } = simMod;

// ---------------------------------------------------------------------------
// 1. Architecture, Zero-Drift Sync & Anti-Regression Static Checks
// ---------------------------------------------------------------------------
function runArchitectureChecks() {
  const demoRoad = fs.readFileSync(path.join(DOCS_DIR, 'demo', 'road3d.js'), 'utf8');
  const cockpitRoad = fs.readFileSync(path.join(REPO_ROOT, 'host', 'cockpit', 'road3d.js'), 'utf8');
  const demoScope = fs.readFileSync(path.join(DOCS_DIR, 'demo', 'scope.js'), 'utf8');
  const cockpitScope = fs.readFileSync(path.join(REPO_ROOT, 'host', 'cockpit', 'scope.js'), 'utf8');
  const appStatic = fs.readFileSync(path.join(DOCS_DIR, 'demo', 'app-static.js'), 'utf8');

  assert(demoRoad === cockpitRoad, 'docs/demo/road3d.js and host/cockpit/road3d.js have drifted out of sync');
  assert(demoScope === cockpitScope, 'docs/demo/scope.js and host/cockpit/scope.js have drifted out of sync');
  assert(!/new\s+THREE\.PointLight\b/.test(demoRoad), 'road3d.js reintroduced per-fragment PointLights (use additive glow decals)');
  assert(!demoRoad.includes('THREE.DoubleSide'), 'road3d.js reintroduced THREE.DoubleSide (transparent double-sided meshes draw twice; flat decals need FrontSide)');
  assert(demoRoad.includes('THREE.InstancedMesh'), 'road3d.js must use InstancedMesh for highway posts and Sybil blips');
  assert(!/\.copyWithin\s*\(/.test(demoScope), 'scope.js reintroduced O(N) copyWithin instead of O(1) ring buffer');
  const updateHudBody = appStatic.slice(appStatic.indexOf('function updateHud('), appStatic.indexOf('function stopTour('));
  assert(updateHudBody.length > 50 && !updateHudBody.includes('querySelectorAll'), 'app-static.js updateHud must use cached DOM handles, not querySelectorAll');
  // One syntax error in the codelab's single inline script silently disables all of its navigation and widgets.
  const codelab = fs.readFileSync(path.join(DOCS_DIR, 'codelab', 'index.html'), 'utf8');
  const codelabScripts = [...codelab.matchAll(/<script\b(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/gi)];
  assert(codelabScripts.length > 0, 'docs/codelab/index.html lost its inline script');
  for (const [, body] of codelabScripts) {
    try {
      new vm.Script(body, { filename: 'docs/codelab/index.html' });
    } catch (e) {
      assert(false, `docs/codelab/index.html inline script does not parse: ${e.message}`);
    }
  }
  console.log('[PASS] Architecture & sync checks (0 PointLights, no DoubleSide, InstancedMesh, O(1) ring buffer, cached DOM, cockpit parity, codelab script parses)');
}

// ---------------------------------------------------------------------------
// 2. Deterministic Physics, Smoothness & 50x100 = 5,000 Random Actions Suite
// ---------------------------------------------------------------------------
function runPhysicsRegressionSuite() {
  const dt = 1 / 60;
  const ACTIONS = ['nominal', 'eebl', 'ambulance', 'roadworks', 'crash_ab', 'sybil_flood'];

  // 2a. Roadworks natural lifecycle (approaches -> Ego changes lane -> passes -> auto-clears -> returns Center)
  {
    const s = new ContinuousAutobahnSim();
    s.trigger('roadworks');
    let maxAbsX = 0;
    let clearedAt = -1;
    let returnedAt = -1;
    for (let f = 0; f < 1800; f++) {
      s.step(dt);
      assert(!s.hasCollision(), `Roadworks lifecycle collision at frame ${f}`);
      maxAbsX = Math.max(maxAbsX, Math.abs(s.egoEastX));
      if (clearedAt < 0 && s.activeRoadworksCount() === 0) clearedAt = f * dt;
      if (clearedAt >= 0 && returnedAt < 0 && Math.abs(s.egoEastX) < 0.08) returnedAt = f * dt;
    }
    assert(maxAbsX > 3.0, `Ego failed to change lane around Roadworks (maxAbsX=${maxAbsX})`);
    assert(clearedAt > 4 && clearedAt < 20, `Roadworks failed to auto-clear naturally (clearedAt=${clearedAt})`);
    assert(returnedAt > clearedAt && returnedAt < 28, `Ego failed to return to Center (returnedAt=${returnedAt})`);
    console.log(`[PASS] Roadworks lifecycle: laneChange=${maxAbsX.toFixed(2)}m autoClear=${clearedAt.toFixed(2)}s returnCenter=${returnedAt.toFixed(2)}s`);
  }

  // 2b. Ambulance yield -> pass -> auto-clear
  {
    const s = new ContinuousAutobahnSim();
    s.trigger('ambulance');
    let maxAbsX = 0;
    let clearedAt = -1;
    for (let f = 0; f < 1500; f++) {
      s.step(dt);
      assert(!s.hasCollision(), `Ambulance lifecycle collision at frame ${f}`);
      maxAbsX = Math.max(maxAbsX, Math.abs(s.egoEastX));
      if (clearedAt < 0 && s.activeAmbulanceCount() === 0) clearedAt = f * dt;
    }
    assert(maxAbsX > 3.0, 'Ego did not yield lane for Ambulance');
    assert(clearedAt > 5 && clearedAt < 22, `Ambulance failed to clear (clearedAt=${clearedAt})`);
    console.log(`[PASS] Ambulance lifecycle: yield=${maxAbsX.toFixed(2)}m autoClear=${clearedAt.toFixed(2)}s`);
  }

  // 2c. Monte Carlo 50 seeds x 100 consecutive random actions = 5,000 random actions
  {
    let seed = 20261211;
    const rand = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return seed / 4294967296; };

    let collisions = 0;
    let falseClears = 0;
    let stuck = 0;
    let maxDx = 0;
    let maxDv = 0;
    let maxSettleS = 0;
    let totalFrames = 0;

    const t0 = performance.now();
    for (let trial = 0; trial < 50; trial++) {
      const s = new ContinuousAutobahnSim();
      for (let i = 0; i < 100; i++) {
        const act = ACTIONS[Math.floor(rand() * ACTIONS.length)];
        const preAdv = s.evaluateSafetyState().advisory;
        s.trigger(act);
        if (act === 'crash_ab' && preAdv !== 'CLEAR_NOMINAL') {
          if (s.evaluateSafetyState().advisory === 'CLEAR_NOMINAL') falseClears++;
        }
        const steps = 2 + Math.floor(rand() * 20);
        for (let f = 0; f < steps; f++) {
          const px = s.egoEastX;
          const pv = s.egoSpeedMps;
          s.step(dt);
          totalFrames++;
          const st = s.evaluateSafetyState();
          const sf = s.toSimFrame();
          assert(Number.isFinite(s.egoEastX) && Number.isFinite(s.egoSpeedMps) && Number.isFinite(st.ego_stopping_m), 'NaN in state');
          assert(sf.count <= sf.cars.length, 'Invalid simFrame count');
          if (s.hasCollision()) collisions++;
          const dx = Math.abs(s.egoEastX - px);
          const dv = Math.abs(s.egoSpeedMps - pv);
          if (dx > maxDx) maxDx = dx;
          if (dv > maxDv) maxDv = dv;
        }
      }
      s.trigger('nominal');
      let settled = -1;
      for (let f = 0; f < 3600; f++) {
        s.step(dt);
        totalFrames++;
        if (s.hasCollision()) collisions++;
        if (s.activeRoadworksCount() === 0 && s.activeAmbulanceCount() === 0 && !s.eebl.active && Math.abs(s.egoEastX) < 0.05 && s.egoSpeedMps > 24.5) {
          settled = f * dt;
          break;
        }
      }
      if (settled < 0) stuck++;
      else maxSettleS = Math.max(maxSettleS, settled);
    }
    const elapsedMs = performance.now() - t0;
    const usPerFrame = (elapsedMs * 1000) / totalFrames;

    console.log(
      `[PASS] Monte Carlo 50x100=5,000 random actions: frames=${totalFrames} collisions=${collisions} ` +
      `stuck=${stuck} falseClears=${falseClears} maxDx=${maxDx.toFixed(4)}m maxDv=${maxDv.toFixed(4)}m/s ` +
      `maxSettle=${maxSettleS.toFixed(2)}s simCost=${usPerFrame.toFixed(2)}us/frame`
    );
    assert(collisions === 0, `collisions=${collisions}`);
    assert(stuck === 0, `stuck=${stuck}`);
    assert(falseClears === 0, `falseClears=${falseClears}`);
    assert(maxDx < 0.10, `maxDx=${maxDx} exceeds C2 smoothness budget`);
    assert(maxDv < 0.25, `maxDv=${maxDv} exceeds longitudinal smoothness budget`);
    assert(usPerFrame < 80, `sim.step regression: ${usPerFrame.toFixed(2)}us/frame`);
  }
}

// ---------------------------------------------------------------------------
// 3. Real Chrome GPU Benchmark + 100 Random UI Clicks E2E Gate (--browser)
// ---------------------------------------------------------------------------
function findChrome() {
  const candidates = [
    process.env.CHROME_BIN,
    'C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe',
    'C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe',
    '/usr/bin/google-chrome',
    '/usr/bin/chromium',
    '/usr/bin/chromium-browser',
  ].filter(Boolean);
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  throw new Error('No Chrome/Chromium binary found (set CHROME_BIN)');
}

function startStaticServer(rootDir) {
  const mime = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.png': 'image/png',
    '.svg': 'image/svg+xml',
    '.pcap': 'application/octet-stream',
  };
  return new Promise((resolve) => {
    const server = http.createServer((req, res) => {
      const cleanPath = decodeURIComponent((req.url || '/').split('?')[0]);
      let filePath = path.join(rootDir, cleanPath === '/' ? 'index.html' : cleanPath);
      if (fs.existsSync(filePath) && fs.statSync(filePath).isDirectory()) {
        filePath = path.join(filePath, 'index.html');
      }
      if (!filePath.startsWith(rootDir) || !fs.existsSync(filePath)) {
        res.writeHead(404); res.end('Not found'); return;
      }
      res.writeHead(200, { 'Content-Type': mime[path.extname(filePath)] || 'application/octet-stream' });
      fs.createReadStream(filePath).pipe(res);
    });
    server.listen(0, '127.0.0.1', () => resolve({ server, port: server.address().port }));
  });
}

async function runBrowserBenchmark() {
  const chromeBin = findChrome();
  const { server, port } = await startStaticServer(DOCS_DIR);
  const cdpPort = 9340 + Math.floor(Math.random() * 40);
  const userDataDir = fs.mkdtempSync(path.join(process.env.TEMP || '/tmp', 'qnx-bench-'));
  const proc = spawn(chromeBin, [
    '--headless=new',
    `--remote-debugging-port=${cdpPort}`,
    `--user-data-dir=${userDataDir}`,
    '--window-size=1920,1080',
    'about:blank',
  ], { stdio: 'ignore' });

  try {
    let page = null;
    for (let i = 0; i < 40; i++) {
      try {
        const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
        page = list.find((t) => t.type === 'page');
        if (page) break;
      } catch {}
      await new Promise((r) => setTimeout(r, 150));
    }
    assert(page, 'Failed to attach to headless Chrome CDP');

    const ws = new WebSocket(page.webSocketDebuggerUrl);
    await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
    let mid = 0;
    const pend = new Map();
    const errors = [];
    ws.onmessage = (ev) => {
      const m = JSON.parse(ev.data);
      if (m.id && pend.has(m.id)) {
        const { res, rej } = pend.get(m.id);
        pend.delete(m.id);
        m.error ? rej(new Error(m.error.message)) : res(m.result);
      } else if (m.method === 'Runtime.exceptionThrown') {
        errors.push('EXC: ' + (m.params.exceptionDetails?.exception?.description || m.params.exceptionDetails?.text));
      } else if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') {
        errors.push('ERR: ' + m.params.args.map((a) => a.value || a.description).join(' '));
      }
    };
    const send = (method, params = {}) => new Promise((res, rej) => {
      const id = ++mid; pend.set(id, { res, rej }); ws.send(JSON.stringify({ id, method, params }));
    });
    const evalJs = async (expr) => {
      const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true });
      if (r.exceptionDetails) throw new Error('EVAL: ' + JSON.stringify(r.exceptionDetails));
      return r.result.value;
    };

    await send('Page.enable');
    await send('Runtime.enable');
    await send('Emulation.setDeviceMetricsOverride', { width: 1920, height: 1080, deviceScaleFactor: 2, mobile: false });
    await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
    await new Promise((r) => setTimeout(r, 1800));

    // Benchmark worst-case multi-hazard scene (EEBL + 2x Ambulance + 2x Roadworks + Sybil Flood)
    const bench = await evalJs(`(async () => {
      document.querySelector('button[data-scn="eebl"]').click();
      document.querySelector('button[data-scn="ambulance"]').click();
      document.querySelector('button[data-scn="ambulance"]').click();
      document.querySelector('button[data-scn="roadworks"]').click();
      document.querySelector('button[data-scn="roadworks"]').click();
      document.querySelector('button[data-scn="sybil_flood"]').click();

      const road = window.__qnxRoad;
      const sim = window.__qnxSim;
      const origRender = road.render.bind(road);
      const origStep = sim.step.bind(sim);
      const frameDeltas = [];
      const roadTimes = [];
      const simTimes = [];
      let last = performance.now();

      road.render = (now) => { const t0 = performance.now(); origRender(now); roadTimes.push(performance.now() - t0); };
      sim.step = (dt) => { const t0 = performance.now(); origStep(dt); simTimes.push(performance.now() - t0); };

      await new Promise((resolve) => {
        let count = 0;
        function tick(now) {
          frameDeltas.push(now - last);
          last = now;
          if (++count >= 180) resolve();
          else requestAnimationFrame(tick);
        }
        requestAnimationFrame(tick);
      });
      road.render = origRender;
      sim.step = origStep;

      const stats = (arr) => {
        const s = [...arr].sort((a, b) => a - b);
        const mean = s.reduce((a, b) => a + b, 0) / s.length;
        return {
          mean: +mean.toFixed(2),
          p50: +s[Math.floor(s.length * 0.5)].toFixed(2),
          p95: +s[Math.floor(s.length * 0.95)].toFixed(2),
          p99: +s[Math.floor(s.length * 0.99)].toFixed(2),
          max: +s[s.length - 1].toFixed(2),
        };
      };
      const info = road.renderer.info;
      let pointLights = 0, meshes = 0;
      road.scene.traverse((o) => {
        if (o.isPointLight) pointLights++;
        if (o.isMesh) meshes++;
      });
      const gl = road.renderer.getContext();
      const dbg = gl.getExtension('WEBGL_debug_renderer_info');
      const warm = frameDeltas.slice(10);
      return {
        gpu: dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : 'unknown',
        canvasSize: [road.canvas.width, road.canvas.height],
        dpr: road.renderer.getPixelRatio(),
        drawCalls: info.render.calls,
        triangles: info.render.triangles,
        geometries: info.memory.geometries,
        textures: info.memory.textures,
        pointLights,
        meshes,
        frameDeltaMs: stats(warm),
        roadRenderMs: stats(roadTimes.slice(10)),
        simStepMs: stats(simTimes.slice(10)),
        jankOver20ms: warm.filter((x) => x > 20).length,
        jankOver33ms: warm.filter((x) => x > 33).length,
      };
    })()`);

    // 100 consecutive random UI clicks across all scenarios, cameras, tabs, Auto-Tour, and View toggle
    const uiStress = await evalJs(`(async () => {
      const scnBtns = [...document.querySelectorAll('button[data-scn]')];
      const camBtns = [...document.querySelectorAll('.cseg[data-cam]')];
      const tabBtns = [...document.querySelectorAll('.itab')];
      const tourBtn = document.getElementById('btn-autotour');
      const labBtn = document.getElementById('btn-view-lab');
      const cockBtn = document.getElementById('btn-view-cockpit');
      const pool = [...scnBtns, ...scnBtns, ...scnBtns, ...camBtns, ...tabBtns, tourBtn, labBtn, cockBtn];

      let seed = 777333;
      const rand = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return seed / 4294967296; };
      let collisions = 0;
      for (let i = 0; i < 100; i++) {
        pool[Math.floor(rand() * pool.length)].click();
        await new Promise((r) => setTimeout(r, 25));
        if (window.__qnxSim.hasCollision()) collisions++;
      }
      return { clicks: 100, collisions };
    })()`);

    ws.close();
    console.log('OPTIMIZED_BENCH:', JSON.stringify(bench, null, 2));
    console.log('UI_100_CLICKS:', JSON.stringify(uiStress), 'browserErrors=' + errors.length);

    assert(errors.length === 0, `Browser errors: ${errors.join('; ')}`);
    assert(uiStress.collisions === 0, `UI stress collisions=${uiStress.collisions}`);
    assert(bench.pointLights === 0, `Expected 0 PointLights, got ${bench.pointLights}`);
    assert(bench.drawCalls <= 165, `Draw call budget exceeded: ${bench.drawCalls}`);
    assert(bench.geometries <= 50, `Geometry budget exceeded: ${bench.geometries}`);
    assert(bench.frameDeltaMs.p95 <= 20.0, `Frame p95 exceeded 20ms: ${bench.frameDeltaMs.p95}ms`);
    assert(bench.jankOver33ms <= 1, `Jank >33ms frames exceeded budget: ${bench.jankOver33ms}`);
    console.log('[PASS] Real Chrome GPU Benchmark & 100-Click E2E Gate');
  } finally {
    try { proc.kill(); } catch {}
    await new Promise((r) => setTimeout(r, 350));
    server.close();
    try { fs.rmSync(userDataDir, { recursive: true, force: true, maxRetries: 6, retryDelay: 150 }); } catch {}
  }
}

runArchitectureChecks();
runPhysicsRegressionSuite();
if (RUN_BROWSER) {
  await runBrowserBenchmark();
}
console.log('ALL_WEB_REGRESSION_TESTS_PASSED');
