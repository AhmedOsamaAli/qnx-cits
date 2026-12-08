# Codelab: Porting ETSI C-ITS (`riebl/vanetza`) to QNX OS 8.0 & Isolating Untrusted Radio Parsing Behind Compiled `secpol`

- **Duration:** ~45 minutes
- **Target:** QNX OS 8.0 (QEMU `x86_64` on Ubuntu 24.04 or Windows 11 WSL2 — zero physical hardware required)
- **What You Will Build:** A real QNX OS 8.0 system that decodes standard European Car2X road-safety packets (ETSI CAM & DENM) sent from Linux, locks the untrusted ASN.1 parser inside a compiled QNX `secpol` sandbox (`EPERM` on filesystem/shell escape), keeps a zero-allocation 50 Hz `SCHED_FIFO` driver-advisory resource manager (`/dev/cits/*`) alive through live `SIGSEGV` crashes and hangs, and proves the difference side-by-side against a single-process baseline.

---

## Step 1: Prepare QNX SDP 8.0 & Host Tooling (5 min)

Install free non-commercial **QNX SDP 8.0** via [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere) inside Ubuntu 24.04 (native Linux or Windows 11 WSL2 with `/dev/kvm`), plus host build tools:

```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build git curl qemu-system-x86 \
  libboost-dev libboost-date-time-dev libboost-program-options-dev libssl-dev catch2 python3

source ~/qnx800/qnxsdp-env.sh
qcc -V          # Expect: 12.2.0,gcc_ntox86_64_gpp
which mkqnximage secpolcompile
```

---

## Step 2: Cross-Compile Boost 1.83 (`gcc_ntox86_64_gpp`) to Lock the C++ ABI (8 min)

> **Key QNX 8.0 Lesson:** QNX SDP 8.0 ships two C++ standard libraries (`libstdc++` via `gcc_ntox86_64_gpp` and LLVM `libc++` via `gcc_ntox86_64_cxx`). Mixing them across Boost and your app causes instant link/runtime ABI failures. Always lock every static dependency to the exact same `q++` variant (`gcc_ntox86_64_gpp`).

```bash
mkdir -p ~/src/boost-build ~/qnx-sysroot/usr
cd ~/src/boost-build
curl -sSL -o boost_1_83_0.tar.bz2 https://archives.boost.io/release/1.83.0/source/boost_1_83_0.tar.bz2
tar -xjf boost_1_83_0.tar.bz2 && cd boost_1_83_0
./bootstrap.sh --with-libraries=date_time,system,program_options

cat > project-config-qnx.jam << 'EOF'
using qcc : 12.2.0 : q++ :
  <compileflags>"-Vgcc_ntox86_64_gpp -D_QNX_SOURCE -fPIC"
  <linkflags>"-Vgcc_ntox86_64_gpp"
  <archiver>ntox86_64-ar
  <ranlib>ntox86_64-ranlib
;
EOF

./b2 -j"$(nproc)" --user-config=project-config-qnx.jam \
  toolset=qcc target-os=qnxnto architecture=x86 address-model=64 \
  link=static runtime-link=shared threading=multi variant=release \
  --with-date_time --with-system --with-program_options \
  --prefix="$HOME/qnx-sysroot/usr" install
```

---

## Step 3: Patch & Cross-Compile `riebl/vanetza` v26.09 for QNX OS 8.0 (8 min)

When porting Vanetza to QNX OS 8.0, you hit exactly **three small, clean portability fixes** (captured in [`patches/vanetza/0001-qnx8-support.patch`](../patches/vanetza/0001-qnx8-support.patch)):

1. **`vanetza/asn1/support/GeneralizedTime.c`:** Add `|| defined(__QNX__)` to the `HAVE_TM_GMTOFF` guard (QNX 8.0's `<time.h>` provides both `tm_gmtoff` and `timegm()`).
2. **`vanetza/net/CMakeLists.txt`:** Gate Linux-only `sockaddr.cpp` (`AF_PACKET`) behind `if(CMAKE_SYSTEM_NAME STREQUAL "Linux")` so portable POSIX `io_vector.cpp` stays **enabled** on QNX 8.0.
3. **`cmake/GoogleTestTargets.cmake`:** Find and link QNX's `libregex` (`find_library(QNX_REGEX_LIBRARY regex)`) when `CMAKE_SYSTEM_NAME STREQUAL "QNX"` so all 116 upstream GTest executables link cleanly.

Apply to the pinned Vanetza commit `12eb84d` (v26.09) and build:

```bash
git clone https://github.com/riebl/vanetza.git ~/src/vanetza
cd ~/src/vanetza
git checkout 12eb84d
git apply /path/to/qnx-cits/patches/vanetza/0001-qnx8-support.patch

cmake -S ~/src/vanetza -B ~/build/vanetza-qnx -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/qnx-cits/cmake/qnx800-x86_64.cmake \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_SOCKTAP=OFF -DBUILD_TESTS=ON \
  -DVANETZA_WITH_OPENSSL=ON -DVANETZA_WITH_GEOGRAPHICLIB=OFF

cmake --build ~/build/vanetza-qnx -j"$(nproc)"
cmake --install ~/build/vanetza-qnx --prefix "$HOME/qnx-sysroot/usr"
```

Verify the resulting binaries are real QNX 8.0 ELF executables (`interpreter /usr/lib/ldqnx-64.so.2`):
```bash
file ~/build/vanetza-qnx/tests/GTest_Router
```

---

## Step 4: Architect the Zero-Trust QNX Microkernel Airlock (10 min)

Instead of running Vanetza's ~1,940 ASN.1 C decoder files inside your safety process, split the system across **4 QNX processes** with strict kernel-enforced boundaries:

1. **`cits-advisor` (`uid=2003`, `SCHED_FIFO` prio 30, `cits_advisor_t`):**
   - Creates its channel with `_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK` and passes it to `dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK)`.
   - Attaches `/dev/cits/{state,stations,metrics,ingest,ctl,ego}` via `secpol_resmgr_attach()` with `iofunc_mount_t.conf = IOFUNC_PC_ACL`, then permanently locks out `PROCMGR_AID_PATHSPACE`.
   - Compiles with `-fno-exceptions -fno-rtti` and performs **zero heap allocations** in its 50 Hz monotonic pulse loop.
   - Granted **zero `io_sock_t` channel access** in `secpol/cits_rules.secpol` -> calling `socket(AF_INET, ...)` fails inside the microkernel with `EPERM`!
2. **`cits-parser` (`uid=2002`, `cits_parser_t`, linked with `-N 2048K` for deep ASN.1 stacks):**
   - Drops to UID `2002` immediately at startup, binds UDP `:8947`, rejects truncated datagrams via `recvmsg()` + `MSG_TRUNC`, decodes CAM/DENM with Vanetza, and forwards a **96-byte cache-aligned, CRC-32C-protected fixed-point struct** to `/dev/cits/ingest`.
   - Granted **zero `devb_t` (disk)** and **zero `spawn`/`fork`** abilities -> cannot write files, open `/dev/cits/ctl`, or spawn a shell!
3. **`cits-supervisor` (`uid=2001`, `SCHED_FIFO` prio 25, `cits_supervisor_t`):**
   - Uses a single QNX pulse reactor combining `PROCMGR_EVENT_PROCESS_DEATH` (`MsgRegisterEvent` + non-blocking `waitpid(-1, &st, WNOHANG)`) and a 100 ms watchdog timer.
   - Advances `active_epoch = N+1` **synchronously** at `/dev/cits/ctl` and waits for advisor ACK **before** calling `posix_spawn()` + `secpol_posix_spawnattr_settypeid()` for the replacement parser — eliminating startup epoch races.

---

## Step 5: Compile an Immutable `secpol` Policy & Boot on QNX 8.0 QEMU (8 min)

> **Key QNX 8.0 Lesson:** `secpolcompile` statically verifies **anti-privilege-escalation** across `settypeid` transitions and enforces explicit `mount_point <uid>:<gid> { <acls> } <path>;` rules for `secpol_resmgr_attach()`. Remember to grant `public_channel` to processes creating non-private channels!

```bash
cd /path/to/qnx-cits
cmake -S . -B build-qnx -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/qnx800-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DCITS_BUILD_TESTS=OFF
cmake --build build-qnx -j"$(nproc)"

# Build the enforced --secpol=secure QEMU image and boot the full stack:
./host/scripts/qnx_vm.sh build-image
./host/scripts/qnx_vm.sh up
```

---

## Step 6: Prove Isolation, Interop & Crash Survival Live (6 min)

Run the automated end-to-end verification suite:
```bash
./host/scripts/qnx_vm.sh verify
```

Inspect what you just proved on real QNX OS 8.0:
1. **`secpol -Q`** prints `policy id:d0c05808 (immutable)` (launched at boot via `post_start.custom`).
2. **All kernel breakout & escalation probes fail at `procnto`:** SSH `root` (`user_root_t`) is denied `on -T cits_advisor_t`, `on -T cits_supervisor_t`, `/dev/cits/ingest` attach (`EPERM`), and `chmod /dev/cits/ingest` (`EROFS`); `cits_advisor_t__run` `socket()` -> `EPERM`; `cits_parser_t__run` `/data` write, `/dev/cits/ctl`, `/dev/cits/ego`, `posix_spawn("ksh")` -> `EPERM`/`EACCES`.
3. **Cross-OS ETSI Interop:** Unmodified Linux Vanetza sends real DENM EEBL (Cause 99, SubCause 1, 60 m ahead) -> QNX 8.0 calculates `BRAKE_ADVISORY`, `60.0 m`, `TTC 2.40 s`, stopping distance `89.6 m`.
4. **Live A/B Crash Containment:** Sending the same `SIGSEGV` packet to both ports kills `cits-baseline-monolith` permanently (`exit 139`, absent from QNX `pidin`), while `QNX-CITS` keeps `cits-advisor` ticking uninterrupted (**0 missed deadlines**, **1.47 ms** max jitter) and brings a fresh sandboxed `cits-parser` online in **10.94 ms** end-to-end fault-to-first-frame (`2.98 ms` spawn dispatch, `14 ms` `slog2` wall clock)!

Launch the native **C++20 60 Hz Automotive Workbench** to drive scenarios and fault drills live:
```bash
./build-host-noasan/cits_workbench --port 8080 --repo .
# Open http://127.0.0.1:8080
# (Or inspect recorded QNX 8.0 captures without QNX SDP: python3 host/scripts/scenario_bridge.py --replay docs/evidence/recorded-session.json)
```
