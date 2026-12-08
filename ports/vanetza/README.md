# `vanetza` Port for QNX OS 8.0 (`qnx-ports/build-files` Compatible Recipe)

This directory mirrors the official [`qnx-ports/build-files`](https://github.com/qnx-ports/build-files) layout (`Makefile`, `common.mk`, `nto-x86_64-o/`, `nto-aarch64-le/`, `qnx.nto.toolchain.cmake`) for building [`riebl/vanetza`](https://github.com/riebl/vanetza) (pinned commit `12eb84d`, v26.09) on **QNX SDP 8.0** (`x86_64` and `aarch64le`).

## Prerequisites
- QNX SDP 8.0 (`source ~/qnx800/qnxsdp-env.sh`)
- Static Boost 1.83 (`date_time`, `system`) built with `gcc_nto<arch>_gpp` (`libstdc++`) installed in `INSTALL_ROOT`
- `riebl/vanetza` checked out at commit `12eb84d` with [`patches/vanetza/0001-qnx8-support.patch`](../../patches/vanetza/0001-qnx8-support.patch) applied

## Build & Install
```bash
source ~/qnx800/qnxsdp-env.sh

# Clone and pin upstream Vanetza + apply minimal 3-hunk QNX 8.0 patch
git clone https://github.com/riebl/vanetza.git ~/src/vanetza
git -C ~/src/vanetza checkout 12eb84d
git -C ~/src/vanetza apply /path/to/qnx-cits/patches/vanetza/0001-qnx8-support.patch

# Build and install for x86_64 (and/or aarch64le)
make -C ports/vanetza/nto-x86_64-o \
  QNX_PROJECT_ROOT=~/src/vanetza \
  INSTALL_ROOT=~/qnx-sysroot-port \
  BUILD_TESTS=ON install
```

## What the 3-Hunk Patch Fixes
1. `vanetza/asn1/support/GeneralizedTime.c`: Enables `HAVE_TM_GMTOFF` for `__QNX__` (QNX 8.0 `<time.h>` provides `tm_gmtoff` + `timegm()`).
2. `vanetza/net/CMakeLists.txt`: Uses `check_include_file_cxx("netpacket/packet.h")` so portable POSIX `io_vector.cpp` stays **enabled** on QNX 8.0 while only Linux-only `sockaddr.cpp` (`AF_PACKET`) is gated.
3. `cmake/GoogleTestTargets.cmake`: Finds and links QNX's `libregex` for GoogleTest POSIX regex symbols.

## Verified Results
- **QNX 8.0 `x86_64`:** All 16 static libraries (including `IoVector` symbols in `libvanetza_net.a`) + 116 GTest executables built cleanly; raw on-target QEMU test transcript saved in [`docs/evidence/vanetza-qnx8-gtests.txt`](../../docs/evidence/vanetza-qnx8-gtests.txt).
- **QNX 8.0 `aarch64le` (Raspberry Pi 4/5):** All 16 static libraries + 6/6 `QNX-CITS` ARM64 ELFs verified in [`docs/evidence/aarch64le-crossbuild.txt`](../../docs/evidence/aarch64le-crossbuild.txt).
