ifndef QCONFIG
QCONFIG=qconfig.mk
endif
include $(QCONFIG)

include $(MKFILES_ROOT)/qmacros.mk

NAME := vanetza
QNX_PROJECT_ROOT ?= $(abspath $(PROJECT_ROOT)/../../../vanetza)
INSTALL_ROOT ?= $(INSTALL_ROOT_$(OS))
PREFIX ?= /usr
CMAKE_BUILD_TYPE ?= Release
BUILD_SHARED_LIBS ?= OFF
BUILD_TESTS ?= OFF
VANETZA_WITH_OPENSSL ?= ON
VANETZA_WITH_GEOGRAPHICLIB ?= OFF
VANETZA_WITH_CRYPTOPP ?= OFF
VANETZA_WITH_RPC ?= OFF

ALL_DEPENDENCIES = $(NAME)_all
.PHONY: $(NAME)_all install check clean

CFLAGS += -D_QNX_SOURCE -fPIC -O2
LDFLAGS += -Wl,--build-id=md5

include $(MKFILES_ROOT)/qtargets.mk

CMAKE_FIND_ROOT_PATH := $(QNX_TARGET);$(QNX_TARGET)/$(CPUVARDIR);$(INSTALL_ROOT);$(INSTALL_ROOT)/$(CPUVARDIR);$(INSTALL_ROOT)/$(CPUVARDIR)$(PREFIX)
CMAKE_PREFIX_PATH := $(INSTALL_ROOT)/$(CPUVARDIR)$(PREFIX);$(INSTALL_ROOT)$(PREFIX)

CMAKE_ARGS = -DCMAKE_TOOLCHAIN_FILE=$(PROJECT_ROOT)/qnx.nto.toolchain.cmake \
             -DCMAKE_SYSTEM_PROCESSOR=$(CPUVARDIR) \
             -DCMAKE_C_FLAGS="$(CFLAGS)" \
             -DCMAKE_CXX_FLAGS="$(CFLAGS)" \
             -DCMAKE_EXE_LINKER_FLAGS="$(LDFLAGS)" \
             -DCMAKE_INSTALL_PREFIX="$(INSTALL_ROOT)/$(CPUVARDIR)$(PREFIX)" \
             -DCMAKE_FIND_ROOT_PATH="$(CMAKE_FIND_ROOT_PATH)" \
             -DCMAKE_PREFIX_PATH="$(CMAKE_PREFIX_PATH)" \
             -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) \
             -DBUILD_SHARED_LIBS=$(BUILD_SHARED_LIBS) \
             -DBUILD_TESTS=$(BUILD_TESTS) \
             -DBUILD_SOCKTAP=OFF \
             -DBUILD_CERTIFY=OFF \
             -DBUILD_BENCHMARK=OFF \
             -DVANETZA_WITH_OPENSSL=$(VANETZA_WITH_OPENSSL) \
             -DVANETZA_WITH_GEOGRAPHICLIB=$(VANETZA_WITH_GEOGRAPHICLIB) \
             -DVANETZA_WITH_CRYPTOPP=$(VANETZA_WITH_CRYPTOPP) \
             -DVANETZA_WITH_RPC=$(VANETZA_WITH_RPC) \
             -DBoost_NO_SYSTEM_PATHS=ON

MAKE_ARGS ?= -j $(firstword $(JLEVEL) 4)

ifndef NO_TARGET_OVERRIDE
$(NAME)_all:
	@if [ ! -f "$(QNX_PROJECT_ROOT)/CMakeLists.txt" ]; then \
	  echo "ERROR: Vanetza source not found at QNX_PROJECT_ROOT=$(QNX_PROJECT_ROOT)"; \
	  echo "Set QNX_PROJECT_ROOT=/path/to/vanetza (with QNX 8.0 patch applied)"; \
	  exit 1; \
	fi
	@mkdir -p build
	@cd build && cmake -G Ninja $(CMAKE_ARGS) "$(QNX_PROJECT_ROOT)"
	@cd build && ninja $(MAKE_ARGS)

install: $(NAME)_all
	@cd build && ninja install $(MAKE_ARGS)

check: $(NAME)_all
	@if [ "$(BUILD_TESTS)" != "ON" ]; then \
	  echo "Run with BUILD_TESTS=ON to build native QNX GTest_* binaries under build/tests/ for target execution."; \
	else \
	  echo "Built native QNX GTest binaries under $$(pwd)/build/tests/ (copy to QNX 8.0 target to execute)."; \
	fi

clean iclean spotless:
	rm -rf build
endif
