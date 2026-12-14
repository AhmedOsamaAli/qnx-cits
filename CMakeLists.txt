cmake_minimum_required(VERSION 3.20)
project(qnx_cits VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CITS_BUILD_TESTS "Build host unit, zero-alloc, and fuzz tests" ON)
option(CITS_ENABLE_SANITIZERS "Enable ASan + UBSan for host test builds" OFF)

# Strict warning set shared across safety core targets.
set(CITS_STRICT_WARNINGS
    -Wall
    -Wextra
    -Werror
    -Wpedantic
    -Wconversion
    -Wsign-conversion
    -Wshadow
    -Wnull-dereference
    -Wformat=2
    -fstack-protector-strong
)

# Pure OS-agnostic, exception-free, RTTI-free, zero-allocation safety domain library.
add_library(cits_domain STATIC
    src/domain/kinematics.cpp
    src/domain/plausibility.cpp
    src/domain/advisor_fsm.cpp
)
target_include_directories(cits_domain PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(cits_domain PRIVATE
    ${CITS_STRICT_WARNINGS}
    -fno-exceptions
    -fno-rtti
)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_definitions(cits_domain PUBLIC _QNX_SOURCE)
elseif(CITS_ENABLE_SANITIZERS)
    target_compile_options(cits_domain PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(cits_domain PUBLIC -fsanitize=address,undefined)
endif()

# Host unit tests, zero-heap-allocation tripwire, and 100k malformed-input fuzz harness.
if(CITS_BUILD_TESTS AND NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
    enable_testing()
    find_package(Catch2 3 REQUIRED)

    add_executable(cits_unit_tests
        tests/unit/test_ipc_contract.cpp
        tests/unit/test_kinematics.cpp
        tests/unit/test_plausibility.cpp
        tests/unit/test_advisor_fsm.cpp
        tests/unit/test_adversarial_attacks.cpp
        tests/unit/test_traffic_sim.cpp
    )
    target_link_libraries(cits_unit_tests PRIVATE cits_domain Catch2::Catch2WithMain)
    target_compile_options(cits_unit_tests PRIVATE ${CITS_STRICT_WARNINGS})
    add_test(NAME cits_unit_tests COMMAND cits_unit_tests)

    add_executable(cits_fuzz_harness
        tests/fuzz/fuzz_ingest.cpp
    )
    target_link_libraries(cits_fuzz_harness PRIVATE cits_domain)
    target_compile_options(cits_fuzz_harness PRIVATE ${CITS_STRICT_WARNINGS})
    add_test(NAME cits_fuzz_100k COMMAND cits_fuzz_harness 100000)

    # Host adversarial & 5,000-case fuzz suite + clean-checkout host binaries (cits_peer & cits_workbench).
    if(NOT DEFINED CITS_HOST_VANETZA_SRC)
        set(CITS_HOST_VANETZA_SRC "$ENV{HOME}/src/vanetza")
    endif()
    if(NOT DEFINED CITS_HOST_VANETZA_LIB)
        set(CITS_HOST_VANETZA_LIB "$ENV{HOME}/build/vanetza-linux/lib/static")
    endif()
    if(EXISTS "${CITS_HOST_VANETZA_LIB}/libvanetza_geonet.a")
        find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
        set(CITS_HOST_VANETZA_LIBS
            ${CITS_HOST_VANETZA_LIB}/libvanetza_security.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_asn1_security.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_geonet.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_btp.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_asn1.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_asn1_its.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_asn1_support.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_net.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_common.a
            ${CITS_HOST_VANETZA_LIB}/libvanetza_access.a
            OpenSSL::Crypto
            boost_date_time
        )
        set(CITS_HOST_VANETZA_INCLUDES
            ${CITS_HOST_VANETZA_SRC}
            ${CITS_HOST_VANETZA_SRC}/vanetza/asn1/support
        )

        # TS 103 097 sign/verify + test PKI, uninstrumented for the host tools. The ASan test
        # binary compiles the same sources itself so the sanitizers cover them.
        set(CITS_V2X_SOURCES src/security/v2x_verifier.cpp src/security/v2x_pki.cpp)
        add_library(cits_v2x STATIC ${CITS_V2X_SOURCES})
        target_include_directories(cits_v2x PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_include_directories(cits_v2x SYSTEM PUBLIC ${CITS_HOST_VANETZA_INCLUDES})
        target_link_libraries(cits_v2x PUBLIC ${CITS_HOST_VANETZA_LIBS})
        target_compile_options(cits_v2x PRIVATE -Wall -Wextra -Werror)

        add_executable(cits_decoder_tests
            tests/unit/test_vanetza_decoder.cpp
            tests/unit/test_v2x_security.cpp
            src/parser/vanetza_decoder.cpp
            ${CITS_V2X_SOURCES}
        )
        target_include_directories(cits_decoder_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_include_directories(cits_decoder_tests SYSTEM PRIVATE ${CITS_HOST_VANETZA_INCLUDES})
        target_link_libraries(cits_decoder_tests PRIVATE cits_domain Catch2::Catch2WithMain ${CITS_HOST_VANETZA_LIBS})
        target_compile_options(cits_decoder_tests PRIVATE -Wall -Wextra -Werror)
        add_test(NAME cits_decoder_tests COMMAND cits_decoder_tests)

        # Host test PKI generator (root, AA, AT + negative fixtures); keys never leave build dirs.
        add_executable(cits_pki host/pki/cits_pki.cpp)
        target_link_libraries(cits_pki PRIVATE cits_v2x)
        target_compile_options(cits_pki PRIVATE -Wall -Wextra -Werror)

        # Receive-path signature verification benchmark (also built for QNX as cits-sigbench).
        add_executable(cits_sigbench tests/bench/sigbench.cpp src/parser/vanetza_decoder.cpp)
        target_include_directories(cits_sigbench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit)
        target_link_libraries(cits_sigbench PRIVATE cits_v2x cits_domain)
        target_compile_options(cits_sigbench PRIVATE -Wall -Wextra -Werror)

        # Clean-checkout host ETSI transmitter CLI (used by qnx_vm.sh verify)
        add_executable(cits_peer host/vanetza-peer/cits_peer.cpp)
        target_link_libraries(cits_peer PRIVATE cits_v2x pthread)

        # Clean-checkout pure C++20 60 Hz Workbench Server + IDM Multi-Vehicle Physics
        add_executable(cits_workbench host/bridge/cits_workbench.cpp)
        target_include_directories(cits_workbench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/host/bridge)
        target_link_libraries(cits_workbench PRIVATE cits_v2x pthread)
        target_compile_options(cits_workbench PRIVATE -Wall -Wextra -Werror)
    else()
        message(STATUS "Host Vanetza static libs not found at '${CITS_HOST_VANETZA_LIB}' — skipping cits_decoder_tests, cits_peer, cits_workbench. Build Vanetza for Linux or pass -DCITS_HOST_VANETZA_SRC=... -DCITS_HOST_VANETZA_LIB=... to enable them.")
    endif()

    # Dedicated zero-allocation tripwire (no ASan so linker --wrap=malloc/calloc/realloc works cleanly).
    if(NOT CITS_ENABLE_SANITIZERS)
        add_executable(cits_zero_alloc_test
            tests/unit/test_zero_alloc.cpp
        )
        target_link_libraries(cits_zero_alloc_test PRIVATE cits_domain)
        target_compile_options(cits_zero_alloc_test PRIVATE ${CITS_STRICT_WARNINGS} -fno-exceptions -fno-rtti)
        target_link_options(cits_zero_alloc_test PRIVATE
            -Wl,--wrap=malloc
            -Wl,--wrap=calloc
            -Wl,--wrap=realloc
        )
        add_test(NAME cits_zero_alloc_test COMMAND cits_zero_alloc_test)
    endif()
endif()

# Native QNX OS 8.0 microkernel binaries (compiled with q++ -std=c++20 -D_QNX_SOURCE).
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    if(DEFINED QNX_SYSROOT)
        set(CITS_QNX_SYSROOT "${QNX_SYSROOT}")
    elseif(DEFINED ENV{QNX_SYSROOT})
        set(CITS_QNX_SYSROOT "$ENV{QNX_SYSROOT}")
    else()
        set(CITS_QNX_SYSROOT "$ENV{HOME}/qnx-sysroot/usr")
    endif()

    set(VANETZA_QNX_LIBS
        ${CITS_QNX_SYSROOT}/lib/libvanetza_security.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_asn1_security.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_geonet.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_btp.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_asn1.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_asn1_its.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_asn1_support.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_net.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_common.a
        ${CITS_QNX_SYSROOT}/lib/libvanetza_access.a
        ${CITS_QNX_SYSROOT}/lib/libboost_date_time.a
        crypto
    )

    add_library(cits_qnx_os STATIC
        src/qnx_os/qnx_os.cpp
    )
    target_include_directories(cits_qnx_os PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(cits_qnx_os PUBLIC cits_domain secpol slog2)
    target_compile_options(cits_qnx_os PRIVATE ${CITS_STRICT_WARNINGS} -fno-exceptions -fno-rtti)

    if(EXISTS "${CITS_QNX_SYSROOT}/lib/libvanetza_geonet.a")
        add_library(cits_vanetza_decoder STATIC
            src/parser/vanetza_decoder.cpp
            src/security/v2x_verifier.cpp
            src/security/v2x_pki.cpp
        )
        target_include_directories(cits_vanetza_decoder PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CITS_QNX_SYSROOT}/include
            ${CITS_QNX_SYSROOT}/include/vanetza/asn1/support
        )
        target_link_libraries(cits_vanetza_decoder PUBLIC cits_domain ${VANETZA_QNX_LIBS})
        target_compile_options(cits_vanetza_decoder PRIVATE -Wall -Wextra -Werror)
    endif()

    # [1] cits-advisor: zero-alloc, exception-free 50Hz SCHED_FIFO resource manager (/dev/cits/*)
    add_executable(cits-advisor src/advisor/main.cpp)
    target_link_libraries(cits-advisor PRIVATE cits_qnx_os cits_domain secpol slog2 socket)
    target_compile_options(cits-advisor PRIVATE ${CITS_STRICT_WARNINGS} -fno-exceptions -fno-rtti)

    # [2] cits-parser: sandboxed Vanetza CAM+DENM UDP decoder with 2 MiB main stack (-N 2048K)
    if(TARGET cits_vanetza_decoder)
        add_executable(cits-parser src/parser/main.cpp)
        target_link_libraries(cits-parser PRIVATE cits_vanetza_decoder cits_qnx_os secpol slog2 socket)
        target_compile_options(cits-parser PRIVATE -Wall -Wextra -Werror)
        target_link_options(cits-parser PRIVATE -N 2048K)
    endif()

    # [3] cits-supervisor: single-reactor pulse supervisor (zero blocking waitpid deadlocks)
    add_executable(cits-supervisor src/supervisor/main.cpp)
    target_link_libraries(cits-supervisor PRIVATE cits_qnx_os cits_domain secpol slog2)
    target_compile_options(cits-supervisor PRIVATE ${CITS_STRICT_WARNINGS} -fno-exceptions -fno-rtti)

    # [4] cits-telemetry: read-only /dev/cits/* -> HTTP/JSON bridge on :9100
    add_executable(cits-telemetry src/telemetry/main.cpp)
    target_link_libraries(cits-telemetry PRIVATE cits_qnx_os secpol slog2 socket)
    target_compile_options(cits-telemetry PRIVATE -Wall -Wextra -Werror)

    # [5] cits-egosim: writes deterministic ego pose to /dev/cits/ego
    add_executable(cits-egosim src/telemetry/ego_sim.cpp)
    target_link_libraries(cits-egosim PRIVATE cits_qnx_os secpol slog2 socket)
    target_compile_options(cits-egosim PRIVATE ${CITS_STRICT_WARNINGS} -fno-exceptions -fno-rtti)

    # [6] cits-baseline-monolith: identical Vanetza + Advisor in 1 process (A/B crash baseline)
    if(TARGET cits_vanetza_decoder)
        add_executable(cits-baseline-monolith src/monolith/main.cpp)
        target_link_libraries(cits-baseline-monolith PRIVATE cits_vanetza_decoder cits_qnx_os socket)
        target_compile_options(cits-baseline-monolith PRIVATE -Wall -Wextra -Werror)
        target_link_options(cits-baseline-monolith PRIVATE -N 2048K)

        # [7] cits-sigbench: on-target TS 103 097 verify + decode latency (not part of the stack)
        add_executable(cits-sigbench tests/bench/sigbench.cpp)
        target_include_directories(cits-sigbench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit)
        target_link_libraries(cits-sigbench PRIVATE cits_vanetza_decoder)
        target_compile_options(cits-sigbench PRIVATE -Wall -Wextra -Werror)
        target_link_options(cits-sigbench PRIVATE -N 2048K)
    endif()
endif()
