# Scope, Assumptions & Known Limitations

`QNX-CITS` is an open-source research and reference engineering stack demonstrating microkernel-isolated ETSI C-ITS (Car2X / V2X) safety advisories on **QNX OS 8.0**. This document states every engineering boundary transparently so reviewers and integrators know exactly what is proven versus out of scope.

---

## 1. Execution Target & Virtualized Timing Bounds

- **Live QNX OS 8.0 verification environment:** All live microkernel, `secpol`, `slog2`, `.kev` kernel trace, and statistical fault-recovery measurements were collected on **QNX OS 8.0.0 (`x86_64`)** running under **QEMU KVM** (4 vCPUs, 2 GiB RAM, nested inside Ubuntu 24.04 WSL2 on Windows 11).
- **No bare-metal WCET claim:** QEMU KVM timings (e.g., a `3.5 ms` worst tick and `0` missed deadlines in the live verification, `4` and `2` missed deadlines (worst `8.52` / `6.67 ms`) in the warm-standby and cold-restart 200-fault campaigns, and `0` missed deadlines with a `4.5 ms` worst tick while four `SCHED_RR 15` threads saturate every vCPU) reflect virtualized guest scheduling plus host OS preemption, which also moves these numbers between runs. They validate relative QNX priority preemption (`SCHED_FIFO 30` vs `SCHED_RR 15`) and microkernel recovery behavior, **not** certified bare-metal worst-case execution time (WCET).
- **ARM64 (`aarch64le`) Raspberry Pi 4/5 status:** Boost 1.83, `riebl/vanetza` v26.09, and all 7 native QNX-CITS binaries (`cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith`, `cits-sigbench`) cross-compile cleanly with `q++ -Vgcc_ntoaarch64le_gpp` (`docs/evidence/aarch64le-crossbuild.txt`), including the parser's TS 103 097 verifier linked against QNX's `libcrypto.so.3`. Physical Raspberry Pi 4/5 board execution has not been performed yet, so the signature cost on ARM64 is unmeasured.

---

## 2. Safety & Regulatory Scope

- **Driver advisory only (no actuation):** `QNX-CITS` outputs driver advisories (`CLEAR_NOMINAL`, `ROADWORKS`, `CAUTION`, `EMERGENCY_VEHICLE`, `BRAKE_ADVISORY`, `UNKNOWN_DEGRADED`) over read-only `/dev/cits/*` and HTTP `:9100`. It does **not** command vehicle braking or steering actuators and is **not** ISO 26262 certified software.
- **Controlled fault injection on patched Vanetza v26.09:** Real-world vulnerabilities in `riebl/vanetza` ≤26.02 (`CVE-2026-43988`, `CVE-2026-44905`) and `asn1c`'s OER decoder (`CVE-2026-45615`) demonstrate that malformed V2X packets can crash or corrupt single-process decoders. Because `QNX-CITS` pins patched **Vanetza v26.09** (`12eb84d`) and wraps decoding in `try/catch` (verified with 5,000+ adversarial fuzz frames and 0 crashes), our live A/B `SIGSEGV` and `250 ms` hang demonstrations use an opt-in ISO 26262-style fault-injection flag (`--allow-fault-inject`, disabled by default) to prove that QNX process isolation survives uncatchable memory faults and infinite loops.

---

## 3. ETSI C-ITS Protocol & Security Profile

- **Signed with a test PKI, not the EU C-ITS trust list:** Every CAM/DENM on the live path is an ETSI TS 103 097 (IEEE 1609.2 v3) `SignedData` message: ECDSA P-256, SHA-256, signer certificate chain root → AA → AT. `qnx_vm.sh build-image` generates a fresh throwaway PKI (`host/pki/cits_pki.cpp`) and bakes only `root.cert` and `aa.cert` into the image; AT private keys stay on the host as raw 32-byte files. These are not certificates enrolled under the EU C-ITS Certificate Policy, and there is no HSM.
- **What the parser checks:** canonical OER encoding with no trailing bytes, protocol version 3, SHA-256, ITS-AID 36/37, AT issued by the trusted AA **and** a cryptographically valid AA signature over the AT (Vanetza's `DefaultCertificateValidator` only compares issuer digests), AT/AA/root validity periods, AT application permission for the ITS-AID, the message signature, generation time within **−10 s / +2 s** of the receiver clock, replay (same signer + generation time), and ITS-AID/BTP-port agreement. With `--require-signed` (the QNX image default) unsigned frames are dropped.
- **Verification trusts the sandboxed parser:** Signatures are verified inside `cits-parser`, which then stamps `SigStatus::ParserClaimedValid` on the IPC envelope. `cits-advisor` cannot re-verify, so a parser taken over through a decoder bug could forge that stamp. Isolation limits what such a parser can reach (no disk, no spawn, no control nodes); it does not make its verdicts trustworthy. `cits-advisor` still fails closed on `SigStatus::Invalid`/`UnknownCert` and keeps its mixed-signal plausibility defenses (separate validation vs accepted rate budgets, ETSI EN 302 637-3 DENM origin-ownership cancellation checks, physical `>110 m/s` GPS teleport rejection, severity-aware hazard eviction, and `etsi_ref_time_ms == 0` downgrade rejection).
- **Not implemented:** CRL/CTL distribution and revocation, P2PCD certificate requests (a digest-only CAM from an AT the parser has not seen yet is dropped until that sender includes its certificate again; our senders do so at least once per second), region restrictions, SSP bit checks (an AT allowed to send CAMs may set emergency-vehicle containers), encrypted messages, and pseudonym change. Replay memory is per parser process, and a warm standby starts with an empty cache: after any restart, the freshness window alone bounds replays to 10 s.
- **Freshness depends on clocks:** The QEMU guest reads the host RTC at boot (`[L0]` in the live evidence shows ~1 s skew). Clock skew beyond +2 s would drop valid frames as `from_future`; a real deployment would take time from GNSS.
- **UDP transport vs physical 5.9 GHz radio:** Peer-to-target interop transmits real single-Ethernet `0x8947` GeoNetworking frames over UDP (`:8947` / `:8948`) rather than an IEEE 802.11p / C-V2X PC5 RF transceiver.
- **DENM `validityDuration = 0` sentinel:** In the fixed 96-byte `CitsEventEnvelope`, `validity_duration_s = 0` represents an omitted ETSI `validityDuration` field and defaults to `600 s` (per ETSI EN 302 637-3). Explicit zero-second validity is therefore not distinguished from omission at the binary IPC layer.
- **Host bench ego injection ACL:** `/dev/cits/ego` grants write access to `uid 2005` (`cits_ego_sim_t`) and `uid 0` (`u:0:rw`) so the host Workbench can stream synchronized 60 Hz kinematics during interactive testing. Production vehicle deployments should strip `u:0:rw` and accept ego pose solely from a dedicated GNSS/IMU CAN gateway process.

---

## 4. Upstream Vanetza Port Parity (`116 / 117` Native QNX GTests)

- Running upstream `riebl/vanetza`'s full native GoogleTest suite directly inside QNX OS 8.0 passes **116 / 117** test binaries (`docs/evidence/vanetza-qnx8-gtests.txt`).
- The single failing test (`GTest_CamFunctions` — `distance_reference_positions`) fails identically on Linux when built with `-DVANETZA_WITH_GEOGRAPHICLIB=OFF` because Vanetza's spherical fallback differs from GeographicLib's WGS-84 ellipsoid by `355.96 m` over a `105 km` geodesic (exceeding the test's `1 m` tolerance). Every other suite — including `GTest_Persistence` (OpenSSL PEM/DER), `GTest_PersistenceV2` (PKCS#8 DER), `GTest_Asn1*`, `GTest_GeoNet*`, and POSIX `IoVector` — passes 100% natively on QNX OS 8.0.

---

## 5. Kinematics & Traffic Model Boundaries

- **Straight-corridor relative kinematics:** `cits::kinematics` uses WGS-84 Haversine + initial bearing + local tangent-plane closest-point-of-approach (CPA) over a fixed lookahead horizon (`±35°` forward corridor, `±2.3 m` lateral lane envelope). It does not yet consume HD map road-curvature splines (MAPEM) for sharp highway curves or multi-level overpasses.
- **Host-side 3D Workbench simulation:** The 3D vehicle trajectories and IDM lane-change responses in `host/bridge/traffic_sim.hpp` run on the Linux host to close the loop around real QNX `/dev/cits/state` advisories; all safety decisions, plausibility checks, epoch fencing, and `secpol` enforcement execute exclusively inside QNX OS 8.0.

---

## 6. Warm Standby, Crash Handling & Recovery Measurement

- **What the standby holds before it is woken:** it runs as uid 2006 with the parser type's one-time `setuid:2002`/`setgid:2002` abilities, loads only the immutable `/proc/boot` trust anchors, opens no socket and processes no V2X input. uid 2006 appears in no `/dev/cits/*` ACL, so it cannot write to the advisor before it becomes uid 2002.
- **Without `secpol`** (for example the `--secpol=no` control image) nothing grants that switch, so the supervisor runs the standby as uid 2002 and the successor isolation is lost; only the immutable policy provides it.
- **Failing standbys:** a standby that keeps exiting (for example with unreadable trust anchors) is retried after 1, 2, 4 … 64 s; until one starts, crashes fall back to a cold spawn (`24.34 ms` median in the control arm).
- **No core files:** the parser's crash handler (`SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, `SIGABRT`) exits immediately with status 128+signal, so parser crashes leave no core dump for post-mortem debugging. The default crash path goes through QNX's core-dump service, and under a saturating `SCHED_RR 15` load it kept the dead parser and its UDP port alive until the load ended.
- **How recovery time is measured:** by the advisor, from the supervisor's death notice (or the advisor's own 250 ms hang flag) to the first frame of the new epoch. The kernel adds about 1 ms between the fault and the death notice (`slog2` timestamps, 1 ms resolution). A hung parser is killed within one 20 ms supervisor poll of the advisor's flag.
- **Ego-pose priority:** `cits-egosim` runs at `SCHED_RR 22`, modelling a sensor gateway placed above background load and above the untrusted parser (`SCHED_RR 20`). At default priority the soak's `SCHED_RR 15` threads starve it, and the advisor then correctly reports `UNKNOWN_DEGRADED` until ego pose returns.
