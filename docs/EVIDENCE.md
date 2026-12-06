# QNX-CITS Machine-Verified Evidence Ledger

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

## 5. Binary & Policy SHA-256 Checksums

Recorded in [`docs/evidence/sha256sums.txt`](evidence/sha256sums.txt):
```text
d355853138d974a29fe373df12dd07f873c7f75b937ce44c476337e5f94b41e6  build-qnx/stage/cits-advisor
e1caac0a5bff9486bec208626299a02cf105b9d4234d6b53c6fb162353a8593e  build-qnx/stage/cits-baseline-monolith
ad5d2b58477c8f9fee813f4a193d14dc93291d8998b40fd07313df5819d25f36  build-qnx/stage/cits-egosim
493b89713b2559fb361d9655fcf2bb9469ebefd8400b758e0b4a9ca8a6c962ea  build-qnx/stage/cits-parser
6c5a4730f4f4984299dbd1eaa8749e65ac80e6f6c7a6be82d1d16418919fee07  build-qnx/stage/cits-supervisor
9b258245555347e7cd9a06cfc53c8c391168bf3c3b44856c797e7a9ba0e88cff  build-qnx/stage/cits-telemetry
e8e6b85cb9a5e83e7728b279b16483e600a96a5f9386e0103b6582486b4d3289  build-qnx/secpol.bin
```
