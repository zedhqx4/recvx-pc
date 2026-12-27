# Native Linux build of the PC port.
# ARCH=i386 preserves the existing 32-bit build; ARCH=x86_64 enables the native LP64 build.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ARCH ?= x86_64
BACKEND ?= gl
ifeq ($(origin CC),default)
CC := gcc
endif
PKG_CONFIG ?= pkg-config

ifeq ($(filter $(ARCH),i386 x86_64),)
$(error ARCH must be i386 or x86_64 (got '$(ARCH)'))
endif
ifeq ($(filter $(BACKEND),gl sdlgpu),)
$(error BACKEND must be gl or sdlgpu (got '$(BACKEND)'))
endif

ifeq ($(ARCH),i386)
ARCH_FLAG := -m32
BUILD := $(ROOT)/build_pc/linux
SDL3_PC_FILE := $(firstword $(wildcard \
	/usr/lib32/pkgconfig/sdl3.pc \
	/usr/lib/i386-linux-gnu/pkgconfig/sdl3.pc \
	/usr/lib32/pkgconfig/SDL3.pc))
ARCH_ABI_DEFINE := -DPC_ABI_ILP32
else
ARCH_FLAG := -m64
BUILD := $(ROOT)/build_pc/linux/x86_64
SDL3_PC_FILE := $(firstword $(wildcard \
	/usr/lib/pkgconfig/sdl3.pc \
	/usr/lib/x86_64-linux-gnu/pkgconfig/sdl3.pc \
	/usr/lib/pkgconfig/SDL3.pc))
ARCH_ABI_DEFINE := -DPC_ABI_LP64
endif

OBJDIR := $(BUILD)/obj/$(BACKEND)
CI_INC := $(BUILD)/ci_inc
TARGET := $(BUILD)/recvx$(if $(filter gl,$(BACKEND)),,_$(BACKEND))

SDL3_PC_DIR := $(patsubst %/,%,$(dir $(SDL3_PC_FILE)))
ifneq ($(strip $(SDL3_PC_DIR)),)
SDL3_PKG_CONFIG_ENV := PKG_CONFIG_LIBDIR="$(SDL3_PC_DIR):/usr/share/pkgconfig"
else
SDL3_PKG_CONFIG_ENV :=
endif

SDL3_CFLAGS ?= $(shell $(SDL3_PKG_CONFIG_ENV) $(PKG_CONFIG) --cflags sdl3 2>/dev/null)
SDL3_LIBS ?= $(shell $(SDL3_PKG_CONFIG_ENV) $(PKG_CONFIG) --libs sdl3 2>/dev/null)
SDL3_INCLUDE ?=

CPPFLAGS += -DTARGET_PC -D_GNU_SOURCE -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -D_FILE_OFFSET_BITS=64
CPPFLAGS += $(ARCH_ABI_DEFINE)
CPPFLAGS += -I$(CI_INC) \
	-Ipc/include \
	-Ibuild_pc/katana_inc \
	-Iinclude/ps2/veronica/prog \
	-Iinclude/recvx-decomp-cri/cri/mwlib/include \
	-Iinclude/recvx-decomp-cri/cri/mwlib/ee/include \
	-Isrc/cri/mwlib/ee/lib/libadxe \
	-Isrc/ps2/veronica/prog \
	-Ipc/src/gfx/$(BACKEND)
CPPFLAGS += $(SDL3_CFLAGS)
ifneq ($(strip $(SDL3_INCLUDE)),)
CPPFLAGS += -I$(SDL3_INCLUDE)
endif
CPPFLAGS += -include emmintrin.h -include xmmintrin.h -include mmintrin.h -include pc_prefix.h

# SSE2 is the baseline for both x86 ABIs. No AVX/AVX2 flags are used.
CFLAGS += $(ARCH_FLAG) -std=gnu17 -fno-strict-aliasing -fwrapv -fcommon -msse2 -mfpmath=sse -O2
ifeq ($(ARCH),i386)
CFLAGS += -w
else
# Surface the ABI conversion diagnostics that matter during the 64-bit port.
CFLAGS += -DPC_NATIVE_LONG -fno-pie \
	-Werror=pointer-to-int-cast \
	-Werror=int-to-pointer-cast \
	-Wno-error=implicit-function-declaration \
	-Wno-error=incompatible-pointer-types \
	-Wno-error=int-conversion \
	-Wno-error=return-type

# GCC versions differ: only recent releases know -Wreturn-mismatch.
# Do not pass the negative form to older GCC (it rejects unknown warning names).
ifneq ($(shell $(CC) -Q --help=warnings 2>/dev/null | grep -Fq -- '-Wreturn-mismatch' && echo yes),)
CFLAGS += -Wno-error=return-mismatch
endif
endif
LDFLAGS += $(ARCH_FLAG)
ifeq ($(ARCH),x86_64)
LDFLAGS += -no-pie
endif

GAME_SOURCES := $(sort \
	$(wildcard src/ps2/veronica/prog/*.c) \
	$(wildcard src/cri/mwlib/ee/lib/libadxe/*.c))
GAME_SOURCES := $(filter-out src/ps2/veronica/prog/ps2_Vu1Scissor2.c,$(GAME_SOURCES))

PC_SOURCES := $(sort \
	$(wildcard pc/src/*.c) \
	$(wildcard pc/src/vu/*.c) \
	$(wildcard pc/src/gfx/$(BACKEND)/*.c))

SOURCES := $(GAME_SOURCES) $(PC_SOURCES)
OBJECTS := $(patsubst %.c,$(OBJDIR)/%.o,$(SOURCES))
DEPFILES := $(OBJECTS:.o=.d)

# In ILP32, game/decompilation files emulate the EE's 64-bit long while platform units use native long.
# In LP64, every translation unit uses the host's native 64-bit long.
PC_NATIVE_LONG_SOURCES := \
	pc/src/pc_os_win32.c pc/src/pc_os_posix.c \
	pc/src/pc_platform.c pc/src/pc_audio.c pc/src/pc_kernel.c \
	pc/src/pc_cdvd.c pc/src/pc_iop.c pc/src/pc_iop_tsnddrv.c \
	pc/src/pc_sce_misc.c pc/src/pc_mpeg.c pc/src/pc_mc.c \
	pc/src/pc_overlay.c pc/src/pc_overlay_posix.c \
	pc/src/pc_renderer.c pc/src/pc_texture.c pc/src/pc_uvtable.c \
	pc/src/pc_texreplace.c pc/src/pc_hdtex.c
PC_NATIVE_LONG_OBJECTS := $(patsubst %.c,$(OBJDIR)/%.o,$(PC_NATIVE_LONG_SOURCES))

.PHONY: all check clean prepare submodules info
.DEFAULT_GOAL := all

all: $(TARGET)

check: $(OBJECTS)

submodules:
	git submodule update --init --recursive \
		include/recvx-decomp-cri \
		include/recvx-decomp-katana \
		include/recvx-decomp-mwcc

prepare: submodules
	bash pc/tools/make_include_shim.sh "$(ROOT)" "$(CC)" "$(CI_INC)" "$(ARCH_FLAG)"

$(OBJECTS): | prepare

ifeq ($(ARCH),i386)
$(PC_NATIVE_LONG_OBJECTS): CFLAGS += -DPC_NATIVE_LONG
$(OBJDIR)/pc/src/gfx/$(BACKEND)/%.o: CFLAGS += -DPC_NATIVE_LONG
endif

$(OBJDIR)/%.o: %.c
	@mkdir -p "$(dir $@)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -MF "$(@:.o=.d)" -MT "$@" -c "$<" -o "$@"

$(TARGET): $(OBJECTS)
	@if [ -z "$(strip $(SDL3_LIBS))" ]; then \
		echo "SDL3 $(ARCH) development library not found."; \
		echo "Arch i386: install sdl3 and lib32-sdl3 (multilib)."; \
		echo "Arch x86_64: install sdl3."; \
		echo "Other distributions: install the matching SDL3 development package or set SDL3_LIBS."; \
		exit 1; \
	fi
	$(CC) $(LDFLAGS) -o "$@" $(OBJECTS) $(SDL3_LIBS) -lm -ldl -pthread
	@echo "Built $@ (ELF $(ARCH), backend=$(BACKEND))."

info:
	@echo "Root:       $(ROOT)"
	@echo "Architecture: $(ARCH)"
	@echo "Backend:    $(BACKEND)"
	@echo "Compiler:   $(CC)"
	@echo "SDL3 flags: $(SDL3_CFLAGS)"
	@echo "SDL3 libs:  $(SDL3_LIBS)"
	@echo "Sources:    $(words $(SOURCES))"
	@echo "Target:     $(TARGET)"

clean:
	rm -rf "$(OBJDIR)" "$(TARGET)"

-include $(DEPFILES)
