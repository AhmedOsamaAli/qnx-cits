# QNX-CITS — 2:45 YouTube Demo Video Script

**Hard Rule:** Keep total video length strictly **under 2:55** (judges are not required to watch past 3:00). Show the live QNX OS 8.0 3D Workbench running in the first 15 seconds. No copyrighted music or unlicensed marks.

---

## Pre-Recording Setup (Already Running Locally!)
If restarting from scratch:
```bash
cd ~/qnx-cits
./host/scripts/qnx_vm.sh up
./build-host-noasan/cits_workbench --port 8080 --repo . &
# Open http://127.0.0.1:8080 full-screen (1920x1080)
# Keep one crisp terminal window ready for the 30-second QNX 8.0 kernel proof shot
```

---

## Shot-by-Shot Script (2:45 Total)

### 0:00 – 0:35 · The 30-Second Hook (Live A/B SIGSEGV Survival on QNX OS 8.0)
- **Visual:** Native C++20 60 Hz 3D Workbench (`http://127.0.0.1:8080`) live on screen. Top bar shows `LIVE · QNX 8.0` and `secpol 0xd0c05808`. Bottom oscilloscope shows **both CH1 (QNX-CITS) and CH2 (Monolith) pulsing green/cyan at 50 Hz**.
- **Action (at 0:06):** Press **`2`** (`EEBL Brake`) -> sculpted 3D fastback Ego smoothly brakes behind the hard-braking lead car as the red chevron carpet locks onto **`BRAKE ADVISORY`**.
- **Action (at 0:14):** Press **`C`** (`SIGSEGV A/B Flatline`).
- **Visual Result:** Bottom **CH2 (Monolith)** immediately snaps to a **crimson red FLATLINE (`MONOLITH DEAD · EXIT 139`)**, Airlock Monolith card turns red `DEAD · SIGSEGV (139)`. **CH1 (QNX-CITS)** never misses a beat — yellow marker shows `SIGSEGV -> Ep 3`, `cits-advisor` stays `NOMINAL` (`0` missed deadlines), and `cits-supervisor` brings a fresh sandboxed `cits-parser` online in **`~11 ms`** end-to-end!
- **Narration:** *"Over two million cars in Europe already broadcast open Car2X road-safety alerts—emergency braking, ambulances, roadworks. That means your car parses untrusted binary packets from total strangers. Watch what happens when one crash hits both systems at once: the single-process Monolith flatlines permanently; QNX-CITS isolates the crash in a locked-down sandbox, keeps the 50 Hz safety advisor alive, and respawns the parser in 11 milliseconds."*

### 0:35 – 1:15 · Multi-Hazard 3D Kinematics, Composable Scenarios & Watchdog Recovery
- **Visual:** Press **`1`** (Cruise — notice live `DISTANCE / CLOSING` kinematics even with zero hazards), press **`3`** (`Ambulance` — Ego smoothly yields right as the strobing 3D European Rescue Ambulance rushes past on the express lane), then click **`4`** (`Roadworks` — composable multi-hazard arbitration with zero collisions), then press **`H`** (`Hang Parser` — 250 ms QNX watchdog detects silent parser -> `SIGKILL` -> automatic respawn).
- **Click:** `ETSI ASN.1 Trace` tab (`↓ Export .pcap` downloads single-Ethernet `0x8947` capture openable directly in Wireshark) and `QNX slog2` tab (newest QNX kernel events at top).
- **Narration:** *"We ported `riebl/vanetza`—the leading open-source European ETSI C-ITS stack—to QNX OS 8.0 with three clean upstreamable hunks, passing 116 of 117 native upstream GTest suites directly on QNX 8.0. Four privilege-separated QNX processes split untrusted ASN.1 decoding from our zero-heap-allocation `SCHED_FIFO` resource manager at `/dev/cits/*`."*

### 1:15 – 2:00 · Live QNX 8.0 Immutable `secpol` & Root-Denial Proof (Terminal Shot)
- **Visual:** Switch briefly to terminal running commands directly against the QNX OS 8.0 KVM QEMU VM:
  ```bash
  ssh -p 2222 root@127.0.0.1 "uname -a; secpol -Q; ls -la /dev/cits/"
  ssh -p 2222 root@127.0.0.1 "on -T cits_advisor_t /proc/boot/cits-advisor --probe-impostor || true"
  ssh -p 2222 root@127.0.0.1 "/proc/boot/cits-advisor --probe-impostor || true"
  ssh -p 2222 root@127.0.0.1 "chmod 000 /dev/cits/ingest || true"
  ssh -p 2222 root@127.0.0.1 "slog2info | grep cits | tail -n 8"
  ```
- **What judges see:**
  1. `QNX noname 8.0.0 ... x86pc x86_64` and `policy id:d0c05808 (immutable)` (boot-launched via `post_start.custom`).
  2. All 6 `/dev/cits/*` nodes owned `2003:2003` with POSIX ACLs.
  3. **Even `root` (`uid=0`) is blocked by `procnto`:** `on -T cits_advisor_t` → `Operation not permitted`, `resmgr_attach("/dev/cits/ingest")` → `EPERM`, `chmod /dev/cits/ingest` → `Read-only file system (EROFS)`!
  4. `slog2info` shows the exact `CRASH_INJECTION` → `parser exited sig=11` → `spawned cits-parser` → `cits-parser online` timeline.
- **Narration:** *"Here is real QNX OS 8.0 running an immutable boot-launched security policy. Even a root SSH shell gets `Operation not permitted` trying to impersonate the safety advisor or hijack `/dev/cits/ingest`, and `EROFS` trying to alter permissions. Every single boundary is enforced inside the QNX microkernel."*

### 2:00 – 2:30 · Flood Defense, CI, ARM64 Pi 4/5 & Stress Evidence
- **Visual:** Back to Workbench -> press **`2`** (`EEBL`) + **`F`** (`50× Sybil Flood`) to show `32 / 32` station cap + `ingest_rate_limited` while the close `BRAKE_ADVISORY` is never evicted. Briefly flash GitHub repo (`https://github.com/AhmedOsamaAli/qnx-cits`) showing the **green GitHub Actions CI badge** (**22/22 ASan/UBSan test cases / 202,042 assertions**, 100k bit-flip fuzz, 5k Vanetza decoder fuzz, `ZERO_ALLOC_PASS violations=0`, zero-warning `clang-tidy`), plus **6/6 ARM64 `aarch64le` Raspberry Pi 4/5 binaries** and the **3,125-event `.kev` kernel trace**.
- **Narration:** *"All traffic is real Vanetza ETSI GeoNetworking, BTP, CAM, and DENM frames—even exportable as a live `0x8947` `.pcap` for Wireshark. Every commit runs ASan, UBSan, 100,000 fuzz iterations, a zero-heap-allocation tripwire, and zero-warning `clang-tidy` in CI, and the full stack cross-compiles cleanly for both `x86_64` and ARM64 Raspberry Pi 4 and 5."*

### 2:30 – 2:45 · Zero-Setup Browser Replay & 7-Step Interactive Codelab Wrap-Up
- **Visual:** Flash live GitHub Pages (`https://ahmedosamaali.github.io/qnx-cits/`) and click **`Interactive Codelab ↗`** (`https://ahmedosamaali.github.io/qnx-cits/codelab/`).
- **Narration:** *"Judges can explore the recorded QNX 8.0 3D replay and our 7-step interactive QNX OS 8.0 Codelab right in the browser with zero setup—or reproduce the entire system in one command on free QNX Everywhere. Thank you!"*

