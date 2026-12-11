# Scope, Assumptions & Known Limitations

`QNX-CITS` is an open-source research and reference engineering stack demonstrating microkernel-isolated ETSI C-ITS (Car2X / V2X) safety advisories on **QNX OS 8.0**. This document states every engineering boundary transparently so reviewers and integrators know exactly what is proven versus out of scope.

---

## 1. Execution Target & Virtualized Timing Bounds

- **Live QNX OS 8.0 verification environment:** All live microkernel, `secpol`, `slog2`, `.kev` kernel trace, and statistical fault-recovery measurements were collected on **QNX OS 8.0.0 (`x86_64`)** running under **QEMU KVM** (4 vCPUs, 2 GiB RAM, nested inside Ubuntu 24.04 WSL2 on Windows 11).
- **No bare-metal WCET claim:** QEMU KVM timings (e.g., `1.47–3.27 ms` normal-load max tick jitter, `0` missed deadlines in normal traffic, and `15.55 ms` max jitter / `170` >5 ms excursions during 100% 4-vCPU saturation) reflect virtualized guest scheduling plus host OS preemption. They validate relative QNX priority preemption (`SCHED_FIFO 30` vs `SCHED_RR 15`) and microkernel recovery behavior, **not** certified bare-metal worst-case execution time (WCET).
- **ARM64 (`aarch64le`) Raspberry Pi 4/5 status:** Boost 1.83, `riebl/vanetza` v26.09, and all 6 native QNX-CITS binaries (`cits-advisor`, `cits-parser`, `cits-supervisor`, `cits-telemetry`, `cits-egosim`, `cits-baseline-monolith`) cross-compile cleanly with `q++ -Vgcc_ntoaarch64le_gpp` (`docs/evidence/aarch64le-crossbuild.txt`). Physical Raspberry Pi 4/5 board execution has not been performed yet.

---

## 2. Safety & Regulatory Scope

- **Driver advisory only (no actuation):** `QNX-CITS` outputs driver advisories (`CLEAR_NOMINAL`, `ROADWORKS`, `CAUTION`, `EMERGENCY_VEHICLE`, `BRAKE_ADVISORY`, `UNKNOWN_DEGRADED`) over read-only `/dev/cits/*` and HTTP `:9100`. It does **not** command vehicle braking or steering actuators and is **not** ISO 26262 certified software.
- **Controlled fault injection on patched Vanetza v26.09:** Real-world vulnerabilities in `riebl/vanetza` ≤26.02 (`CVE-2026-43988`, `CVE-2026-44905`) and `asn1c`'s OER decoder (`CVE-2026-45615`) demonstrate that malformed V2X packets can crash or corrupt single-process decoders. Because `QNX-CITS` pins patched **Vanetza v26.09** (`12eb84d`) and wraps decoding in `try/catch` (verified with 5,000+ adversarial fuzz frames and 0 crashes), our live A/B `SIGSEGV` and `250 ms` hang demonstrations use an opt-in ISO 26262-style fault-injection flag (`--allow-fault-inject`, disabled by default) to prove that QNX process isolation survives uncatchable memory faults and infinite loops.

---

## 3. ETSI C-ITS Protocol & Security Profile

- **Unsigned test profile (no ETSI TS 103 097 PKI yet):** Incoming CAM/DENM frames are decoded as real ETSI GeoNetworking + BTP-B + ASN.1 UPER frames (`EtherType 0x8947`, verifiable in Wireshark), stamped with `SigStatus::UnsignedTestProfile`. Full ETSI TS 103 097 ECDSA P-256 certificate-chain verification, CRLs, and hardware HSM key storage are future work; `cits-advisor` already fails closed on both `SigStatus::Invalid` and `SigStatus::UnknownCert` at the IPC boundary and enforces mixed-signal plausibility defenses (separate validation vs accepted rate budgets, ETSI EN 302 637-3 DENM origin-ownership cancellation checks, physical `>110 m/s` GPS teleport rejection, severity-aware hazard eviction, and `etsi_ref_time_ms == 0` downgrade rejection).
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
