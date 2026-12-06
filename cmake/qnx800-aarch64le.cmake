set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_PROCESSOR aarch64le)

if(NOT DEFINED ENV{QNX_HOST} OR NOT DEFINED ENV{QNX_TARGET})
    message(FATAL_ERROR "Source qnxsdp-env.sh before configuring a QNX aarch64le build.")
endif()

set(QNX_HOST "$ENV{QNX_HOST}")
set(QNX_TARGET "$ENV{QNX_TARGET}")
if(DEFINED ENV{QNX_SYSROOT})
    set(QNX_SYSROOT "$ENV{QNX_SYSROOT}")
else()
    set(QNX_SYSROOT "$ENV{HOME}/qnx-sysroot-aarch64le/usr")
endif()

set(CMAKE_C_COMPILER "${QNX_HOST}/usr/bin/qcc")
set(CMAKE_CXX_COMPILER "${QNX_HOST}/usr/bin/q++")
set(CMAKE_AR "${QNX_HOST}/usr/bin/ntoaarch64-ar" CACHE FILEPATH "Archiver")
set(CMAKE_RANLIB "${QNX_HOST}/usr/bin/ntoaarch64-ranlib" CACHE FILEPATH "Ranlib")

set(CMAKE_C_COMPILER_TARGET gcc_ntoaarch64le)
set(CMAKE_CXX_COMPILER_TARGET gcc_ntoaarch64le_gpp)

set(CMAKE_C_FLAGS_INIT "-Vgcc_ntoaarch64le -D_QNX_SOURCE")
set(CMAKE_CXX_FLAGS_INIT "-Vgcc_ntoaarch64le_gpp -D_QNX_SOURCE")

set(CMAKE_SYSROOT "${QNX_TARGET}")
set(CMAKE_FIND_ROOT_PATH "${QNX_SYSROOT}" "${QNX_TARGET}/aarch64le" "${QNX_TARGET}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(OPENSSL_ROOT_DIR "${QNX_TARGET}/aarch64le/usr")
set(OPENSSL_INCLUDE_DIR "${QNX_TARGET}/usr/include")
set(OPENSSL_CRYPTO_LIBRARY "${QNX_TARGET}/aarch64le/usr/lib/libcrypto.so")
set(OPENSSL_SSL_LIBRARY "${QNX_TARGET}/aarch64le/usr/lib/libssl.so")
