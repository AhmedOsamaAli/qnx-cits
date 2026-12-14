# QNX-CITS Machine-Verified Evidence Ledger

Unless a section says otherwise, every metric below was captured on **2026-12-14** on the final build (host Ubuntu 24.04 WSL2 + native **QNX OS 8.0.0 x86_64** KVM QEMU with boot-launched immutable compiled `secpol` `0xba52d72d`). Older artifacts are kept and labelled with their capture date and policy revision (`0xd0c05808`, which lacked only the warm-standby uid 2006 in the supervisor's spawn range). Raw logs live in [`docs/evidence/`](evidence/).

---

## 1. Host Safety Verification (ASan + UBSan, Fuzzing, Zero-Alloc, Static Analysis, Bridge Security)

> **Scope honesty:** The checks in Section 1 execute the OS-agnostic C++20 `cits_domain` safety core, Vanetza decoder wrapper, host traffic simulator, and HTTP bridge on Ubuntu 24.04 (also gated automatically on every push in [`.github/workflows/ci.yml`](../.github/workflows/ci.yml)). Live QNX OS 8.0 microkernel execution is verified separately in Sections 2–5.

| Gate | Command / Scope | Verified Result |
|---|---|---|
| **L1 Unit + Recovery + Adversarial Mixed-Signal + 50k-Tick Sim (ASan + UBSan)** | `cits_unit_tests` (GCC 13.3 `-std=c++20 -Werror -fsanitize=address,undefined`; covers kinematics, plausibility, FSM, end-to-end recovery, 8 mixed-signal adversarial attack suites, and 50,000-tick chaotic IDM traffic) | **31/31 test cases (203,145 assertions) PASSED** (0 collisions, 0 false clears, 0 sanitizer errors) |
| **L2 Envelope Bit-Flip & Malformed Fuzzing (ASan + UBSan)** | `cits_fuzz_harness 100000` (host `AdvisorEngine`) | **100,000 / 100,000 iterations PASSED** (`0` bit-flipped envelopes accepted, `0` crashes/UB) |
| **L2 Adversarial Vanetza ASN.1 Decoder Fuzzing + TS 103 097 Verifier (ASan + UBSan)** | `cits_decoder_tests` (5,000 malformed/truncated/adversarial GeoNetworking + BTP + CAM/DENM frames, plus 9 TS 103 097 cases: forged AT, rogue chain, tamper, stale/future, replay incl. `(r, n−s)` malleation, wrong ITS-AID, trailing bytes, and a test showing stock Vanetza accepts the forged AT) | **12/12 test cases (12,085 assertions) PASSED** (0 crashes/leaks/UB; 12/12 deliberate verifier mutations caught) |
| **Zero-Heap-Allocation Tripwire** | `cits_zero_alloc_test` (host `AdvisorEngine` with global `operator new` + `-Wl,--wrap=malloc/calloc/realloc`) | **`ZERO_ALLOC_PASS ticks=1000 ingests=10000 violations=0`** (including 3,000 JSON snapshots) |
| **Static Analysis (`clang-tidy`)** | `bugprone-*,cert-*,performance-*,readability-braces-around-statements --warnings-as-errors='*'` | **0 warnings, 0 errors** across all `src/domain/*.cpp` safety modules |
| **Workbench / Bridge Security Suite** | `python3 -m unittest discover -s tests/host -v` (CSRF, path traversal, single-Ethernet `0x8947` `.pcap`, RLock safety) | **8/8 tests PASSED** |
| **QNX 8.0 Cross-Compilation (`x86_64` + `aarch64le`)** | `q++ -Vgcc_ntox86_64_gpp` & `q++ -Vgcc_ntoaarch64le_gpp` (`-std=c++20 -D_QNX_SOURCE -Werror`) | **7/7 native QNX 8.0 ELFs (incl. `cits-sigbench`) built cleanly on BOTH `x86_64` and `aarch64le`** |

---

## 2. Native QNX OS 8.0 Vanetza Port Verification

- **Guest OS:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`
- **Upstream base:** `riebl/vanetza` commit `12eb84d` (v26.09) + [`riebl/vanetza#342`](https://github.com/riebl/vanetza/pull/342) (`patches/vanetza/0001-qnx8-support.patch`) + [`qnx-ports/build-files#365`](https://github.com/qnx-ports/build-files/pull/365) (`ports/vanetza/`, real `make install` verified for both `x86_64` and `aarch64le`)
- **QNX 8.0 Native GTest Suite (raw transcript in [`docs/evidence/vanetza-qnx8-gtests.txt`](evidence/vanetza-qnx8-gtests.txt)):** **116 / 117 passed** directly inside QNX 8.0 QEMU (including portable POSIX `IoVector` in `libvanetza_net.a`, OpenSSL PEM/DER key loading in `GTest_Persistence`, and PKCS#8 DER round-trip in `GTest_PersistenceV2` — **100% parity with Linux under `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`**; the sole remaining failure is `GTest_CamFunctions` geodetic tolerance without GeographicLib, identical to Linux).
- **Linux Zero-Regression Check:** **116 / 116** `ctest` tests passing (`-E CamFunctions`) on Ubuntu 24.04.

---

## 3. L4 Immutable `secpol` Security Proofs (Captured Live on Policy `0xba52d72d`)

Raw sources: [`docs/evidence/live-qnx-verification.txt`](evidence/live-qnx-verification.txt) & [`docs/evidence/adversarial-full-audit.txt`](evidence/adversarial-full-audit.txt) (the audit was captured 2026-12-12 on `0xd0c05808`)

- **Active Policy:** `policy id:ba52d72d (immutable)` (boot-time launch via `post_start.custom`, derived runtime types `cits_advisor_t__run` and `cits_parser_t__run`, bounded `spawn_setuid:2002-2004,2006` where 2006 is the warm-standby parser until it is woken, `cits_monolith_t` isolation)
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

## 4. L3 Cross-OS Interop & L5 Live A/B Fault Containment (Captured Live on QNX 8.0 · `0xba52d72d`)

Raw source: [`docs/evidence/live-qnx-verification.txt`](evidence/live-qnx-verification.txt) (`2026-12-14T21:14:02Z`)

| Test Scenario | `QNX-CITS` (4-Process `secpol` Microkernel + Warm Standby) | `cits-baseline-monolith` (Same Code, 1 Process) |
|---|---|---|
| **L3.1 Normal Cruise CAM (90 km/h + live `nearest_*` kinematics)** | `NOMINAL` · `CLEAR_NOMINAL` · Stop `89.6 m` · `nearest_distance_m=180.1 m` | `NOMINAL` · `CLEAR_NOMINAL` |
| **L3.2 ETSI DENM EEBL (Cause 99/1, 60 m)** | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` · `25.0 m/s` | `BRAKE_ADVISORY` · `60.0 m` · `TTC 2.40 s` |
| **L5.1 Simultaneous `SIGSEGV` Crash Injection** | **ALIVE (`advisor_gen=1`, ticks `1887 -> 1908`, `0` missed deadlines)** · Epoch `1 -> 2 -> 3`, warm standby (PID `372760`) woken **89 µs** after the death notice, **`0.61 ms`** advisor-measured recovery to its first frame; the kernel delivered the death notice 1 ms after the fault (`slog2` `21:14:03.753 -> .754`) | **`DEAD_SIGSEGV_CONFIRMED` (exit 139, HTTP :9101 refused + absent from QNX `pidin`)** |
| **L5.2 DENM `ActionID` Cancel + Ambulance Approaching** | `hazards_cancelled=1` · `EMERGENCY_VEHICLE` (`111.2 m`, `closing 7.0 m/s`, `TTC 15.88 s`) | Dead |
| **L5.3 Parser Hang Injection (250 ms Watchdog)** | Advisor flagged the hung parser, supervisor `SIGKILL` reaped it in **1.9 ms**, fenced Epoch `3 -> 4 -> 5` and woke the next standby (`135.42 ms` recovery, which includes the 100 ms backoff for a second fault within 10 s) | Dead |
| **L5.4 10× Malformed ASN.1 + 40× Distant Sybil Flood** | `stations_count` capped at **32** (zero heap growth); close hazard `#42009` (`66.7 m`, `TTC 3.34 s`) **preserved** (`BRAKE_ADVISORY`) | Dead |
| **50 Hz `cits-advisor` Tick Jitter (`[L0]`/`[L7]`, QEMU KVM)** | **`0` missed deadlines** before traffic and across all 591 ticks of traffic, faults, signature probes and the bench; `max_tick_jitter_us = 3,547` since boot (`20,000 µs` period; virtualized timing, not bare-metal WCET) | Dead |

### 4.1 Signed V2X Under `--require-signed` (`[L6.1]`, `[L6.2]`)

- **Nine attack probes, each from its own station ID, plus a signed control CAM:** none of the eight rejected stations reaches the advisor, the control CAM and the genuine first copy of the replayed CAM are tracked, and the parser's `SIG_STATS` counts each probe under its own reason: `bad_signature=1 bad_chain=1 untrusted_issuer=1 cert_not_valid=1 aid_port_mismatch=1 stale=1 future=1 replay=1 unsigned_dropped=3`.
- **On-target cost (`cits-sigbench`, 2,000 frames per case, every frame matched its expected verdict):** full verify + decode `64.7 µs` p50 with the certificate attached and `64.2 µs` with a digest signer (p99 `≤ 124.8 µs`), against `165.6 µs` p50 for stock Vanetza's `verify_digest` alone. Rejecting a replay, tamper or forged AT costs `58.6–65.1 µs` p50; an unsigned CAM is dropped in `0.2 µs`.

### 4.2 Successor Isolation (`[L6.3]`)

- The supervisor reports `warm_standby=1 standby_uid=2006`. One second after it starts, each live parser (uid 2002, `cits_parser_t__run`, the position a compromised parser would hold) scans `/proc`: it sees the uid-2006 standby (`standbys=1`) yet can open **0** other address spaces for writing and signal **0** other processes (`as_rw_open=0 signalable=0`, both parser instances in the run).

---

## 5. Additional Deep-Verification Evidence (Final Build · Policy `0xba52d72d` Unless Noted)

### 5.1 30-Second CPU-Saturation Soak With a Crash and a Hang Under Load
Raw log: [`docs/evidence/stress-soak-qnx8.txt`](evidence/stress-soak-qnx8.txt) · reproducible with [`host/scripts/soak.sh`](../host/scripts/soak.sh):
- Four busy-spin threads (`cits-egosim --cpu-hog 4 30`, 54,093,313 iterations) saturate all 4 vCPUs at `SCHED_RR 15` for 30 s while signed EEBL frames keep flowing; one parser `SIGSEGV` is injected at ~8 s and one parser hang at ~20 s.
  - **`cits-advisor` (`SCHED_FIFO 30`)**: **1,516 50 Hz ticks over 30,317 ms (1,515.8 expected, `ratio = 1.0001`)**, 0 ticks over the 5 ms budget, worst tick 4.53 ms since boot, and **`BRAKE_ADVISORY` held throughout**.
  - **Recovery under load:** the crash was recovered in **0.60 ms** and the hang in **5.24 ms**, with exactly two faults counted (no crash-storm lockout).
  - **Configuration that made this possible (both found by this soak):** the parser's crash handler exits at once instead of taking the default crash-signal path, which goes through the core-dump service; under this load that path kept the dead parser, and its UDP port, alive until the load ended. And the ego-pose feed runs at `SCHED_RR 22`, so the advisor's own-vehicle input is not starved.
- Earlier soak (2026-12-08, policy `0xd0c05808`, no faults injected, ego feed at default priority): `1,621 / 1,621` ticks with `170` ticks over 5 ms (worst `15.55 ms`); the file is in git history.

### 5.2 Native QNX `tracelogger` `.kev` Kernel Trace
- Binary capture: [`docs/evidence/qnx-cits-fault-recovery.kev`](evidence/qnx-cits-fault-recovery.kev) (captured 2026-12-08 via `/proc/boot/tracelogger -n 1 -s 2` on `procnto-smp-instr` during live EEBL + `SIGSEGV` crash recovery, on the earlier cold-restart build under policy `0xd0c05808`).
- Decoded summary via QNX SDP `traceprinter`: [`docs/evidence/kev-trace-summary.txt`](evidence/kev-trace-summary.txt) (**3,125 decoded kernel trace events**, `111` `cits-*` / signal / process lifecycle events).

### 5.3 Wireshark-Openable ETSI GeoNetworking (`0x8947`) `.pcap` Capture (Single Ethernet II Header)
- File: [`docs/evidence/qnx-cits-etsi-capture.pcap`](evidence/qnx-cits-etsi-capture.pcap) (**`29,501 bytes`, 256 real Vanetza GeoNetworking / BTP-B / ASN.1 UPER CAM & DENM frames**, `LINKTYPE_ETHERNET = 1`, single Ethernet II header with EtherType `0x8947` at offset 12..14 and GeoNetworking BasicHeader at byte 14). Exportable live from the Workbench `ETSI ASN.1 Trace` tab (`GET /api/export/pcap`).

### 5.4 Portable ARM64 (`aarch64le` — Raspberry Pi 4/5) Full-Stack Cross-Build
Raw proof: [`docs/evidence/aarch64le-crossbuild.txt`](evidence/aarch64le-crossbuild.txt):
- Cross-compiled Boost 1.83 (`date_time`, `system`), `riebl/vanetza` v26.09, and **all 7 native QNX-CITS binaries** with `cmake/qnx800-aarch64le.cmake` (`q++ -Vgcc_ntoaarch64le_gpp -std=c++20 -D_QNX_SOURCE`):
  - `cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith`, `cits-sigbench` — all verified `ELF 64-bit LSB pie executable, ARM aarch64, interpreter /usr/lib/ldqnx-64.so.2`; `cits-parser` links QNX's `libcrypto.so.3` for the TS 103 097 verifier.

### 5.5 Live 200-Fault Recovery Campaigns: Warm Standby vs Cold-Restart Control Arm (Policy `0xba52d72d`) & `--secpol=no` Control Arm
Raw transcripts: [`docs/evidence/fault-campaign-qnx8.txt`](evidence/fault-campaign-qnx8.txt) (warm standby, shipped default) · [`docs/evidence/fault-campaign-qnx8-cold-control.txt`](evidence/fault-campaign-qnx8-cold-control.txt) (same binaries booted with `--no-standby`, built by `CITS_NO_STANDBY=1 qnx_vm.sh build-image`) · [`docs/evidence/secpol-control-arm.txt`](evidence/secpol-control-arm.txt) · Judge route: [`docs/CLAIMS_INDEX.md`](CLAIMS_INDEX.md) · Reproducible harnesses: [`host/scripts/fault_campaign.py`](../host/scripts/fault_campaign.py), [`host/scripts/verify_claims.py`](../host/scripts/verify_claims.py)
- **Scientific `secpol` necessity control arm (captured 2026-12-12, `--secpol=no` vs `0xd0c05808`):** Using the identical stripped QNX 8.0 ELFs on a `--secpol=no` (`policy id:0`) boot image, SSH `root` (`uid=0`) succeeds at hijacking `/dev/cits/ingest` (`rc=0, errno=0`) and both `cits-advisor` (`uid=2003`) and `cits-egosim` (`uid=2005`) open `AF_INET` UDP sockets (`rc=3, errno=0`). Under the immutable policy all three are denied inside `procnto` with `errno=1 (Operation not permitted)`; the enforced side is re-proven on `0xba52d72d` in Section 3.
- **Each arm: 200 real fault injections** (`30×` isolated `SIGSEGV`, `10×` isolated `250 ms` hang `SIGKILL`, and `32×` rapid-fire 5-crash storm lockouts + 8 s automatic self-heals = `160` crashes) on live QNX OS 8.0 with signed traffic, while holding an active ETSI DENM EEBL hazard (`BRAKE_ADVISORY`). The headers record the parser and supervisor configuration of each arm.

| Same build, same evening | Warm standby (shipped) | Cold restart (control arm) |
|---|---|---|
| Isolated `SIGSEGV` recovery (30) | `min 0.62 / median 1.18 / p95 2.34 / p99 2.44 / max 2.46 ms` | `min 15.29 / median 24.34 / p95 28.20 / p99 33.02 / max 34.80 ms` |
| Isolated hang `SIGKILL` recovery (10) | `min 11.68 / median 14.04 / max 16.03 ms` | `min 34.66 / median 36.82 / max 57.46 ms` |
| Storm cycles (5 crashes in 10 s -> lockout -> heal) | `32/32`, heal median `8.13 s` | `32/32`, heal median `8.10 s` |
| Advisor uptime · false `CLEAR` | `100%` (`gen 1 -> 1`) · `0` | `100%` (`gen 1 -> 1`) · `0` |
| 50 Hz ticks · missed (>5 ms) · worst tick | `35,936` · `4` · `8.52 ms` | `36,072` · `2` · `6.67 ms` |

- **Conditions:** both arms ran back-to-back in one session on the same laptop, on battery power with the display held awake. Absolute latencies move with host power state and load; running both arms in one session is what isolates the standby's effect.
- **How recovery is measured:** by the advisor, from the supervisor's death notice (or the advisor's own hang flag) to the first frame of the new parser epoch. The kernel adds about 1 ms between the fault and the death notice (Section 4). Hang recovery is dominated by the gap between the advisor's 50 Hz hang flag and the supervisor's 20 ms poll.
- **Backoff ladder (both arms):** the 1st fault in a 10 s window respawns at once, then `100 / 250 / 500 ms`, and the 5th fault enters `DEGRADED_LOCKED_OUT` (holding `BRAKE_ADVISORY`) for an 8 s cooldown before a clean restart.

---

## 6. Evidence & Artifact SHA-256 Checksums

All 12 evidence artifacts are hash-locked in [`docs/evidence/sha256sums.txt`](evidence/sha256sums.txt) and verified automatically in `<1 s` via `python3 host/scripts/verify_claims.py` (enforced on every push in `.github/workflows/ci.yml`).
