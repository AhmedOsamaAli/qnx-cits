# QNX-CITS — Ready-to-Paste Devpost Submission Copy

- **Project Name:** QNX-CITS
- **Tagline (≤120 chars):** Crash-isolated ETSI C-ITS (Car2X/V2X) safety advisory stack on QNX OS 8.0 — porting `riebl/vanetza` behind immutable `secpol`.
- **Category:** Automotive & Mobility
- **Bonus Prizes:** Best Use of QNX-Specific Technologies · Best Codelab / Tutorial
- **Live Interactive 3D Replay (Try It Now):** https://ahmedosamaali.github.io/qnx-cits/
- **7-Step Interactive QNX 8.0 Codelab:** https://ahmedosamaali.github.io/qnx-cits/codelab/
- **GitHub Repository:** https://github.com/AhmedOsamaAli/qnx-cits
- **Upstream Open-Source PRs:** https://github.com/riebl/vanetza/pull/342 · https://github.com/qnx-ports/build-files/pull/365
- **Built With:** `qnx-os-8.0`, `c++20`, `secpol`, `resource-managers`, `vanetza`, `etsi-c-its`, `cmake`, `three.js`, `qemu`, `aarch64`

---

## Inspiration
Over **275 million vehicles** run QNX, and over **2 million European production cars**, 1,000+ German Autobahn roadwork trailers, and rescue ambulances already broadcast open **ETSI C-ITS (Car2X)** warnings (**CAM** vehicle beacons and **DENM** emergency-braking/roadworks alerts). Yet no open-source ETSI C-ITS stack ran on **QNX OS 8.0** — and decoding untrusted binary wireless packets from strangers on the highway means feeding raw external bytes into ~1,940 C ASN.1 decoder files. In a traditional single-process ECU, a single crash (`SIGSEGV`) or infinite loop inside the ASN.1 parser kills the entire driver safety warning loop.

## What It Does
**QNX-CITS** ports the reference European ETSI C-ITS stack (`riebl/vanetza` v26.09) cleanly to **QNX OS 8.0** (`x86_64` and `aarch64le`) and splits untrusted wireless decoding from deterministic driver safety advisories across **4 microkernel-isolated QNX processes** enforced by a boot-launched **immutable compiled `secpol`** (`policy id:d0c05808`):

1. **`cits-parser` (`uid 2002`, `cits_parser_t -> cits_parser_t__run` W^X):** Decodes real ETSI GeoNetworking + BTP-B + ASN.1 UPER CAM/DENM frames sent from unmodified Linux Vanetza over UDP `:8947`. Denied disk (`/data` → `EPERM`), denied `/dev/cits/ctl` (`EACCES`), denied process spawning (`EPERM`).
2. **`cits-advisor` (`uid 2003`, `SCHED_FIFO 30`, `cits_advisor_t -> cits_advisor_t__run`):** Zero-heap-allocation, exception-free, RTTI-free 50 Hz QNX resource manager (`/dev/cits/{state,stations,metrics,ingest,ctl,ego}` via `secpol_resmgr_attach()` + POSIX ACLs + `EROFS` metadata lock). Denied all network sockets (`socket()` → `EPERM`). Only accepts fixed 96-byte CRC-32C structs across `/dev/cits/ingest`.
3. **`cits-supervisor` (`uid 2001`, `SCHED_FIFO 25`, `cits_supervisor_t`):** Single-reactor `MsgReceivePulse()` supervisor combining `PROCMGR_EVENT_PROCESS_DEATH` and a 100 ms watchdog with `TimerTimeout`-bounded RPCs. Advances parser epochs synchronously *before* spawning replacements.
4. **`cits-telemetry` (`uid 2004`, `cits_telemetry_t`):** Read-only `/dev/cits/*` HTTP JSON bridge on `:9100`.

**Live A/B Proof:** Sending the exact same `SIGSEGV` fault packet simultaneously to `QNX-CITS` and an identical single-process baseline (`cits-baseline-monolith`):
- **Monolith Baseline:** Terminates permanently (`SIGSEGV`, exit 139, absent from QNX `pidin`, oscilloscope flatlines red).
- **QNX-CITS:** `cits-advisor` stays alive with **0 missed 50 Hz deadlines** (`1.47 ms` max jitter), holds urgent hazards fail-conservatively (`UNVERIFIED_HOLD`), and `cits-supervisor` brings a fresh sandboxed `cits-parser` online in **`10.94 ms` end-to-end fault-to-first-valid-frame** (`2.98 ms` spawn dispatch).

**Interactive 60 Hz Pro Workbench + Zero-Setup Browser Replay:**
We built a native **C++20 `-O3` 60 Hz Workbench** (`0.49 ms` p50 GET, `0.68 ms` p50 POST) with a Three.js WebGL 3D highway scene, dual-channel heartbeat oscilloscope, CANoe-style live ETSI ASN.1 dissector, Wireshark-openable single-Ethernet `0x8947` `.pcap` export, and a **zero-setup GitHub Pages 3D Replay + 7-Step Interactive QNX 8.0 Codelab** so judges can explore real captured `0xd0c05808` telemetry immediately in the browser.

## How We Built It
- **Upstream-Ready Vanetza Port (3 minimal hunks):** Created `patches/vanetza/0001-qnx8-support.patch` against pinned `riebl/vanetza` commit `12eb84d` (keeping portable POSIX `io_vector.cpp` enabled on QNX 8.0) plus a `qnx-ports/build-files`-compatible recipe in `ports/vanetza/` for `x86_64` and `aarch64le`. Achieved **116/117 native upstream GTest suites passing directly on QNX OS 8.0** (100% parity with Linux under `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`).
- **Hardened Boot-Time Immutable `secpol`:** Launched `cits-supervisor` directly from `post_start.custom` under `mkqnximage --secpol=secure`, stripping `settypeid:cits_advisor_t` and `settypeid:cits_supervisor_t` from SSH `user_root_t`. Verified live that even `uid=0` root gets `EPERM` attempting to impersonate `cits-advisor` or attach `/dev/cits/ingest`, and `EROFS` attempting `chmod /dev/cits/ingest`.
- **Deep Verification:** Automated GitHub Actions CI running GCC ASan+UBSan (**22 test cases / 202,042 assertions** incl. 50,000-tick chaotic multi-hazard IDM collision proof), 100,000-case bit-flip fuzzing, 5,000-case Vanetza decoder fuzzing, linker `--wrap` zero-heap-allocation tripwire, zero-warning `clang-tidy`, 30-second 4-vCPU `SCHED_RR(15)` soak (`1,621/1,621` ticks), native QNX `tracelogger` `.kev` kernel trace (3,125 events), and full ARM64 (`aarch64le`) Raspberry Pi 4/5 cross-builds.

## Challenges We Ran Into
1. **QNX 8.0 C++ ABI & Stack Size:** Mixing `libstdc++` (`gcc_ntox86_64_gpp`) and LLVM `libc++` across Boost 1.83 and Vanetza fails at link/runtime, and QNX's 512 KiB default main thread stack overflows on deep ETSI ASN.1 UPER frames (solved by strict `gpp` ABI locking and `-N 2048K`).
2. **Real-Time Starvation Under UDP Flood:** A high-rate Sybil flood could starve parser heartbeats behind the 16-messages/tick rate limiter and trigger false 250 ms hang kills — solved by peeking `MsgKind::ParserHeartbeat` via `offsetof()` into a dedicated non-starvable admission slot.
3. **Strict Anti-Escalation in QNX `secpolcompile`:** Launching services from SSH forced `user_root_t` to hold dangerous `settypeid` grants; moving startup into QNX boot (`post_start.custom`) allowed stripping those abilities completely and locking runtime processes into derived W^X `__run` types.

## Accomplishments That We're Proud Of
- **116/117** native upstream `riebl/vanetza` GTest suites passing directly on QNX OS 8.0 (100% parity with Linux without GeographicLib).
- **10.94 ms** measured end-to-end fault-to-first-valid-frame `SIGSEGV` crash recovery with **0 missed 50 Hz deadlines** while an identical single-process Monolith dies permanently.
- **Even `root` (`uid=0`) blocked by the QNX microkernel** (`EPERM` on `/dev/cits/ingest` attach and `on -T cits_advisor_t`; `EROFS` on `chmod`).
- **Both `x86_64` and `aarch64le` (Raspberry Pi 4/5)** full stacks compiled cleanly with zero warnings, plus Wireshark-openable `0x8947` `.pcap` captures and a zero-setup live 3D Replay + 7-Step Interactive Web Codelab.

## What We Learned
True safety isolation on QNX OS 8.0 isn't just splitting processes — it requires closing every subtle microkernel boundary: `O_CLOEXEC` on control descriptors, `ConnectClientInfo()` stack-only credential checks, `TimerTimeout`-bounded supervisor RPCs, derived post-init `secpol` W^X types, and fail-conservative `UNVERIFIED_HOLD` semantics so a silent parser never falsely reports "road clear."

## What's Next
- Follow up on maintainer feedback for our open upstream PRs ([`riebl/vanetza#342`](https://github.com/riebl/vanetza/pull/342) and [`qnx-ports/build-files#365`](https://github.com/qnx-ports/build-files/pull/365)).
- Add ETSI TS 103 097 ECDSA/PKI certificate verification profiles and live IEEE 802.11p / C-V2X hardware radio testing on Raspberry Pi 5 running QNX OS 8.0 (`aarch64le`).
