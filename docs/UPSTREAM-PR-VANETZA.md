# Draft Upstream Pull Request for `riebl/vanetza`

> **Do NOT submit automatically** — review and open manually via `gh pr create` once your fork/branch is ready.

- **Target repo:** `https://github.com/riebl/vanetza`
- **Patch file:** [`patches/vanetza/0001-qnx8-support.patch`](../patches/vanetza/0001-qnx8-support.patch)
- **Title:** `Add QNX OS 8.0 build support (GeneralizedTime, net POSIX default, GTest libregex)`

## PR Body

### Summary
Adds minimal, non-intrusive build support for **QNX OS 8.0** (`x86_64`, `qcc`/`q++` GCC 12.2.0, `gcc_ntox86_64_gpp`):

1. **`vanetza/asn1/support/GeneralizedTime.c`**: Include `defined(__QNX__)` in the `HAVE_TM_GMTOFF` guard. QNX OS 8.0's `<time.h>` defines both `struct tm::tm_gmtoff` and `timegm()`, avoiding the broken `_timezone` fallback.
2. **`vanetza/net/CMakeLists.txt`**: Default `VANETZA_NET_WITH_POSIX` to `OFF` when `CMAKE_SYSTEM_NAME STREQUAL "QNX"`, because QNX's FreeBSD-derived `io-sock` stack does not expose Linux `<netpacket/packet.h>` (`AF_PACKET`). Linux/non-QNX defaults remain unchanged (`${UNIX}`).
3. **`cmake/GoogleTestTargets.cmake`**: Link QNX's `libregex` (`regex`) to `${GTest_LIBRARY}` when `CMAKE_SYSTEM_NAME STREQUAL "QNX"` so GoogleTest's POSIX regex helpers (`regcomp`/`regexec`/`regfree`) link cleanly.

### Verification Performed on QNX OS 8.0
- **Environment:** QNX SDP 8.0 (`8.0.0.00141`), `qcc`/`q++` 12.2.0 (`gcc_ntox86_64_gpp`), Boost 1.83.0 static, OpenSSL 3.0.22 (from QNX SDP 8.0), CMake 3.28 + Ninja, QEMU x86_64 KVM (`QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`).
- **Build:** All 2,334 targets (16 static libraries + 116 GTest executables) compile and link cleanly with `-DVANETZA_WITH_OPENSSL=ON -DVANETZA_WITH_GEOGRAPHICLIB=OFF`.
- **On-target test execution:** **113 / 116** GTest suites pass natively on QNX OS 8.0 QEMU (`GTest_Persistence` and `GTest_PersistenceV2` failed only because host `.pem`/`.der` asset paths were not copied onto the guest; `GTest_CamFunctions` matches the Linux `-DVANETZA_WITH_GEOGRAPHICLIB=OFF` tolerance result).
- **Cross-OS interop:** Unmodified Linux Vanetza encoded standard ETSI GeoNetworking + BTP-B + ASN.1 CAM/DENM frames over UDP; our QNX 8.0 receiver decoded every field byte-for-byte.
- **No Linux regression:** Re-verified full Linux x86_64 Ubuntu 24.04 build + `ctest` with zero changes to Linux behavior.
