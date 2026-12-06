# QNX-CITS Machine-Verified Evidence Ledge

All metrics, transcripts, and checksums below were captured directly from real test executions on **2026-12-06** (host Ubuntu 24.04 WSL2 + native **QNX OS 8.0.0 x86_64** KVM QEMU with immutable compiled `secpol`). Raw logs live in [`docs/evidence/`](evidence/).

---

## 1. Host Safety Verification (L1 Unit, L2 Fuzz, Zero-Alloc, Static Analysis)

| Gate | Command / Config | Verified Result |
|---|---|---|
| **L1 Unit Tests (ASan + UBSan)** | GCC 13.3 `-std=c++20 -fno-exceptions -fno-rtti -Werror -fsanitize=address,undefined` | **15/15 test cases (147/147 assertions) PASSED** (0 sanitizer errors) |
| **L2 Malformed & Bit-Flip Fuzzing** | `cits_fuzz_harness 100000` under ASan + UBSan | **100,000 / 100,000 iterations PASSED** (`0` bit-flipped envelopes accepted, `0` crashes/UB) |
| **Zero-Heap-Allocation Tripwire** | `cits_zero_alloc_test` (global `operator new` + `-Wl,--wrap=malloc/calloc/realloc`) | **`ZERO_ALLOC_PASS ticks=1000 ingests=10000 violations=0`** (including 3,000 JSON snapshots!) |
| **Static Analysis (`clang-tidy`)** | `bugprone-*,cert-*,performance-*,readability-braces-around-statements --warnings-as-errors='*'` | **0 warnings, 0 errors** in all `src/domain/*.cpp` safety modules |
| **QNX 8.0 Cross-Compilation** | `q++ -Vgcc_ntox86_64_gpp -std=c++20 -D_QNX_SOURCE -Werror` (all 6 binaries) | **6/6 native QNX 8.0 ELF executables built cleanly** (0 errors) |

---

## 2. Native QNX OS 8.0 Vanetza Port Verification

- **Guest OS:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`
- **Upstream base:** `riebl/vanetza` commit `12eb84d` (v26.09) + [`patches/vanetza/0001-qnx8-support.patch`](../patches/vanetza/0001-qnx8-support.patch)
- **QNX 8.0 Native GTest Suite:** **113 / 116 passed** directly inside QNX 8.0 QEMU (`GTest_Persistence` and `GTest_PersistenceV2` failed only because host `.pem`/`.der` fixture paths weren't copied to the guest; `GTest_CamFunctions` failed identically to Linux when built with `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`).

---

## 3. L4 Immutable `secpol` Security Proofs (Captured Live on QNX 8.0)

Raw source: [`docs/evidence/live-qnx-verification.txt`](evidence/live-qnx-verification.txt)

- **Active Policy:** `policy id:dd3c6e18 (immutable)`
- **`secpol_resmgr_attach()` Mount Verification (`perms_set=1` on all 6 nodes in `slog2info`):**
  ```text
  crw-rw----  1 2001 2001 ctl       (cits_supervisor_t only)
  c-w-rw----+ 1 2005 2005 ego       (cits_ego_sim_t + root ACL)
  c-w--w----  1 2002 2002 ingest    (cits_parser_t only)
  cr--r--r--  1 2003 2003 metrics   (read-only)
  cr--r--r--  1 2003 2003 state     (read-only)
  cr--r--r--  1 2003 2003 stations  (read-only)
  ```
- **Live Breakout Probes (5 / 5 Blocked by QNX 8.0 Microkernel):**

| Process & Security Type | Forbidden Operation Attempted | Verified QNX 8.0 Kernel Verdict |
|---|---|---|
| `cits-advisor` (`cits_advisor_t`, `uid=2003`) | `socket(AF_INET, SOCK_DGRAM, 0)` | **`rc=-1 errno=1 (Operation not permitted)`** |
| `cits-parser` (`cits_parser_t`, `uid=2002`) | `open("/data/pwn_probe", O_CREAT\|O_WRONLY)` | **`rc=-1 errno=1 (Operation not permitted)`** |
| `cits-parser` (`cits_parser_t`, `uid=2002`) | `open("/dev/cits/ctl", O_RDWR)` | **`rc=-1 errno=13 (Permission denied)`** |
| `cits-parser` (`cits_parser_t`, `uid=2002`) | `open("/dev/cits/ego", O_WRONLY)` | **`rc=-1 errno=13 (Permission denied)`** |
| `cits-parser` (`cits_parser_t`, `uid=2002`) | `posix_spawn("/proc/boot/ksh", ...)` | **`rc=1 (Operation not permitted)`** |

---

## 4. L3 Cross-OS Interop & L5 Live A/B Fault Containment (Captured Live on QNX 8.0)

| Test Scenario | `QNX-CITS` (4-Process `secpol` Microkernel) | `cits-baseline-monolith` (Same Code, 1 Process) |
|---|---|---|
| **L3.1 Normal Cruise CAM (180 m, 90 km/h)** | `NOMINAL` · `CLEAR_NOMINAL` · Stop `89.6 m` | `NOMINAL` · `CLEAR_NOMINAL` |
| **L3.2 ETSI DENM EEBL (Cause 99/1, 60 m)** | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` · `25.0 m/s` | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` |
| **L5.1 Simultaneous `SIGSEGV` Crash Injection** | **ALIVE (`advisor_gen=1`, 0 missed heartbeats)** · Parser PID `733211 -> 901122`, Epoch `1 -> 2 -> 3`, **11 ms end-to-end recovery** (`14:04:26.405` -> `14:04:26.416`) | **`DEAD_SIGSEGV_CONFIRMED` (exit 139, HTTP :9101 unreachable, 0 heartbeat)** |
| **L5.2 DENM `ActionID` Cancel + Ambulance Behind** | `hazards_cancelled=1` · `EMERGENCY_VEHICLE` (`111.2 m`, `closing 7.0 m/s`, `TTC 15.88 s`) | Dead |
| **L5.3 Parser Hang Injection (250 ms Watchdog)** | Advisor flagged hung parser at `293 ms` -> Supervisor issued `SIGKILL` (`sig=9`), fenced Epoch `3 -> 4 -> 5`, respawned PID `905218` cleanly | Dead |
| **L5.4 10× Malformed ASN.1 + 40× Distant Sybil Flood** | `stations_count` capped at **32** (zero heap growth); close hazard `#42009` (`66.7 m`, `TTC 3.34 s`) **preserved** (`BRAKE_ADVISORY`) | Dead |
| **50 Hz `cits-advisor` Tick Jitter (QEMU KVM)** | `max_tick_jitter_us = 802 µs` across 279 ticks (`20,000 µs` period; QEMU virtualized timing, not bare-metal WCET) | Dead |

---

## 5. Additional Deep-Verification Evidence (Stress Soak, `.kev` Trace, Anti-Impostor `secpol`, Wireshark `.pcap`, ARM64)

### 5.1 Anti-Impostor `secpol` Probe #6 (Even `root` Blocked from Hijacking `/dev/cits/ingest`)
Raw log: [`docs/evidence/stress-soak-qnx8.txt`](evidence/stress-soak-qnx8.txt) (`policy id:d36587ca (immutable)`):
- **`root` (`uid=0`, `user_root_t`)** calling `resmgr_attach("/dev/cits/ingest")`: **`rc=-1 errno=1 (Operation not permitted)`**
- **`cits_parser_t`** calling `resmgr_attach("/dev/cits/ingest")`: **`rc=-1 errno=1 (Operation not permitted)`**
- Enforced at kernel `procnto` level via `allow_attach cits_advisor_t { /dev/cits/* }` — no process (not even UID 0) can impersonate the safety airlock during a restart.

### 5.2 30-Second 4-vCPU `SCHED_RR(15)` CPU-Hog Stress Soak + Circuit Breaker Proof
Raw log: [`docs/evidence/stress-soak-qnx8.txt`](evidence/stress-soak-qnx8.txt):
- Ran 4 busy-spin threads (`cits-egosim --cpu-hog 4 30`, **45,600,469 iterations**) saturating all 4 vCPUs at priority 15 alongside live Linux Vanetza EEBL frames and 3 injected `SIGSEGV` crashes:
  - **`cits-advisor` (`SCHED_FIFO 30`)**: **`1,563 / 1,563` 50 Hz ticks across `31,260 ms` (`ratio = 1.0000` — zero missed deadlines)**, `max_tick_jitter_us = 1,185 µs` (`1.185 ms`).
  - **Fail-safe circuit breaker verified under parser starvation**: When priority-15 hogs starved priority-12 `cits-parser` for &gt;250 ms repeatedly, `cits-supervisor` cleanly triggered its 5-fault/10s lockout and transitioned the advisory to `UNKNOWN_DEGRADED` (`DEGRADED_LOCKED_OUT`) instead of emitting a false `CLEAR`.

### 5.3 Native QNX `tracelogger` `.kev` Kernel Trace
- Binary capture: [`docs/evidence/qnx-cits-fault-recovery.kev`](evidence/qnx-cits-fault-recovery.kev) (`58 KB`, captured via `/proc/boot/tracelogger -n 1 -s 2` on `procnto-smp-instr` during live EEBL + `SIGSEGV` crash recovery).
- Decoded summary via QNX SDP `traceprinter`: [`docs/evidence/kev-trace-summary.txt`](evidence/kev-trace-summary.txt) (**3,543 kernel events**: `THREAD: 1,517`, `KER_CALL: 313`, `KER_EXIT: 300`, `COMM: 188`, `PROCESS: 141`, `INTERRUPT: 87`).

### 5.4 Wireshark-Openable ETSI GeoNetworking (`0x8947`) `.pcap` Capture
- File: [`docs/evidence/qnx-cits-etsi-capture.pcap`](evidence/qnx-cits-etsi-capture.pcap) (`10,289 bytes`, **78 real Vanetza GeoNetworking / BTP-B / ASN.1 UPER CAM & DENM frames**, `LINKTYPE_ETHERNET = 1`, EtherType `0x8947`). Exportable live from the Workbench `ETSI ASN.1 Trace` tab (`GET /api/export/pcap`).

### 5.5 Portable ARM64 (`aarch64le` — Raspberry Pi 4/5) Full-Stack Cross-Build
Raw proof: [`docs/evidence/aarch64le-crossbuild.txt`](evidence/aarch64le-crossbuild.txt):
- Cross-compiled Boost 1.83 (`date_time`, `system`), `riebl/vanetza` v26.09, and **all 6 native QNX-CITS binaries** with `cmake/qnx800-aarch64le.cmake` (`q++ -Vgcc_ntoaarch64le_gpp -std=c++20 -D_QNX_SOURCE`):
  - `cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith` — all verified `ELF 64-bit LSB pie executable, ARM aarch64, interpreter /usr/lib/ldqnx-64.so.2`.

---

## 6. Evidence & Artifact SHA-256 Checksums

All evidence files are hash-locked in [`docs/evidence/sha256sums.txt`](evidence/sha256sums.txt) (`cd docs/evidence && sha256sum -c sha256sums.txt`).
