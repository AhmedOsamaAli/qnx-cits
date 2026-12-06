# QNX-CITS — 2:45 YouTube Demo Video Script

**Hard Rule:** Keep total video length strictly **under 2:55** (judges are not required to watch past 3:00). Show the QNX 8.0 target running live in the first 15 seconds. No copyrighted music or unlicensed marks.

---

## Pre-Recording Setup (1 minute before hitting Record)
```bash
cd ~/qnx-cits
./host/scripts/qnx_vm.sh up
python3 host/scripts/scenario_bridge.py --host 0.0.0.0 --port 8080 &
# Open http://127.0.0.1:8080 full-screen (1920x1080) on the left/main window
# Keep one crisp terminal window ready for the 30-second QNX shell verification shot
```

---

## Shot-by-Shot Script (2:45 Total)

### 0:00 – 0:30 · The 30-Second Hook (Live A/B Crash Survival on QNX 8.0)
- **Visual:** Cockpit HUD (`http://127.0.0.1:8080`) live on screen. Top bar shows `LIVE QNX 8.0 SECPOL · policy 0xdd3c6e18 · 50 Hz`. Click **`EEBL Brake (DENM 99/1)`** -> red **`BRAKE ADVISORY — 60.0 m ahead (TTC 2.40 s)`** flashes inside the amber stopping zone on BOTH QNX-CITS and Monolith.
- **Action (at 0:12):** Click **`Inject SIGSEGV (A/B Crash!)`**.
- **Visual Result:** Right card (**Monolith**) flips red to **`DEAD (SIGSEGV) · TERMINATED (exit 139) · LOST — 0 HEARTBEAT`**. Left card (**QNX-CITS**) stays green **`ALIVE`**, bumps `Epoch 1 -> 3`, respawns `cits-parser` in milliseconds, and keeps **`BRAKE ADVISORY — 60.0 m ahead`** locked on screen!
- **Narration:** *"Over two million cars in Europe already broadcast open Car2X road-safety alerts—braking cars, ambulances, roadworks. That means your car parses untrusted binary packets from total strangers. Watch what happens when one crash hits both systems at once: the single-process app dies completely; QNX-CITS isolates the crash in a locked-down sandbox, keeps the 50 Hz safety advisor alive, and respawns the parser in 11 milliseconds."*

### 0:30 – 1:10 · Why This Needed QNX 8.0 & How It Works
- **Visual:** Click **`Ambulance Behind (CAM)`** (ego stops at 0 km/h, cyan ambulance rushes up from behind at 111.2 m -> **`EMERGENCY VEHICLE`** via line-of-sight closing speed), then click **`Inject Parser Hang (250ms)`** -> watch advisor watchdog trigger `SIGKILL` & recover automatically.
- **Narration:** *"We ported `riebl/vanetza`—the leading open-source C++ ETSI C-ITS stack—to QNX OS 8.0 with three clean upstreamable patches, and wrapped it in four privilege-separated QNX processes. The untrusted ASN.1 decoder runs as UID 2002 with zero disk or spawn rights. The safety advisor runs as a single-threaded, zero-heap-allocation `SCHED_FIFO` resource manager at `/dev/cits/*` with zero network access."*

### 1:10 – 1:55 · Live QNX 8.0 Kernel & `secpol` Proof (Terminal Shot)
- **Visual:** Switch briefly to terminal running inside QNX 8.0 QEMU (`uname -a`, `secpol -Q`, `ls -la /dev/cits/`, live breakout probes, and `slog2info` showing the 11 ms crash recovery!).
- **Commands to show cleanly:**
  ```bash
  ssh -p 2222 root@127.0.0.1 "uname -a; secpol -Q; ls -la /dev/cits/"
  ssh -p 2222 root@127.0.0.1 "on -T cits_advisor_t /proc/boot/cits-advisor --self-probe-secpol"
  ssh -p 2222 root@127.0.0.1 "on -T cits_parser_t /proc/boot/cits-parser --probe-breakout"
  ssh -p 2222 root@127.0.0.1 "slog2info | grep cits | tail -n 10"
  ```
- **Narration:** *"Here is real QNX OS 8.0 running under an immutable compiled security policy. Every `/dev/cits` node is mounted with `secpol_resmgr_attach`. When the advisor tries to open a network socket, the QNX kernel returns `Operation not permitted`. When the parser tries to write to `/data`, touch supervisor control, or spawn a shell, every single attempt is blocked by the kernel. And in `slog2info`, you can see the exact `SIGSEGV` timestamp to fresh parser online: 11 milliseconds."*

### 1:55 – 2:30 · Strict Engineering Standards, Interop & Flood Defense
- **Visual:** Back to HUD -> click **`secpol EPERM & Metrics`** tab, then click **`Malformed + 50 Sybil Flood`** -> show `stations_count = 32/32` with zero eviction of the close hazard! Briefly flash terminal showing `147/147` ASan+UBSan assertions, `100,000` fuzz iterations, `ZERO_ALLOC_PASS violations=0`, `clang-tidy` 0 warnings, and `113/116` Vanetza tests passing natively on QNX 8.0.
- **Narration:** *"All traffic comes from unmodified Linux Vanetza over standard ETSI GeoNetworking, BTP, CAM, and DENM frames—no mocked browser state. The safety core compiles with `-fno-exceptions -fno-rtti -Werror`, passes 100,000 ASan/UBSan fuzz iterations, and passes a linker-wrapped zero-allocation tripwire with zero `malloc` or `new` calls across 10,000 events."*

### 2:30 – 2:45 · Reproducibility & Codelab Wrap-Up
- **Visual:** Show repo README, `patches/vanetza/0001-qnx8-support.patch`, and `docs/CODELAB.md`.
- **Narration:** *"Everything is MIT-licensed, reproducible in one command on free QNX Everywhere and QEMU with zero physical hardware—including an offline replay mode and a step-by-step QNX 8.0 Codelab. Thank you!"*
