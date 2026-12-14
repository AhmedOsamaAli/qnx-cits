# QNX-CITS

[![QNX-CITS Safety & Interop CI](https://github.com/AhmedOsamaAli/qnx-cits/actions/workflows/ci.yml/badge.svg)](https://github.com/AhmedOsamaAli/qnx-cits/actions/workflows/ci.yml)

**Crash-Isolated ETSI C-ITS (Car2X / V2X) Safety Advisory Stack on QNX OS 8.0**

> **Overview & Live Links**
> - **Demo Video (1080p60):** **[Watch QNX-CITS Demo on YouTube](https://youtu.be/gYIdFPXP95w)**
> - **Interactive Browser Experience (Zero Setup):** **[Live 3D Workbench Replay](https://ahmedosamaali.github.io/qnx-cits/)** · **[7-Step QNX OS 8.0 Codelab](https://ahmedosamaali.github.io/qnx-cits/codelab/)**
> - **Architectures Verified:** `x86_64` (live QNX OS 8.0 KVM QEMU, immutable `secpol` `0xba52d72d`) + **`aarch64le`** (7/7 Raspberry Pi 4/5 ELFs cross-compiled with Boost 1.83 + Vanetza)
> - **Signed V2X:** every CAM/DENM is signed per **ETSI TS 103 097 (IEEE 1609.2, ECDSA P-256)** with a throwaway test PKI and verified inside the sandboxed QNX parser, which runs `--require-signed`. Live on QNX, 9 attack probes are each rejected for their own reason, and verify plus decode costs **0.064 ms p50** per CAM, less than stock Vanetza's verify step alone (0.166 ms) ([evidence](docs/evidence/live-qnx-verification.txt))
> - **Warm-standby recovery, measured as an A/B:** with the same build on the same day (200 live faults per arm), a pre-verified standby parser replaces a crashed one in **1.18 ms median / 2.46 ms max**, against **24.34 / 34.80 ms** for a cold restart. The standby waits under its own user ID, so the live parser cannot tamper with its successor ([warm](docs/evidence/fault-campaign-qnx8.txt) · [cold](docs/evidence/fault-campaign-qnx8-cold-control.txt))
> - **Upstream Open-Source PRs:** [`riebl/vanetza#342`](https://github.com/riebl/vanetza/pull/342) (3 minimal hunks, **10/10 upstream CI green + SonarQube Quality Gate Passed**, **116/117** native QNX GTests passing — 100% parity with Linux without GeographicLib) · [`qnx-ports/build-files#365`](https://github.com/qnx-ports/build-files/pull/365) (`ports/vanetza/` reviewed by maintainer, `x86_64` + `aarch64le`) · [`qnx/codelabs#127`](https://github.com/qnx/codelabs/pull/127) (official QNX Codelabs PR)
> - **Wireshark Capture:** [`docs/evidence/qnx-cits-etsi-capture.pcap`](docs/evidence/qnx-cits-etsi-capture.pcap) (256 real single-Ethernet `0x8947` frames, `29,501 bytes`)
> - **License:** MIT (original QNX-CITS code; Vanetza is fetched and patched by URL at commit `12eb84d`, never forked)

<p align="center">
  <img src="docs/screenshots/hero-eebl-crash.png" alt="QNX-CITS Three.js WebGL 3D Workbench showing EEBL hard-brake advisory surviving a live SIGSEGV with 0 missed deadlines while the single-process Monolith flatlines" width="100%" />
</p>

<p align="center">
  <img src="docs/screenshots/hero-ambulance.png" alt="QNX-CITS 3D European Rescue Ambulance approaching yielding Ego vehicle with 0 missed deadlines and live CANoe-style ETSI dissection" width="49%" />
  <img src="docs/screenshots/hero-codelab.png" alt="QNX-CITS 7-Step Interactive QNX OS 8.0 Web Codelab" width="49%" />
</p>

---

## Why This Matters

More than **275 million vehicles** run QNX, and over **2 million European production vehicles** (VW Golf 8+, ID.3–ID.7, Passat, Tiguan), **1,000+ German Autobahn roadwork trailers**, and emergency fleets already broadcast open **ETSI C-ITS (Car2X)** road-safety warnings (**CAM** vehicle beacons and **DENM** emergency-braking/roadworks alerts).

Yet **no open-source ETSI C-ITS stack ran natively on QNX OS 8.0** — and decoding untrusted binary wireless packets from strangers on the highway means feeding raw external bytes into ~1,940 C ASN.1 decoder files. Real-world vulnerabilities (`CVE-2026-43988` and `CVE-2026-44905` in Vanetza ≤26.02; `CVE-2026-45615` in `asn1c`'s OER decoder) demonstrate that a single malformed V2X packet can crash or corrupt a decoder. In a conventional single-process application, **one `SIGSEGV` or infinite loop inside the packet reader kills the entire driver safety warning system**.

**QNX-CITS** ports `riebl/vanetza` v26.09 to **QNX OS 8.0** and splits untrusted wireless decoding from real-time driver warnings using QNX's microkernel security policy (`secpol`), user-space resource managers (`/dev/cits/*`), dedicated non-root UIDs, and single-reactor crash/hang supervision:

- **Linux senders built on unmodified Vanetza** sign standard ETSI GeoNetworking + BTP-B + ASN.1 CAM/DENM frames (TS 103 097) and send them into QNX 8.0 over UDP `:8947`; the sandboxed parser verifies the signature, certificate chain, freshness and replay state before decoding anything.
- **ISO 26262-style controlled fault injection** (disabled by default in production; enabled via `--allow-fault-inject` on patched Vanetza v26.09) sends the exact same `SIGSEGV` fault trigger simultaneously to QNX-CITS and an identical single-process baseline (`cits-baseline-monolith`):
  - **Monolith baseline:** **Terminates (`SIGSEGV`, exit 139, absent from `pidin`, 0 heartbeat)** — driver warning dies completely.
  - **QNX-CITS:** `cits-advisor` (`SCHED_FIFO` prio 30, `uid 2003`, zero heap allocations) **stays up through all 200 live faults (`100%` uptime, `99.989%` of `35,936` 50 Hz ticks on time, worst tick `8.52 ms`)**, fences the dead parser epoch, preserves urgent advisories fail-conservatively, and `cits-supervisor` wakes a pre-verified warm-standby `cits-parser` that is online in a **median `1.18 ms`** (`0.62–2.46 ms` across 30 isolated `SIGSEGV`s, measured from the supervisor's death notice to the replacement's first frame; the kernel needs about 1 ms more to tear down the crashed process).

---

## Verification & Evidence

| Area | Verified Artifact (final build, policy `0xba52d72d`, captured 2026-12-14 unless a row says otherwise) |
|---|---|
| **QNX OS 8.0 execution (`uname -a`, boot-time immutable `secpol`)** | [`docs/evidence/live-qnx-verification.txt`](docs/evidence/live-qnx-verification.txt) (`QNX noname 8.0.0 ... x86_64`, `policy id:ba52d72d (immutable)`, launched at boot via `post_start.custom`) |
| **Hardened `secpol` + `--secpol=no` Necessity Control Arm (`__run` W^X, root denied, `EROFS`)** | [`secpol/cits_rules.secpol`](secpol/cits_rules.secpol) · [`docs/evidence/live-qnx-verification.txt`](docs/evidence/live-qnx-verification.txt) (enforced side, re-proven on `0xba52d72d`) · [`docs/evidence/secpol-control-arm.txt`](docs/evidence/secpol-control-arm.txt) (captured 2026-12-12 on policy revision `0xd0c05808`, which differs only by the standby's uid 2006 in the supervisor's spawn range: under `--secpol=no` `policy id:0`, `root` hijacks `/dev/cits/ingest` (`rc=0`) and `cits-advisor`/`cits-egosim` open UDP sockets (`rc=3`); under the immutable policy all are blocked in `procnto` with `EPERM`, and `chmod` returns `EROFS`) |
| **30 s CPU-saturation soak with faults** | [`docs/evidence/stress-soak-qnx8.txt`](docs/evidence/stress-soak-qnx8.txt) · [`host/scripts/soak.sh`](host/scripts/soak.sh) (4 `SCHED_RR 15` threads saturate every vCPU while signed EEBL traffic flows and one crash and one hang are injected: **1,516 50 Hz ticks in 30.3 s (ratio 1.0001 to the schedule)**, 0 ticks over 5 ms, crash recovered in 0.60 ms and hang in 5.24 ms with `BRAKE_ADVISORY` held throughout) · [`docs/evidence/kev-trace-summary.txt`](docs/evidence/kev-trace-summary.txt) (3,125 decoded kernel events from `qnx-cits-fault-recovery.kev`, captured 2026-12-08 on the earlier cold-restart build) |
| **200-Fault Live QNX 8.0 Recovery Campaigns (warm standby vs cold-restart control arm)** | [`docs/evidence/fault-campaign-qnx8.txt`](docs/evidence/fault-campaign-qnx8.txt) · [`docs/evidence/fault-campaign-qnx8-cold-control.txt`](docs/evidence/fault-campaign-qnx8-cold-control.txt) · [`host/scripts/fault_campaign.py`](host/scripts/fault_campaign.py) (**200/200 faults survived in each arm**. Warm standby: 30/30 isolated `SIGSEGV` `min 0.62 / median 1.18 / p95 2.34 / p99 2.44 / max 2.46 ms`, 10/10 hang `SIGKILL` `14.04 ms` median. Cold restart on the same build: `median 24.34 / max 34.80 ms`, hang `36.82 ms`. Both arms: 32/32 five-crash storm lockouts with ~8.1 s auto-heals, **`100%` advisor uptime**, **`0` false `CLEAR`**; 4 (warm) and 2 (cold) of ~36,000 ticks per arm over the 5 ms budget, both above 99.98% on time; the laptop ran on battery during both) |
| **ETSI TS 103 097 signed V2X, enforced live on QNX (`--require-signed`)** | [`src/security/v2x_verifier.cpp`](src/security/v2x_verifier.cpp) · [`tests/unit/test_v2x_security.cpp`](tests/unit/test_v2x_security.cpp) · [`docs/evidence/live-qnx-verification.txt`](docs/evidence/live-qnx-verification.txt) `[L6.1]`: tampered payload, forged AT that names the real AA, untrusted root, expired AT, stale, future-dated, wrong ITS-AID, replay and unsigned CAMs are each rejected for their own reason, and none of their stations reaches the advisor. `[L6.2]` `cits-sigbench` on QNX: verify + decode **p50 64.2–64.7 µs, p99 ≤ 0.125 ms**; stock Vanetza `verify_digest` alone takes 165.6 µs p50 in the same run. `[L6.3]` each live parser, probing from the attacker's position while a standby exists, can open **0** other address spaces for writing and signal **0** processes |
| **Judge Claims Index + One-Command Automated Evidence Verifier** | [`docs/CLAIMS_INDEX.md`](docs/CLAIMS_INDEX.md) · [`host/scripts/verify_claims.py`](host/scripts/verify_claims.py) (`python3 host/scripts/verify_claims.py` verifies all 12 SHA-256 locks, the control arm, both 200-fault campaigns, the soak, signed-V2X probes and successor isolation, 116/117 GTests, 7 ARM64 ELFs, the 256-frame `0x8947` `.pcap`, and zero discontinued QNX 8.0 APIs in `<1 s`; enforced in CI) |
| **Native QNX IPC, zero-alloc host tripwire, 43-case ASan/UBSan + Adversarial Suite + CI** | [`include/cits/ipc_contract.hpp`](include/cits/ipc_contract.hpp) (96B CRC-32C struct) · [`.github/workflows/ci.yml`](.github/workflows/ci.yml) · **43/43 cases (215,230 assertions)**: 31 unit cases (203,145) incl. 8 mixed-signal adversarial attack defenses and a 50,000-tick IDM collision proof, plus 12 decoder cases (12,085) incl. 9 TS 103 097 verifier cases and 5k Vanetza decoder fuzz; 100k envelope fuzz; host `AdvisorEngine` zero-alloc tripwire (`0` allocs / 10,000 ingests) |
| **Scope, Assumptions & Known Limitations** | [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md) (QEMU KVM vs bare-metal WCET disclosure, test PKI instead of the EU C-ITS trust list, signature verification inside the sandboxed parser, warm-standby trade-offs, how recovery time is measured, controlled ISO 26262 fault injection on patched v26.09, `GTest_CamFunctions` Linux parity) |
| **Single-reactor QNX supervisor (`TimerTimeout` bounded RPC + race-free epoch sync + warm standby)** | [`src/supervisor/main.cpp`](src/supervisor/main.cpp) · **`1.18 ms` median** warm-standby `SIGSEGV` recovery over 30 isolated faults (`24.34 ms` cold control arm) · 20 ms watchdog matched to the advisor's 50 Hz hang detection · 1 ms-polled `SIGKILL` reap · per-event timings in `slog2info` |
| **Clean `riebl/vanetza` v26.09 QNX 8.0 port (116/117 QNX GTests + live upstream PRs + ARM64)** | [`riebl/vanetza#342`](https://github.com/riebl/vanetza/pull/342) · [`qnx-ports/build-files#365`](https://github.com/qnx-ports/build-files/pull/365) · [`patches/vanetza/0001-qnx8-support.patch`](patches/vanetza/0001-qnx8-support.patch) · [`ports/vanetza/`](ports/vanetza/) · [`docs/evidence/vanetza-qnx8-gtests.txt`](docs/evidence/vanetza-qnx8-gtests.txt) (**116/117** native QNX GTests) · [`docs/evidence/aarch64le-crossbuild.txt`](docs/evidence/aarch64le-crossbuild.txt) |
| **Authentic Wireshark ETSI `0x8947` `.pcap` capture (single Ethernet II header)** | [`docs/evidence/qnx-cits-etsi-capture.pcap`](docs/evidence/qnx-cits-etsi-capture.pcap) (256 frames / `29,501 bytes`, single Ethernet II header `0x8947`, exportable live from Workbench `ETSI ASN.1 Trace` tab) |
| **Zero-setup 3D Interactive Replay & Web Codelab** | **[Live GitHub Pages 3D Replay](https://ahmedosamaali.github.io/qnx-cits/)** (6 chapters recorded 2026-12-10 on an earlier build under `0xd0c05808`, `miss=0`, `max_jitter=2.87 ms`) · **[7-Step Web Codelab](https://ahmedosamaali.github.io/qnx-cits/codelab/)** · [`docs/CODELAB.md`](docs/CODELAB.md) |

---

## Signed V2X: What We Added on Top of Vanetza's TS 103 097 Code

Vanetza ships the TS 103 097 ASN.1 types, an OpenSSL backend and a verify service. Used as-is on a safety receiver, it would leave the gaps below (all line numbers at the pinned commit [`12eb84d`](https://github.com/riebl/vanetza/tree/12eb84d6fac022d1b5d942bad08707a0c9a1291a)). QNX-CITS keeps Vanetza's types and crypto and adds the missing checks in [`src/security/v2x_verifier.cpp`](src/security/v2x_verifier.cpp):

| Vanetza `12eb84d` behaviour | Effect on a receiver | What QNX-CITS does instead |
|---|---|---|
| `DefaultCertificateValidator::valid_for_signing` ([`certificate_validator.cpp:69`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/security/v3/certificate_validator.cpp#L69)) anchors a chain by issuer digests and never checks a certificate signature; with no trust store configured it treats the chain as anchored ([`:171`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/security/v3/certificate_validator.cpp#L171)) | An AT forged with any key, naming the real AA, is `Valid` (shown by a test) | Verifies the AA's ECDSA signature over every AT before trusting it; the same forged AT is `bad_chain` in tests and live probe 43003 |
| `StraightVerifyService` only checks that a generation time exists ([`straight_verify_service.cpp:418`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/security/straight_verify_service.cpp#L418), "TODO further generation time checks") | A captured signed CAM can be replayed indefinitely | −10 s / +2 s freshness window plus a replay cache keyed on signer and generation time (so re-encoded or `(r, n−s)` copies still count), with a low-water mark so evicted entries cannot be replayed |
| `CertificateCache::announce` ([`certificate_cache.cpp:45`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/security/v3/certificate_cache.cpp#L45)) adds every unknown signer digest to a set that is never trimmed | A flood of random digests grows parser memory without bound | Fixed-size state only: 64 verified ATs and 2,048 replay entries, written only after a signature verifies |
| `asn1::decode_oer` ([`asn1c_wrapper.cpp:235`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/asn1/asn1c_wrapper.cpp#L235)) does not require the whole buffer to be consumed | Trailing bytes and non-canonical encodings pass | Re-encodes every message and requires a byte-exact match |
| `BackendOpenSsl::verify_digest` ([`backend_openssl.cpp:126`](https://github.com/riebl/vanetza/blob/12eb84d6fac022d1b5d942bad08707a0c9a1291a/vanetza/security/backend_openssl.cpp#L126)) rebuilds and re-validates the EC key (`EC_KEY_check_key`) on every call | 165.6 µs p50 per signature check on the QNX VM | Validates each key once and caches a ready OpenSSL verify context: full verify **and** decode in 64.2–64.7 µs p50 |

Every check has a test that fails when the check is removed (12/12 deliberate mutations caught), and the live QNX run sends nine attack probes: tampered, forged AT, untrusted root, expired AT, stale, future-dated, wrong ITS-AID, replayed and unsigned.

---

## Architecture (4 Isolated QNX Processes + Warm Standby + Independent Linux Peer)

```text
WSL2 LINUX HOST (Zero Safety Authority)
  [Vanetza peer + TS 103 097 signer (test AT key)] ──(UDP :8947 / :8948)──┐   ┌──(Read-only JSON :9100)── [Cockpit HUD :8080]
                                                         ▼   │
QNX OS 8.0 GUEST (QEMU x86_64 · Immutable Compiled secpol: 0xba52d72d · boot-time launch)
  [1] cits-parser   (uid 2002 · SCHED_RR 20, below its supervisor · secpol: cits_parser_t · -N 2048K)
      • Loads root/AA trust anchors, then sheds privileges and enters the W^X run type
      • POSIX recvmsg() + MSG_TRUNC check + TS 103 097 signature, chain, freshness & replay check
        (--require-signed) + riebl/vanetza CAM & DENM decode
      • Crash signals exit at once (no core dump), so a dead parser never lingers holding :8947
      • DENIED: disk (/data -> EPERM), /dev/cits/ctl (EACCES), /dev/cits/ego (EACCES), spawn (EPERM)
  [1b] warm-standby cits-parser (uid 2006 until woken · SIGUSR2 blocked from birth)
      • Preloads OpenSSL + trust anchors and waits in sigwaitinfo(); woken by sigqueue(SIGUSR2, epoch),
        it becomes uid 2002 and binds. The live parser can neither signal it nor open its /proc memory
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
        + 20 ms watchdog + waitpid(WNOHANG)          • DENIED: disk, spawn, safety writes
      • Race-free: kill -> reap -> ACK epoch N+1 -> wake standby (else posix_spawn()) with secpol type
      • Backoff 0/100/250/500 ms + 5-crash/10s crash-storm lockout
  [5] cits-egosim (uid 2005 · SCHED_RR 22): ego-pose feed into /dev/cits/ego, above the parser so a
      V2X flood or busy application cannot starve the advisor's own-vehicle input

  [A/B Baseline]: cits-baseline-monolith (identical decoder + AdvisorEngine in 1 process on :8948/:9101)
```

---

## Honesty Boundary (What This Prototype Does & Does Not Claim)

- **Driver advisory only:** Outputs hazard advisories (`CLEAR_NOMINAL`, `ROADWORKS`, `CAUTION`, `EMERGENCY_VEHICLE`, `BRAKE_ADVISORY`, `UNKNOWN_DEGRADED`) — **never** automatic braking/steering and **not** ISO 26262 certified software.
- **Transport in QEMU:** Standard ETSI EN 302 637-2 (CAM) and EN 302 637-3 (DENM) + GeoNetworking + BTP-B binary packets carried in Vanetza's UDP wire framing (no 5.9 GHz ITS-G5 RF transceiver). We claim **protocol interoperability and microkernel fault/security isolation**, **not** radio range or bare-metal WCET.
- **Controlled fault injection:** Opt-in `--allow-fault-inject` triggers (`CITS_INJECT_SIGSEGV`, `CITS_INJECT_HANG`) are explicitly labelled **crash/hang injection** in `slog2` and docs — never misrepresented as zero-day discoveries.
- **Timing and recovery numbers:** measured in QEMU on a laptop, not bare-metal WCET. Recovery time is measured by the advisor from the supervisor's death notice (or the advisor's own hang flag) to the replacement parser's first frame; the kernel needs about 1 ms more to tear down a crashed parser (`slog2` timestamps). The parser's crash handler exits at once instead of dumping core, so parser crashes leave no core file.
- **Signatures and trust:** CAM/DENM are signed and verified per ETSI TS 103 097 (root → AA → AT, ECDSA P-256), but with a **throwaway test PKI** generated at image build, not certificates under the EU C-ITS trust list. Verification runs **inside the sandboxed parser**: the advisor trusts the parser's `ParserClaimedValid` stamp, so a parser taken over through a decoder bug could forge it. Microkernel isolation limits what such a parser can reach; it does not make its verdicts trustworthy. Not implemented: CRL/CTL, P2PCD certificate requests, region checks, SSP bit checks, HSM key storage (details in [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md)).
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

# Build the --secpol=secure QNX 8.0 QEMU image (also generates the test PKI in build-qnx/pki and bakes
# only root.cert + aa.cert into the image), boot it (auto-starts QNX-CITS with --require-signed via
# post_start.custom), and run all fail-closed L3/L4/L5 checks plus the L6 signature probes and on-target bench:
./host/scripts/qnx_vm.sh build-image
./host/scripts/qnx_vm.sh up
./host/scripts/qnx_vm.sh verify

# 30 s CPU-saturation soak (one crash + one hang under load) and the 200-fault campaign, warm standby:
./host/scripts/soak.sh
python3 host/scripts/fault_campaign.py
# Cold-restart control arm for the A/B: the same binaries with the warm standby disabled
./host/scripts/qnx_vm.sh down && CITS_NO_STANDBY=1 ./host/scripts/qnx_vm.sh build-image && ./host/scripts/qnx_vm.sh up
python3 host/scripts/fault_campaign.py --out docs/evidence/fault-campaign-qnx8-cold-control.txt

# Launch the native C++20 60 Hz Automotive Workbench (bound strictly to 127.0.0.1 with CSRF + CSP protection).
# It signs its CAM/DENM with build-qnx/pki automatically when that directory exists:
./build-host-rel/cits_workbench --port 8080 --repo .
# Open http://127.0.0.1:8080
```

---

## Built With

C++20 (QNX `q++` 12.2 and host GCC 13) · QNX OS 8.0 (`secpol`, resource managers, pulses, `slog2`, `tracelogger`) · [`riebl/vanetza`](https://github.com/riebl/vanetza) (GeoNetworking, BTP, ASN.1, TS 103 097 types) · OpenSSL 3.0 (ECDSA P-256) · Boost 1.83 · CMake + Ninja · Catch2 · Python 3 (evidence scripts) · Three.js (3D Workbench) · GitHub Actions + Pages

## Author

Ahmed Osama ([@AhmedOsamaAli](https://github.com/AhmedOsamaAli)) — built for the QNX Global Hackathon 2026. MIT licensed.
