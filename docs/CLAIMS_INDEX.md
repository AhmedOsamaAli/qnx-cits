# QNX-CITS Judge Evidence Route & Claims Index

Every engineering claim in this repository maps to a committed, SHA-256-locked artifact in `docs/evidence/`.

## 10-Second Automated Verification (No QNX SDP Required)

```bash
python3 host/scripts/verify_claims.py
```

This zero-dependency script re-verifies all 12 SHA-256 hashes, the live QNX OS 8.0 immutable `secpol` proofs, the `--secpol=no` control arm, both 200-fault campaigns (warm standby and cold-restart control arm), the CPU-saturation soak, signed-V2X probes and successor isolation, 116/117 native Vanetza GTests, the `.kev` kernel trace, all 7 ARM64 ELFs, the binary 256-frame `0x8947` `.pcap` structure, and zero discontinued QNX 8.0 APIs. It also runs on every push in `.github/workflows/ci.yml`.

Unless a row says otherwise, evidence was captured on 2026-12-14 on the final build under policy `0xba52d72d`.

---

## Claim-to-Evidence Index (`file:line`)

| # | Claim | Exact Evidence (`file:line`) | Key Measured Result |
|---|---|---|---|
| 1 | Native **QNX OS 8.0.0** boot-time **immutable `secpol`** (`0xba52d72d`) | `docs/evidence/live-qnx-verification.txt:3,5` | `QNX noname 8.0.0 ... x86_64`, `policy id:ba52d72d (immutable)` |
| 2 | **SSH `root` (`uid=0`) blocked** from `cits_advisor_t`, `cits_supervisor_t`, `/dev/cits/ingest`, and `chmod` | `docs/evidence/live-qnx-verification.txt:15,16,18,20` | `Operation not permitted` (`EPERM`) and `Read-only file system` (`EROFS`) |
| 3 | **Scientific `secpol` necessity control arm** (`--secpol=no` vs immutable policy, identical stripped ELFs; captured 2026-12-12 on revision `0xd0c05808`) | `docs/evidence/secpol-control-arm.txt:12,14,16,25` vs `docs/evidence/adversarial-full-audit.txt:3,18,24` | Under `policy id:0`, `root` hijacks `/dev/cits/ingest` (`rc=0`) and `cits-advisor`/`cits-egosim` open UDP sockets (`rc=3`); under the immutable policy all 3 fail with `errno=1 EPERM` |
| 4 | **Simultaneous A/B `SIGSEGV` proof**: Monolith dies, QNX-CITS recovers live | `docs/evidence/live-qnx-verification.txt:40,41,103,104` | Monolith `DEAD_SIGSEGV_CONFIRMED` (HTTP `:9101` refused + absent from `pidin`); QNX-CITS stays `NOMINAL`, death notice 1 ms after the fault, warm standby online in `0.61 ms` |
| 5 | **200-fault live QNX OS 8.0 campaign, warm standby** (3 fault classes, signed traffic) | `docs/evidence/fault-campaign-qnx8.txt:3,5,93-101` | **200/200 survived**: `30` isolated `SIGSEGV` `min 0.62 / med 1.18 / p95 2.34 / p99 2.44 / max 2.46 ms` + `10` hang `SIGKILL` `med 14.04 ms` + `32/32` storm lockouts & auto-heals; **`100%` advisor uptime**, **`99.989%`** of `35,936` ticks on time (4 over 5 ms), **`0` false `CLEAR`** |
| 6 | **Native `riebl/vanetza` v26.09 QNX 8.0 port** (upstream PR + QNX Ports recipe) | `docs/evidence/vanetza-qnx8-gtests.txt:32` · `riebl/vanetza#342` · `qnx-ports/build-files#365` | **116/117** native QNX GTest suites passing (100% parity with Linux under `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`); 10/10 upstream CI + SonarQube Passed; QNX Ports PR #365 `reviewed` |
| 7 | **30 s CPU-saturation soak with a crash and a hang** (+ earlier `.kev` kernel trace) | `docs/evidence/stress-soak-qnx8.txt:3,8,9,10` · `docs/evidence/kev-trace-summary.txt:3` (captured 2026-12-08) | `1,516` ticks in `30.3 s` (`ratio=1.0001`), `0` ticks over 5 ms, crash recovered in `0.60 ms` and hang in `5.24 ms` with `BRAKE_ADVISORY` held; `3,125` decoded `tracelogger` events (`52,737 B` `.kev`) |
| 8 | **ARM64 (`aarch64le`, Raspberry Pi 4/5)** cross-build | `docs/evidence/aarch64le-crossbuild.txt:1-7,11` | 7/7 native ARM64 QNX PIE ELFs (`interpreter /usr/lib/ldqnx-64.so.2`); `cits-parser` links `libcrypto.so.3` |
| 9 | **Authentic single-Ethernet `0x8947` Wireshark capture** | `docs/evidence/qnx-cits-etsi-capture.pcap` | 256 frames (`29,501 B`), LinkType 1, EtherType `0x8947` verified on every frame |
| 10 | **Zero heap allocations, 100k bit-flip fuzz, 5k Vanetza decoder fuzz, 50k IDM + 5,000-action Web 3D tests** | `.github/workflows/ci.yml` · `tests/web/test_demo_regression.mjs` | All enforced automatically in GitHub Actions CI (`0` heap allocs / 10,000 ingests, `clang-tidy` 0 warnings, `0` collisions across 5,000 random UI/physics actions); host suites: **43/43 cases, 215,230 assertions** under ASan + UBSan and Release |
| 11 | **Official QNX Codelabs PR + Hosted DIN Web Codelab** | `qnx/codelabs#127` · `docs/codelab/index.html` | `41/41` `qnx/codelabs` tests passing (`0` metadata warnings); `0` findings on `impeccable detect` |
| 12 | **Transparent scope, QEMU vs bare-metal bounds & non-claims** | `docs/LIMITATIONS.md` | Discloses QEMU KVM jitter, the throwaway test PKI and trust placement, how recovery is measured, warm-standby trade-offs, controlled fault injection, and advisory-only scope |
| 13 | **ETSI TS 103 097 signatures enforced live** (`--require-signed`): 9 attack probes + on-target cost | `docs/evidence/live-qnx-verification.txt:66,67,68,70,73,74,79` | `0` of `8` rejected probe stations tracked; each probe counted under its own reason (`bad_signature`, `bad_chain`, `untrusted_issuer`, `cert_not_valid`, `aid_port_mismatch`, `stale`, `future`, `replay`, `unsigned_dropped`); verify + decode `64.2–64.7 µs` p50 vs `165.6 µs` for stock Vanetza's `verify_digest` alone |
| 14 | **Warm standby: same-build A/B + successor isolation** | `docs/evidence/fault-campaign-qnx8-cold-control.txt:3,5,93-101` vs claim 5 · `docs/evidence/live-qnx-verification.txt:81,82,83,84,110` | Cold restart on the same build: crash `med 24.34 / max 34.80 ms`, hang `med 36.82 ms` (warm: `1.18 / 2.46`, `14.04`); every live parser (uid 2002) sees the uid-2006 standby yet can open `0` address spaces for writing and signal `0` processes; hung parser `SIGKILL` reaped in `1.9 ms` |
