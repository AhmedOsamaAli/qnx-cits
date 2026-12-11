# QNX-CITS Judge Evidence Route & Claims Index

Every engineering claim in this repository maps to a committed, SHA-256-locked artifact in `docs/evidence/`.

## 10-Second Automated Verification (No QNX SDP Required)

```bash
python3 host/scripts/verify_claims.py
```

This zero-dependency script re-verifies all 11 SHA-256 hashes, live QNX OS 8.0 immutable `secpol` proofs, the `--secpol=no` control arm, the 200-fault campaign verdict, 116/117 native Vanetza GTests, the 30 s stress soak, the `.kev` kernel trace, all 6 ARM64 ELFs, the binary 256-frame `0x8947` `.pcap` structure, and zero discontinued QNX 8.0 APIs. It also runs on every push in `.github/workflows/ci.yml`.

---

## Claim-to-Evidence Index (`file:line`)

| # | Claim | Exact Evidence (`file:line`) | Key Measured Result |
|---|---|---|---|
| 1 | Native **QNX OS 8.0.0** boot-time **immutable `secpol`** (`0xd0c05808`) | `docs/evidence/live-qnx-verification.txt:3,5` | `QNX noname 8.0.0 ... x86_64`, `policy id:d0c05808 (immutable)` |
| 2 | **SSH `root` (`uid=0`) blocked** from `cits_advisor_t`, `cits_supervisor_t`, `/dev/cits/ingest`, and `chmod` | `docs/evidence/live-qnx-verification.txt:15,16,18,20` | `Operation not permitted` (`EPERM`) and `Read-only file system` (`EROFS`) |
| 3 | **Scientific `secpol` necessity control arm** (`--secpol=no` vs `0xd0c05808`, identical stripped ELFs) | `docs/evidence/secpol-control-arm.txt:12,14,16,25` vs `docs/evidence/adversarial-full-audit.txt:3,18,24` | Under `policy id:0`, `root` hijacks `/dev/cits/ingest` (`rc=0`) and `cits-advisor`/`cits-egosim` open UDP sockets (`rc=3`); under `0xd0c05808`, all 3 fail with `errno=1 EPERM` |
| 4 | **Simultaneous A/B `SIGSEGV` proof**: Monolith dies, QNX-CITS recovers live | `docs/evidence/live-qnx-verification.txt:34-39` | Monolith `DEAD_SIGSEGV_CONFIRMED` (HTTP `:9101` refused + absent from `pidin`); QNX-CITS recovers `NOMINAL` |
| 5 | **200-fault live QNX OS 8.0 statistical campaign** (`0xd0c05808`, 3 fault classes) | `docs/evidence/fault-campaign-qnx8.txt:39,52,87,90-97` | **200/200 survived** (`30` isolated `SIGSEGV` `min 10.73 / med 15.16 / p95 26.75 / p99 32.90 / max 34.09 ms` + `10` hang `SIGKILL` `med 99.40 ms` + `32/32` 5-crash storm lockouts & `7.91 s` med auto-heals = `160` crashes), **`100%` advisor uptime** (`gen=1->1`, `36,997` ticks, `99.995%` on-time with `2` QEMU >5 ms host-scheduler excursions), **`0` false `CLEAR`** |
| 6 | **Native `riebl/vanetza` v26.09 QNX 8.0 port** (upstream PR + QNX Ports recipe) | `docs/evidence/vanetza-qnx8-gtests.txt:32` · `riebl/vanetza#342` · `qnx-ports/build-files#365` | **116/117** native QNX GTest suites passing (100% parity with Linux under `-DVANETZA_WITH_GEOGRAPHICLIB=OFF`); 10/10 upstream CI + SonarQube Passed; QNX Ports PR #365 `reviewed` |
| 7 | **30 s 4-vCPU `SCHED_RR(15)` CPU-hog soak + `.kev` kernel trace** | `docs/evidence/stress-soak-qnx8.txt:12` · `docs/evidence/kev-trace-summary.txt:3` | `1,621/1,621` 50 Hz ticks (`ratio=1.0000`, stayed `NOMINAL`), `3,125` decoded `tracelogger` events (`52,737 B` `.kev`) |
| 8 | **ARM64 (`aarch64le`, Raspberry Pi 4/5)** cross-build | `docs/evidence/aarch64le-crossbuild.txt:1-6` | 6/6 native ARM64 QNX PIE ELFs (`interpreter /usr/lib/ldqnx-64.so.2`) |
| 9 | **Authentic single-Ethernet `0x8947` Wireshark capture** | `docs/evidence/qnx-cits-etsi-capture.pcap` | 256 frames (`29,501 B`), LinkType 1, EtherType `0x8947` verified on every frame |
| 10 | **Zero heap allocations, 100k bit-flip fuzz, 5k Vanetza decoder fuzz, 50k IDM + 5,000-action Web 3D tests** | `.github/workflows/ci.yml` · `tests/web/test_demo_regression.mjs` | All enforced automatically in GitHub Actions CI (`0` heap allocs / 10,000 ingests, `clang-tidy` 0 warnings, `0` collisions across 5,000 random UI/physics actions) |
| 11 | **Official QNX Codelabs PR + Hosted DIN Web Codelab** | `qnx/codelabs#127` · `docs/codelab/index.html` | `41/41` `qnx/codelabs` tests passing (`0` metadata warnings); `0` findings on `impeccable detect` |
| 12 | **Transparent scope, QEMU vs bare-metal bounds & non-claims** | `docs/LIMITATIONS.md` | Explicitly discloses QEMU KVM jitter, unsigned ETSI test profile, controlled fault injection, and advisory-only scope |
