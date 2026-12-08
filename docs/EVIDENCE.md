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
- **Upstream base:** `riebl/vanetza` commit `12eb84d` (v26.09) + [`patches/vanetza/0001-qnx8-support.patch`](../patches/vanetza/0001-qnx8-support.patch) + [`ports/vanetza/`](../ports/vanetza/)
- **QNX 8.0 Native GTest Suite (raw transcript in [`docs/evidence/vanetza-qnx8-gtests.txt`](evidence/vanetza-qnx8-gtests.txt)):** **114 / 117 passed** directly inside QNX 8.0 QEMU (including portable POSIX `IoVector` in `libvanetza_net.a`; `GTest_Persistence` and `GTest_PersistenceV2` fail only because host `.pem`/`.der` fixture paths are not copied onto the guest; `GTest_CamFunctions` matches the Linux `-DVANETZA_WITH_GEOGRAPHICLIB=OFF` tolerance result).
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

## 5. Additional Deep-Verification Evidence (Unified Build · Policy `0xd0c05808`)

### 5.1 30-Second 4-vCPU `SCHED_RR(15)` CPU-Hog Stress Soak + Transparent Per-Tick Deadline Telemetry
Raw log: [`docs/evidence/stress-soak-qnx8.txt`](evidence/stress-soak-qnx8.txt) (`policy id:d0c05808 (immutable)`):
- Ran 4 busy-spin threads (`cits-egosim --cpu-hog 4 30`, **31,271,679 iterations**) saturating all 4 vCPUs at priority 15 alongside live Linux Vanetza EEBL frames:
  - **`cits-advisor` (`SCHED_FIFO 30`)**: **`1,621 / 1,621` 50 Hz ticks across `32,421 ms` (`ratio = 1.0000`)**, remained **`health=NOMINAL` / `advisory=BRAKE_ADVISORY`** throughout (zero starvation lockout thanks to dedicated heartbeat admission slot).
  - **Honest virtualized timing disclosure:** Under nested Windows 11 WSL2 + KVM virtualization with 100% 4-vCPU saturation, `max_tick_jitter_us = 15,550 µs` (`15.55 ms`, below the 20 ms period) and `170` individual ticks exceeded the strict `5 ms` soft jitter threshold due to host OS preemption. Under normal multi-scenario traffic (`docs/demo/recorded-timeline.json`), **`missed_deadlines = 0`** and **`max_tick_jitter_us = 2,453 µs` (`2.45 ms`)**. We report QEMU KVM virtualization jitter transparently and do **not** claim bare-metal WCET.

### 5.2 Native QNX `tracelogger` `.kev` Kernel Trace
- Binary capture: [`docs/evidence/qnx-cits-fault-recovery.kev`](evidence/qnx-cits-fault-recovery.kev) (captured via `/proc/boot/tracelogger -n 1 -s 2` on `procnto-smp-instr` during live EEBL + `SIGSEGV` crash recovery under policy `0xd0c05808`).
- Decoded summary via QNX SDP `traceprinter`: [`docs/evidence/kev-trace-summary.txt`](evidence/kev-trace-summary.txt) (**3,125 decoded kernel trace events**, `111` `cits-*` / signal / process lifecycle events).

### 5.3 Wireshark-Openable ETSI GeoNetworking (`0x8947`) `.pcap` Capture (Single Ethernet II Header)
- File: [`docs/evidence/qnx-cits-etsi-capture.pcap`](evidence/qnx-cits-etsi-capture.pcap) (**`29,524 bytes`, 256 real Vanetza GeoNetworking / BTP-B / ASN.1 UPER CAM & DENM frames**, `LINKTYPE_ETHERNET = 1`, single Ethernet II header with EtherType `0x8947` at offset 12..14 and GeoNetworking BasicHeader at byte 14). Exportable live from the Workbench `ETSI ASN.1 Trace` tab (`GET /api/export/pcap`).

### 5.4 Portable ARM64 (`aarch64le` — Raspberry Pi 4/5) Full-Stack Cross-Build
Raw proof: [`docs/evidence/aarch64le-crossbuild.txt`](evidence/aarch64le-crossbuild.txt):
- Cross-compiled Boost 1.83 (`date_time`, `system`), `riebl/vanetza` v26.09, and **all 6 native QNX-CITS binaries** with `cmake/qnx800-aarch64le.cmake` (`q++ -Vgcc_ntoaarch64le_gpp -std=c++20 -D_QNX_SOURCE`):
  - `cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith` — all verified `ELF 64-bit LSB pie executable, ARM aarch64, interpreter /usr/lib/ldqnx-64.so.2`.

---

## 6. Evidence & Artifact SHA-256 Checksums

All 9 evidence artifacts from this unified commit are hash-locked in [`docs/evidence/sha256sums.txt`](evidence/sha256sums.txt) (`cd docs/evidence && sha256sum -c sha256sums.txt`).
