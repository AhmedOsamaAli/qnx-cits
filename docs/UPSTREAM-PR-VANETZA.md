# Draft Upstream Pull Request for `riebl/vanetza`

> **Do NOT submit automatically** — review and open manually via `gh pr create` once your fork/branch is ready.

- **Target repo:** `https://github.com/riebl/vanetza`
- **Patch file:** [`patches/vanetza/0001-qnx8-support.patch`](../patches/vanetza/0001-qnx8-support.patch)
- **Title:** `Add QNX OS 8.0 build support (GeneralizedTime, net POSIX default, GTest libregex)`

## PR Body

### Summary
Adds minimal, non-intrusive build support for **QNX OS 8.0** (`x86_64`, `qcc`/`q++` GCC 12.2.0, `gcc_ntox86_64_gpp`):

1. **`vanetza/asn1/support/GeneralizedTime.c`**: Include `defined(__QNX__)` in the `HAVE_TM_GMTOFF` guard. QNX OS 8.0's `<time.h>` defines both `struct tm::tm_gmtoff` and `timegm()`, avoiding the broken `_timezone` fallback.
2. **`vanetza/net/CMakeLists.txt`**: Use `check_include_file_cxx("netpacket/packet.h" VANETZA_HAS_NETPACKET_PACKET_H)` to gate only Linux-specific `sockaddr.cpp` (`AF_PACKET` / `sockaddr_ll`), keeping portable POSIX `io_vector.cpp` (`struct iovec`) **enabled** on QNX OS 8.0 and other BSD-derived stacks! Linux builds remain 100% unchanged.
3. **`cmake/GoogleTestTargets.cmake`**: Use `find_library(QNX_REGEX_LIBRARY regex)` when `CMAKE_SYSTEM_NAME STREQUAL "QNX"` so GoogleTest's POSIX regex helpers (`regcomp`/`regexec`/`regfree`) link cleanly when `BUILD_TESTS=ON`.

### Verification Performed on QNX OS 8.0
- **Environment:** QNX SDP 8.0 (`8.0.0.00141`), `qcc`/`q++` 12.2.0 (`gcc_ntox86_64_gpp` & `gcc_ntoaarch64le_gpp`), Boost 1.83.0 static, OpenSSL 3.0.22 (from QNX SDP 8.0), CMake 3.28 + Ninja, QEMU x86_64 KVM (`QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`).
- **Build:** All targets (16 static libraries including `IoVector` in `libvanetza_net.a` + 116 GTest executables) compile and link cleanly for both `x86_64` and `aarch64le`.
- **On-target test execution:** Raw QNX OS 8.0 QEMU GTest transcript archived in [`docs/evidence/vanetza-qnx8-gtests.txt`](evidence/vanetza-qnx8-gtests.txt) (**113 / 116 passed**; `GTest_Persistence` and `GTest_PersistenceV2` fail only because host `.pem`/`.der` asset paths are not copied onto the guest; `GTest_CamFunctions` matches the Linux `-DVANETZA_WITH_GEOGRAPHICLIB=OFF` tolerance result).
- **Official QNX Ports Recipe:** Also includes a ready-to-PR [`ports/vanetza/`](../ports/vanetza/) recipe mirroring `qnx-ports/build-files`.
- **No Linux regression:** Re-verified full Linux x86_64 Ubuntu 24.04 build + `ctest` (`BUILD_TESTS=ON` and `OFF`) with zero regressions.
