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
