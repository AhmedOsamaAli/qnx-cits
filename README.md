# QNX-CITS

**Crash-Isolated ETSI C-ITS (Car2X / V2X) Safety Advisory Stack on QNX OS 8.0**

> **Built for the QNX Global Hackathon 2026**
> - **Primary Category:** Automotive & Mobility
> - **Bonus Targets:** Best Use of QNX-Specific Technologies · Best Codelab / Tutorial
> - **Architectures Verified:** `x86_64` (live QNX OS 8.0 KVM QEMU) + **`aarch64le`** (6/6 Raspberry Pi 4/5 ELFs cross-compiled with Boost 1.83 + Vanetza)
> - **Upstream Open-Source Port:** [`riebl/vanetza`](https://github.com/riebl/vanetza) v26.09 ported cleanly to QNX OS 8.0 ([`patches/vanetza/0001-qnx8-support.patch`](patches/vanetza/0001-qnx8-support.patch))
> - **Interactive Web Assets (GitHub Pages Ready):** [`docs/index.html`](docs/index.html) (Live Three.js 3D Recorded QNX 8.0 Replay) · [`docs/codelab/index.html`](docs/codelab/index.html) (7-Step Interactive QNX 8.0 Codelab) · [`docs/evidence/qnx-cits-etsi-capture.pcap`](docs/evidence/qnx-cits-etsi-capture.pcap) (78 real ETSI `0x8947` frames for Wireshark)
> - **License:** MIT (original QNX-CITS code; Vanetza is referenced/patched by URL and pinned at build time, never forked)

<p align="center">
  <img src="docs/screenshots/hero-eebl-crash.png" alt="QNX-CITS Three.js WebGL 3D Workbench showing EEBL hard-brake advisory surviving a live SIGSEGV while the single-process Monolith flatlines" width="100%" />
</p>

<p align="center">
  <img src="docs/screenshots/hero-ambulance.png" alt="QNX-CITS 3D European Rescue Ambulance rushing behind stationary Ego vehicle with live CANoe-style ETSI SpecialVehicleContainer dissection" width="49%" />
  <img src="docs/screenshots/hero-codelab.png" alt="QNX-CITS 7-Step Interactive QNX OS 8.0 Web Codelab" width="49%" />
</p>

---

## Why This Matters

More than **275 million vehicles** run QNX, and over **2 million European production vehicles** (VW Golf 8+, ID.3–ID.7, Passat, Tiguan), **1,000+ German Autobahn roadwork trailers**, and emergency fleets already broadcast open **ETSI C-ITS (Car2X)** road-safety warnings (**CAM** vehicle beacons and **DENM** emergency-braking/roadworks alerts).

Yet **no open-source ETSI C-ITS stack ran on QNX 8.0** — and decoding untrusted binary wireless packets from strangers on the highway means feeding raw external bytes into ~1,940 C ASN.1 decoder files. In a conventional single-process application, **a single malformed packet triggering `SIGSEGV` kills the entire driver safety warning system**.

**QNX-CITS** ports `riebl/vanetza` to **QNX OS 8.0** and splits untrusted wireless decoding from real-time driver warnings using QNX's microkernel security policy (`secpol`), user-space resource managers (`/dev/cits/*`), dedicated non-root UIDs, and single-reactor crash/hang supervision:

- **Unmodified Linux Vanetza** transmits standard ETSI GeoNetworking + BTP-B + ASN.1 CAM/DENM frames into QNX 8.0 over UDP `:8947`.
- **Same `SIGSEGV` crash packet sent simultaneously to QNX-CITS and a single-process baseline (`cits-baseline-monolith`):**
  - **Monolith baseline:** **Terminates (`SIGSEGV`, exit 139, 0 heartbeat)** — driver warning dies completely.
  - **QNX-CITS:** `cits-advisor` (`SCHED_FIFO` prio 30, `uid 2003`, zero heap allocations) **never drops a tick**, fences the dead parser epoch, preserves urgent advisories fail-conservatively, and `cits-supervisor` spawns a fresh sandboxed `cits-parser` online in **11 ms** (`slog2info` verified).

---

## For QNX Judges: 60-Second Verification Map

| What to Verify | Exact Evidence in Repo |
|---|---|
| **QNX OS 8.0 execution (`uname -a`, immutable `secpol`)** | [`docs/evidence/live-qnx-verification.txt`](docs/evidence/live-qnx-verification.txt) (`QNX noname 8.0.0 ... x86_64`, `immutable secpol`) |
| **Compiled `secpol` + `secpol_resmgr_attach()` + 6/6 `EPERM` probes (incl. root anti-impostor)** | [`secpol/cits_rules.secpol`](secpol/cits_rules.secpol) · [`docs/evidence/stress-soak-qnx8.txt`](docs/evidence/stress-soak-qnx8.txt) (even `uid=0` `user_root_t` blocked from hijacking `/dev/cits/ingest` with `EPERM`) |
| **30s 4-vCPU CPU-Hog Stress Soak + QNX `tracelogger` `.kev` Kernel Trace** | [`docs/evidence/stress-soak-qnx8.txt`](docs/evidence/stress-soak-qnx8.txt) (**1,563/1,563 50 Hz ticks = 1.0000 ratio**, max jitter **1.185 ms** across 45.6M CPU-hog iters) · [`docs/evidence/kev-trace-summary.txt`](docs/evidence/kev-trace-summary.txt) (3,543 decoded kernel events from `qnx-cits-fault-recovery.kev`) |
| **Native QNX IPC, unified dispatch reactor, zero-heap safety core** | [`include/cits/ipc_contract.hpp`](include/cits/ipc_contract.hpp) (96B CRC-32C struct) · [`src/domain/advisor_fsm.cpp`](src/domain/advisor_fsm.cpp) · [`tests/unit/test_zero_alloc.cpp`](tests/unit/test_zero_alloc.cpp) (`0` allocs across 10,000 ingests) |
| **Single-reactor QNX supervisor (`PROCMGR_EVENT_PROCESS_DEATH` + race-free epoch sync)** | [`src/supervisor/main.cpp`](src/supervisor/main.cpp) · 11 ms `SIGSEGV` recovery & 250 ms hang detection in `slog2info` |
| **Clean `riebl/vanetza` v26.09 QNX 8.0 port (113/116 GTests + `x86_64` & `aarch64le`)** | [`patches/vanetza/0001-qnx8-support.patch`](patches/vanetza/0001-qnx8-support.patch) · [`docs/evidence/aarch64le-crossbuild.txt`](docs/evidence/aarch64le-crossbuild.txt) (all 6 ARM64 Pi 4/5 ELFs) |
| **Real Wireshark ETSI `0x8947` `.pcap` capture** | [`docs/evidence/qnx-cits-etsi-capture.pcap`](docs/evidence/qnx-cits-etsi-capture.pcap) (78 real GeoNetworking / BTP / UPER frames, exportable directly from Workbench UI) |
| **Zero-setup 3D Interactive Replay & Web Codelab (GitHub Pages)** | [`docs/index.html`](docs/index.html) (6 recorded QNX 8.0 chapters + Three.js 3D Chase/Orbit/Top views) · [`docs/codelab/index.html`](docs/codelab/index.html) · [`docs/CODELAB.md`](docs/CODELAB.md) |

---

## Architecture (4 Isolated QNX Processes + Independent Linux Peer)

```text
WSL2 LINUX HOST (Zero Safety Authority)
  [Unmodified Linux Vanetza Peer] ──(UDP :8947 / :8948)──┐   ┌──(Read-only JSON :9100)── [Cockpit HUD :8080]
                                                         ▼   │
QNX OS 8.0 GUEST (QEMU x86_64 · Immutable Compiled secpol: 0xdd3c6e18)
  [1] cits-parser   (uid 2002 · secpol: cits_parser_t · -N 2048K)
      • POSIX recvmsg() + MSG_TRUNC check + riebl/vanetza CAM & DENM decode
      • DENIED: disk (/data -> EPERM), /dev/cits/ctl (EACCES), /dev/cits/ego (EACCES), spawn (EPERM)
         │  Authenticated devctl() on /dev/cits/ingest (96B fixed-point struct + CRC-32C)
         ▼
  [2] cits-advisor  (uid 2003 · SCHED_FIFO 30 · secpol: cits_advisor_t)
      • Single-threaded QNX dispatch_create_channel() (_NTO_CHF_FIXED_PRIORITY|DISCONNECT|UNBLOCK)
      • 50 Hz monotonic pulse timer · ZERO heap allocs · per-tick flood cap (16/tick -> EBUSY)
      • Mounts /dev/cits/{state,stations,metrics,ingest,ctl,ego} via secpol_resmgr_attach()
      • Locks out PROCMGR_AID_PATHSPACE · DENIED all network sockets (socket() -> EPERM)
         ▲                                               │ O_RDONLY /dev/cits/*
         │ Authenticated /dev/cits/ctl (UID 2001)        ▼
  [3] cits-supervisor (uid 2001 · FIFO 25)       [4] cits-telemetry (uid 2004)
      • Pulse reactor: PROCMGR_EVENT_PROCESS_DEATH   • Read-only /dev/cits/* -> HTTP JSON :9100
        + non-blocking waitpid(WNOHANG)              • DENIED: disk, spawn, safety writes
      • Race-free: kill -> reap -> ACK epoch N+1 -> posix_spawn() with secpol type
      • Backoff + 5-crash/10s crash-storm lockout

  [A/B Baseline]: cits-baseline-monolith (identical decoder + AdvisorEngine in 1 process on :8948/:9101)
```

---

## Honesty Boundary (What This Prototype Does & Does Not Claim)

- **Driver advisory only:** Outputs hazard advisories (`CLEAR_NOMINAL`, `ROADWORKS`, `CAUTION`, `EMERGENCY_VEHICLE`, `BRAKE_ADVISORY`, `UNKNOWN_DEGRADED`) — **never** automatic braking/steering and **not** ISO 26262 certified software.
- **Transport in QEMU:** Standard ETSI EN 302 637-2 (CAM) and EN 302 637-3 (DENM) + GeoNetworking + BTP-B binary packets carried in Vanetza's UDP wire framing (no 5.9 GHz ITS-G5 RF transceiver). We claim **protocol interoperability and microkernel fault/security isolation**, **not** radio range or bare-metal WCET.
- **Controlled fault injection:** Opt-in `--allow-fault-inject` triggers (`CITS_INJECT_SIGSEGV`, `CITS_INJECT_HANG`) are explicitly labelled **crash/hang injection** in `slog2` and docs — never misrepresented as zero-day discoveries.
- **Trust boundary:** In unsigned test profile mode (`UnsignedTestProfile`), microkernel isolation proves **crash/hang containment, OS privilege confinement (`EPERM`/`EACCES`), flood protection, and kinematic plausibility validation** — not cryptographic authentication of a compromised parser.
- **No discontinued QNX 8.0 APIs:** Uses **zero** Adaptive Partitioning (`APS`, discontinued in QNX 8.0), **zero** deprecated `__QNXNTO__`, and **zero** `mlockall()` no-ops.

---

## Build & Run Instructions

| Item | Verified Environment |
|---|---|
| **QNX Version** | QNX OS 8.0.0 (`2026/10/30`), QNX SDP `8.0.0.00141` (free QNX Everywhere non-commercial license) |
| **Target** | QEMU 8.2.2 `qemu-system-x86_64` (KVM hardware virtualization; also works under TCG without `--enable-kvm`) |
| **Toolchain** | `qcc` / `q++` 12.2.0 (`gcc_ntox86_64_gpp`, `-std=c++20 -D_QNX_SOURCE`), CMake 3.28, Ninja, `secpolcompile`, `mkqnximage` |
| **Host** | Ubuntu 24.04 LTS (native Linux or Windows 11 WSL2), GCC 13.3, Clang 18 (`clang-tidy`), Catch2 3.4, Python 3.12 |

### 1. Inspect Recorded QNX 8.0 Evidence Immediately (Zero QNX SDP Needed)
```bash
python3 host/scripts/scenario_bridge.py --replay docs/evidence/recorded-session.json
# Open http://127.0.0.1:8080 in your browser (read-only INSPECT mode)
```

### 2. Run Host Safety Verification Suite (ASan + UBSan + 100k Fuzz + Zero-Alloc Tripwire + `clang-tidy`)
```bash
cmake -S . -B build-host-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCITS_ENABLE_SANITIZERS=ON
cmake --build build-host-asan -j && ctest --test-dir build-host-asan --output-on-failure

cmake -S . -B build-host-rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DCITS_ENABLE_SANITIZERS=OFF
cmake --build build-host-rel -j && ctest --test-dir build-host-rel --output-on-failure

clang-tidy -p build-host-rel \
  -checks='-*,bugprone-*,cert-*,performance-*,readability-braces-around-statements,-bugprone-easily-swappable-parameters' \
  --warnings-as-errors='*' src/domain/*.cpp
```

### 3. Build Vanetza + QNX-CITS for QNX OS 8.0 & Boot Enforced `--secpol=secure` QEMU VM
See [`docs/CODELAB.md`](docs/CODELAB.md) for the full Boost 1.83 + Vanetza QNX cross-build commands (takes ~4 minutes on a multi-core Linux/WSL2 host). Once `~/qnx-sysroot/usr` has Boost and patched Vanetza installed:

```bash
source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build-qnx -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/qnx800-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DCITS_BUILD_TESTS=OFF
cmake --build build-qnx -j

# Build the --secpol=secure QNX 8.0 QEMU image, boot it, and run all live L3/L4/L5 checks:
./host/scripts/qnx_vm.sh build-image
./host/scripts/qnx_vm.sh up
./host/scripts/qnx_vm.sh verify

# Launch the interactive Automotive Cockpit HUD:
python3 host/scripts/scenario_bridge.py --host 0.0.0.0 --port 8080
# Open http://127.0.0.1:8080
```
