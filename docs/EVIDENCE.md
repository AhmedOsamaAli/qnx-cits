# QNX-CITS Machine-Verified Evidence Ledger

All metrics, transcripts, and checksums below were captured directly from real test executions on **2026-12-08** (host Ubuntu 24.04 WSL2 + native **QNX OS 8.0.0 x86_64** KVM QEMU with boot-launched immutable compiled `secpol` `0xd0c05808`). Raw logs live in [`docs/evidence/`](evidence/).

---

## 1. Host Safety Verification (ASan + UBSan, Fuzzing, Zero-Alloc, Static Analysis, Bridge Security)

> **Scope honesty:** The checks in Section 1 execute the OS-agnostic C++20 `cits_domain` safety core, Vanetza decoder wrapper, host traffic simulator, and HTTP bridge on Ubuntu 24.04 (also gated automatically on every push in [`.github/workflows/ci.yml`](../.github/workflows/ci.yml)). Live QNX OS 8.0 microkernel execution is verified separately in Sections 2–5.

| Gate | Command / Scope | Verified Result |
|---|---|---|
| **L1 Unit + Recovery + Adversarial Mixed-Signal + 50k-Tick Sim (ASan + UBSan)** | `cits_unit_tests` (GCC 13.3 `-std=c++20 -Werror -fsanitize=address,undefined`; covers kinematics, plausibility, FSM, end-to-end recovery, 8 mixed-signal adversarial attack suites, and 50,000-tick chaotic IDM traffic) | **31/31 test cases (203,145 assertions) PASSED** (0 collisions, 0 false clears, 0 sanitizer errors) |
| **L2 Envelope Bit-Flip & Malformed Fuzzing (ASan + UBSan)** | `cits_fuzz_harness 100000` (host `AdvisorEngine`) | **100,000 / 100,000 iterations PASSED** (`0` bit-flipped envelopes accepted, `0` crashes/UB) |
| **L2 Adversarial Vanetza ASN.1 Decoder Fuzzing (ASan + UBSan)** | `cits_decoder_tests` (5,000 malformed/truncated/adversarial GeoNetworking + BTP + CAM/DENM frames) | **5,000+ adversarial cases PASSED** (0 crashes/leaks/UB) |
| **Zero-Heap-Allocation Tripwire** | `cits_zero_alloc_test` (host `AdvisorEngine` with global `operator new` + `-Wl,--wrap=malloc/calloc/realloc`) | **`ZERO_ALLOC_PASS ticks=1000 ingests=10000 violations=0`** (including 3,000 JSON snapshots) |
| **Static Analysis (`clang-tidy`)** | `bugprone-*,cert-*,performance-*,readability-braces-around-statements --warnings-as-errors='*'` | **0 warnings, 0 errors** across all `src/domain/*.cpp` safety modules |
| **Workbench / Bridge Security Suite** | `python3 -m unittest discover -s tests/host -v` (CSRF, path traversal, single-Ethernet `0x8947` `.pcap`, RLock safety) | **8/8 tests PASSED** |
| **QNX 8.0 Cross-Compilation (`x86_64` + `aarch64le`)** | `q++ -Vgcc_ntox86_64_gpp` & `q++ -Vgcc_ntoaarch64le_gpp` (`-std=c++20 -D_QNX_SOURCE -Werror`) | **6/6 native QNX 8.0 ELFs built cleanly on BOTH `x86_64` and `aarch64le`** |

---

## 2. Native QNX OS 8.0 Vanetza Port Verification

- **Guest OS:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`
- **Upstream base:** `riebl/vanetza` commit `12eb84d` (v26.09) + [`riebl/vanetza#342`](https://github.com/riebl/vanetza/pull/342) (`patches/vanetza/0001-qnx8-support.patch`) + [`qnx-ports/build-files#365`](https://github.com/qnx-ports/build-files/pull/365) (`ports/vanetza/`, real `make install` verified for both `x86_64` and `aarch64le`)
- **QNX 8.0 Native GTest Suite (raw transcript in [`docs/evidence/vanetza-qnx8-gtests.txt`](evidence/vanetza-qnx8-gtests.txt)):** **116 / 117 passed** directly inside QNX 8.0 QEMU (including portable POSIX `IoVector` in `libvanetza_net.a`, OpenSSL PEM/DER key loading in `GTest_Persistence`, and PKCS#8 DER round-trip in `GTest_PersistenceV2` — **100% parity with Linux under `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`**; the sole remaining failure is `GTest_CamFunctions` geodetic tolerance without GeographicLib, identical to Linux).
- **Linux Zero-Regression Check:** **116 / 116** `ctest` tests passing (`-E CamFunctions`) on Ubuntu 24.04.

---

## 3. L4 Immutable `secpol` Security Proofs (Captured Live on Unified Policy `0xd0c05808`)

Raw sources: [`docs/evidence/live-qnx-verification.txt`](evidence/live-qnx-verification.txt) & [`docs/evidence/adversarial-full-audit.txt`](evidence/adversarial-full-audit.txt)

- **Active Policy:** `policy id:d0c05808 (immutable)` (boot-time launch via `post_start.custom`, derived runtime types `cits_advisor_t__run` and `cits_parser_t__run`, bounded `spawn_setuid:2002-2004`, `cits_monolith_t` isolation)
- **`secpol_resmgr_attach()` Mount Verification (all 6 nodes owned `2003:2003` with POSIX ACLs, `chmod/chown/acl` return `EROFS`):**
  ```text
  crw-rw----+ 1 2003 2003 ctl       (u:2001:rw — cits_supervisor_t only)
  crw-rw----+ 1 2003 2003 ego       (u:2005:w, u:0:rw — cits_ego_sim_t)
  crw--w----+ 1 2003 2003 ingest    (u:2002:w — cits_parser_t only)
  cr--r--r--  1 2003 2003 metrics   (read-only)
  cr--r--r--  1 2003 2003 state     (read-only)
  cr--r--r--  1 2003 2003 stations  (read-only)
  ```
- **Live Breakout & Escalation Probes (All Blocked by QNX 8.0 Microkernel):**

| Process & Security Type | Forbidden Operation Attempted | Verified QNX 8.0 Kernel Verdict |
|---|---|---|
| SSH `root` (`user_root_t`, `uid=0`) | `on -T cits_advisor_t /proc/boot/cits-advisor ...` | **`Operation not permitted`** |
| SSH `root` (`user_root_t`, `uid=0`) | `on -T cits_supervisor_t /proc/boot/cits-supervisor` | **`Operation not permitted`** |
| SSH `root` (`user_root_t`, `uid=0`) | `resmgr_attach("/dev/cits/ingest")` (impostor hijack) | **`rc=-1 errno=1 (Operation not permitted)`** |
| SSH `root` (`user_root_t`, `uid=0`) | `chmod 000 /dev/cits/ingest` | **`Read-only file system (EROFS)`** |
| `cits-advisor` (`cits_advisor_t__run`, `uid=2003`) | `socket(AF_INET, SOCK_DGRAM, 0)` | **`rc=-1 errno=1 (Operation not permitted)`** |
| `cits-parser` (`cits_parser_t__run`, `uid=2002`) | `/data` write, `/dev/cits/ctl`, `/dev/cits/ego`, `posix_spawn("ksh")` | **`EPERM` / `EACCES` (4/4 blocked)** |
| `cits-telemetry` (`cits_telemetry_t`, `uid=2004`) | `/dev/cits/{ingest,ctl,ego}`, `/data`, `posix_spawn("ksh")` | **`EACCES` / `EPERM` (5/5 blocked)** |
| `cits-egosim` (`cits_ego_sim_t`, `uid=2005`) | `socket(AF_INET)`, `/dev/cits/{ingest,ctl}`, `/data` | **`EPERM` / `EACCES` (4/4 blocked)** |

---

## 4. L3 Cross-OS Interop & L5 Live A/B Fault Containment (Captured Live on QNX 8.0 · `0xd0c05808`)

Raw source: [`docs/evidence/live-qnx-verification.txt`](evidence/live-qnx-verification.txt) (`2026-12-08T11:48:43Z`)

| Test Scenario | `QNX-CITS` (4-Process `secpol` Microkernel) | `cits-baseline-monolith` (Same Code, 1 Process) |
|---|---|---|
| **L3.1 Normal Cruise CAM (90 km/h + live `nearest_*` kinematics)** | `NOMINAL` · `CLEAR_NOMINAL` · Stop `89.6 m` · `nearest_distance_m=37.5 m` | `NOMINAL` · `CLEAR_NOMINAL` |
| **L3.2 ETSI DENM EEBL (Cause 99/1, 60 m)** | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` · `25.0 m/s` | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` |
| **L5.1 Simultaneous `SIGSEGV` Crash Injection** | **ALIVE (`advisor_gen=1`, ticks `519 -> 542`, `0` missed deadlines)** · Parser PID `372759 -> 892930`, Epoch `1 -> 2 -> 3`, **`2.98 ms` supervisor spawn dispatch**, **`10.94 ms` true end-to-end fault-to-first-valid-frame recovery** (`14 ms` `slog2` wall clock `11:48:44.081 -> 11:48:44.095`) | **`DEAD_SIGSEGV_CONFIRMED` (exit 139, HTTP :9101 refused + absent from QNX `pidin`)** |
| **L5.2 DENM `ActionID` Cancel + Ambulance Approaching** | `hazards_cancelled=1` · `EMERGENCY_VEHICLE` (`111.2 m`, `closing 7.0 m/s`, `TTC 15.88 s`) | Dead |
| **L5.3 Parser Hang Injection (250 ms Watchdog)** | Advisor flagged hung parser -> Supervisor issued `SIGKILL` (`sig=9`), fenced Epoch `3 -> 4 -> 5`, respawned PID `958466` cleanly (`217.19 ms` post-fault recovery incl. 100 ms backoff) | Dead |
| **L5.4 10× Malformed ASN.1 + 40× Distant Sybil Flood** | `stations_count` capped at **32** (zero heap growth); close hazard `#42009` (`66.7 m`, `TTC 3.34 s`) **preserved** (`BRAKE_ADVISORY`) | Dead |
| **50 Hz `cits-advisor` Tick Jitter (Normal Multi-Scenario Traffic, QEMU KVM)** | `max_tick_jitter_us = 1,474 µs` (`1.47 ms`), **`missed_deadlines = 0`** across 671 ticks (`20,000 µs` period; QEMU virtualized timing, not bare-metal WCET) | Dead |

---

## 5. Additional Deep-Verification Evidence (Unified Build · Policy `0xd0c05808`)

### 5.1 30-Second 4-vCPU `SCHED_RR(15)` CPU-Hog Stress Soak + Transparent Per-Tick Deadline Telemetry
Raw log: [`docs/evidence/stress-soak-qnx8.txt`](evidence/stress-soak-qnx8.txt) (`policy id:d0c05808 (immutable)`):
- Ran 4 busy-spin threads (`cits-egosim --cpu-hog 4 30`, **31,271,679 iterations**) saturating all 4 vCPUs at priority 15 alongside live Linux Vanetza EEBL frames:
  - **`cits-advisor` (`SCHED_FIFO 30`)**: **`1,621 / 1,621` 50 Hz ticks across `32,421 ms` (`ratio = 1.0000`)**, remained **`health=NOMINAL` / `advisory=BRAKE_ADVISORY`** throughout (zero starvation lockout thanks to dedicated heartbeat admission slot).
  - **Honest virtualized timing disclosure:** Under nested Windows 11 WSL2 + KVM virtualization with 100% 4-vCPU saturation, `max_tick_jitter_us = 15,550 µs` (`15.55 ms`, below the 20 ms period) and `170` individual ticks exceeded the strict `5 ms` soft jitter threshold due to host OS preemption. Under normal multi-scenario verification (`docs/evidence/live-qnx-verification.txt`), **`missed_deadlines = 0`** and **`max_tick_jitter_us = 1,474 µs` (`1.47 ms`)**. We report QEMU KVM virtualization jitter transparently and do **not** claim bare-metal WCET.

### 5.2 Native QNX `tracelogger` `.kev` Kernel Trace
- Binary capture: [`docs/evidence/qnx-cits-fault-recovery.kev`](evidence/qnx-cits-fault-recovery.kev) (captured via `/proc/boot/tracelogger -n 1 -s 2` on `procnto-smp-instr` during live EEBL + `SIGSEGV` crash recovery under policy `0xd0c05808`).
- Decoded summary via QNX SDP `traceprinter`: [`docs/evidence/kev-trace-summary.txt`](evidence/kev-trace-summary.txt) (**3,125 decoded kernel trace events**, `111` `cits-*` / signal / process lifecycle events).

### 5.3 Wireshark-Openable ETSI GeoNetworking (`0x8947`) `.pcap` Capture (Single Ethernet II Header)
- File: [`docs/evidence/qnx-cits-etsi-capture.pcap`](evidence/qnx-cits-etsi-capture.pcap) (**`29,501 bytes`, 256 real Vanetza GeoNetworking / BTP-B / ASN.1 UPER CAM & DENM frames**, `LINKTYPE_ETHERNET = 1`, single Ethernet II header with EtherType `0x8947` at offset 12..14 and GeoNetworking BasicHeader at byte 14). Exportable live from the Workbench `ETSI ASN.1 Trace` tab (`GET /api/export/pcap`).

### 5.4 Portable ARM64 (`aarch64le` — Raspberry Pi 4/5) Full-Stack Cross-Build
Raw proof: [`docs/evidence/aarch64le-crossbuild.txt`](evidence/aarch64le-crossbuild.txt):
- Cross-compiled Boost 1.83 (`date_time`, `system`), `riebl/vanetza` v26.09, and **all 6 native QNX-CITS binaries** with `cmake/qnx800-aarch64le.cmake` (`q++ -Vgcc_ntoaarch64le_gpp -std=c++20 -D_QNX_SOURCE`):
  - `cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith` — all verified `ELF 64-bit LSB pie executable, ARM aarch64, interpreter /usr/lib/ldqnx-64.so.2`.

### 5.5 Live 200-Fault Statistical Recovery Campaign (Policy `0xd0c05808`) & `--secpol=no` Control Arm
Raw transcripts: [`docs/evidence/fault-campaign-qnx8.txt`](evidence/fault-campaign-qnx8.txt) · [`docs/evidence/secpol-control-arm.txt`](evidence/secpol-control-arm.txt) · Judge route: [`docs/CLAIMS_INDEX.md`](CLAIMS_INDEX.md) · Reproducible harnesses: [`host/scripts/fault_campaign.py`](../host/scripts/fault_campaign.py), [`host/scripts/verify_claims.py`](../host/scripts/verify_claims.py)
- **Scientific `secpol` necessity control arm (`--secpol=no` vs `0xd0c05808`):** Using the identical stripped QNX 8.0 ELFs on a `--secpol=no` (`policy id:0`) boot image, SSH `root` (`uid=0`) succeeds at hijacking `/dev/cits/ingest` (`rc=0, errno=0`) and both `cits-advisor` (`uid=2003`) and `cits-egosim` (`uid=2005`) open `AF_INET` UDP sockets (`rc=3, errno=0`). Under immutable `0xd0c05808`, all three are denied inside `procnto` with `errno=1 (Operation not permitted)`.
- **200 real fault injections** (`30×` isolated fast-path `SIGSEGV`, `10×` isolated `250 ms` hang `SIGKILL`, and `32×` rapid-fire 5-crash storm lockouts + 8 s automatic self-heals = `160` crashes) directly on live QNX OS 8.0 (`policy id:d0c05808`) while holding an active ETSI DENM EEBL hazard (`BRAKE_ADVISORY`):
  - **Advisor continuity:** **100% uptime** (`advisor_gen = 1 -> 1`, **`36,997` consecutive 50 Hz ticks** `496 -> 37,493`), **`99.995%` on-time ticks** (`missed_deadlines = 2` QEMU KVM host-scheduler >5 ms excursions over 12.3 min, `max_tick_jitter_ms = 11.15 ms`), **`false_clear_advisory = 0`**, **401 monotonic epochs**.
  - **Phase 1 (`30/30` isolated fast-path `SIGSEGV`, `0 ms` backoff):** `min = 10.73 ms`, `median = 15.16 ms`, `p95 = 26.75 ms`, `p99 = 32.90 ms`, `max = 34.09 ms`, `mean = 16.49 ms`.
  - **Phase 2 (`10/10` isolated `250 ms` hang `SIGKILL=9`):** `min = 55.48 ms`, `median = 99.40 ms`, `max = 133.27 ms` post-detection recovery.
  - **Phase 3 (`32/32` rapid-fire 5-crash storms = `160` `SIGSEGV`s):** Every cycle traversed the full exponential backoff ladder (`0 / 50 / 100 / 250 / 500 ms`) into `DEGRADED_LOCKED_OUT` (holding `BRAKE_ADVISORY`, `+401–411` uninterrupted 50 Hz ticks during each lockout) and auto-healed cleanly (`median = 7.91 s`, `max = 8.24 s`).

---

## 6. Evidence & Artifact SHA-256 Checksums

All 11 evidence artifacts are hash-locked in [`docs/evidence/sha256sums.txt`](evidence/sha256sums.txt) and verified automatically in `<1 s` via `python3 host/scripts/verify_claims.py` (enforced on every push in `.github/workflows/ci.yml`).
