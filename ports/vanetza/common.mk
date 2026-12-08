ifndef QCONFIG
QCONFIG=qconfig.mk
endif
include $(QCONFIG)

include $(MKFILES_ROOT)/qmacros.mk

NAME := vanetza
QNX_PROJECT_ROOT ?= $(PRODUCT_ROOT)/../../vanetza
INSTALL_ROOT ?= $(INSTALL_ROOT_$(OS))
PREFIX ?= /usr
CMAKE_BUILD_TYPE ?= Release
BUILD_TESTS ?= OFF
VANETZA_WITH_OPENSSL ?= ON
VANETZA_WITH_GEOGRAPHICLIB ?= OFF

ALL_DEPENDENCIES = $(NAME)_all
.PHONY: $(NAME)_all install check clean

CFLAGS += $(FLAGS) -D_QNX_SOURCE -fPIC -O2
LDFLAGS += -Wl,--build-id=md5

include $(MKFILES_ROOT)/qtargets.mk

CMAKE_FIND_ROOT_PATH := $(QNX_TARGET);$(QNX_TARGET)/$(CPUVARDIR);$(INSTALL_ROOT)/$(CPUVARDIR)
CMAKE_ARGS = -DCMAKE_TOOLCHAIN_FILE=$(PROJECT_ROOT)/qnx.nto.toolchain.cmake \
             -DCMAKE_SYSTEM_PROCESSOR=$(CPUVARDIR) \
             -DCMAKE_C_FLAGS="$(CFLAGS)" \
             -DCMAKE_CXX_FLAGS="$(CFLAGS)" \
             -DCMAKE_EXE_LINKER_FLAGS="$(LDFLAGS)" \
             -DCMAKE_INSTALL_PREFIX="$(INSTALL_ROOT)/$(CPUVARDIR)/$(PREFIX)" \
             -DCMAKE_FIND_ROOT_PATH="$(CMAKE_FIND_ROOT_PATH)" \
             -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) \
             -DBUILD_TESTS=$(BUILD_TESTS) \
             -DBUILD_SOCKTAP=OFF \
             -DBUILD_CERTIFY=OFF \
             -DBUILD_BENCHMARK=OFF \
             -DVANETZA_WITH_OPENSSL=$(VANETZA_WITH_OPENSSL) \
             -DVANETZA_WITH_GEOGRAPHICLIB=$(VANETZA_WITH_GEOGRAPHICLIB) \
             -DBOOST_ROOT="$(INSTALL_ROOT)/$(CPUVARDIR)/$(PREFIX)" \
             -DBoost_NO_SYSTEM_PATHS=ON

MAKE_ARGS ?= -j $(firstword $(JLEVEL) 4)

ifndef NO_TARGET_OVERRIDE
$(NAME)_all:
	@mkdir -p build
	@cd build && cmake -G Ninja $(CMAKE_ARGS) $(QNX_PROJECT_ROOT)
	@cd build && ninja $(MAKE_ARGS)

install check: $(NAME)_all
	@cd build && ninja install $(MAKE_ARGS)

clean iclean spotless:
	rm -rf build
endif
