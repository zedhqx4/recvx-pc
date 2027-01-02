# Native Linux build of the PC port.
# The executable intentionally remains i386: the game data/loader code assumes 32-bit pointers.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BACKEND ?= gl
# make predefines CC=cc, so "CC ?= gcc" never applies: only replace make's own default and keep CC from the environment or command line.
ifeq ($(origin CC),default)
CC := gcc
endif
PKG_CONFIG ?= pkg-config

ifeq ($(filter $(BACKEND),gl sdlgpu),)
$(error BACKEND must be gl or sdlgpu (got '$(BACKEND)'))
endif

# SANITIZE=1   builds a separate executable (recvx-ubsan, recvx_sdlgpu-ubsan) that reports every float-to-integer conversion whose value does not fit
#              (the (unsigned)(-64.0f) kind: defined by hardware, folded differently by each compiler).
# SANITIZE=all adds the rest of GCC's undefined-behaviour checks (much noisier). Objects go to their own directory, so a
# normal build and a sanitized one never mix. Run it with pc/tools/run_ubsan.sh and read the result with pc/tools/ubsan_summary.py.
SANITIZE ?=
ifeq ($(SANITIZE),1)
SAN_FLAGS := -fsanitize=float-cast-overflow
SAN_TAG := -ubsan
else ifeq ($(SANITIZE),all)
SAN_FLAGS := -fsanitize=undefined,float-cast-overflow
SAN_TAG := -ubsan
else ifneq ($(strip $(SANITIZE)),)
$(error SANITIZE must be empty, 1 or all (got '$(SANITIZE)'))
endif

BUILD := $(ROOT)/build_pc/linux
OBJDIR := $(BUILD)/obj/$(BACKEND)$(SAN_TAG)
CI_INC := $(BUILD)/ci_inc
TARGET := $(BUILD)/recvx$(if $(filter gl,$(BACKEND)),,_$(BACKEND))$(SAN_TAG)

# Prefer the multilib pkg-config file on Arch, Debian and Ubuntu. SDL3 headers
# are shared with the native package; the library selected here must be i386.
SDL3_PC_FILE := $(firstword $(wildcard \
	/usr/lib32/pkgconfig/sdl3.pc \
	/usr/lib/i386-linux-gnu/pkgconfig/sdl3.pc \
	/usr/lib32/pkgconfig/SDL3.pc))
SDL3_PC_DIR := $(patsubst %/,%,$(dir $(SDL3_PC_FILE)))
ifneq ($(strip $(SDL3_PC_DIR)),)
SDL3_PKG_CONFIG_ENV := PKG_CONFIG_LIBDIR="$(SDL3_PC_DIR):/usr/share/pkgconfig"
else
SDL3_PKG_CONFIG_ENV :=
endif

SDL3_CFLAGS ?= $(shell $(SDL3_PKG_CONFIG_ENV) $(PKG_CONFIG) --cflags sdl3 2>/dev/null)
SDL3_LIBS ?= $(shell $(SDL3_PKG_CONFIG_ENV) $(PKG_CONFIG) --libs sdl3 2>/dev/null)
SDL3_INCLUDE ?=

# This matches the original PC build's ABI and compiler assumptions. No AVX/AVX2
# flags are used; SSE2 is the target baseline.
CPPFLAGS += -DTARGET_PC -D_GNU_SOURCE -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -D_FILE_OFFSET_BITS=64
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

CFLAGS += -m32 -std=gnu17 -fno-strict-aliasing -fwrapv -fcommon -msse2 -mfpmath=sse -O2 -w
# GCC 14+ promotes a few legacy C diagnostics to errors. Match the permissive
# MSVC build without suppressing unresolved symbols at link time.
CFLAGS += -Wno-error=implicit-function-declaration \
	-Wno-error=incompatible-pointer-types \
	-Wno-error=int-conversion \
	-Wno-error=return-type
LDFLAGS += -m32
ifneq ($(strip $(SANITIZE)),)
# -g and frame pointers give file:line and a readable stack in each report; -O2 stays so the code is the one that ships
CFLAGS += $(SAN_FLAGS) -g -fno-omit-frame-pointer
LDFLAGS += $(SAN_FLAGS)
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

# Platform files use the host's 32-bit long. Game/decompilation files retain
# pc_prefix.h's EE-compatible 64-bit long emulation.
PC_NATIVE_LONG_SOURCES := \
	pc/src/pc_os_win32.c pc/src/pc_os_posix.c \
	pc/src/pc_platform.c pc/src/pc_audio.c pc/src/pc_kernel.c pc/src/pc_jobs.c \
	pc/src/pc_cdvd.c pc/src/pc_adx_cache.c pc/src/pc_iop.c pc/src/pc_iop_tsnddrv.c \
	pc/src/pc_sce_misc.c pc/src/pc_mpeg.c pc/src/pc_mc.c \
	pc/src/pc_overlay.c pc/src/pc_overlay_posix.c \
	pc/src/pc_renderer.c pc/src/pc_uvtable.c \
	pc/src/pc_texreplace.c pc/src/pc_hdtex.c
PC_NATIVE_LONG_OBJECTS := $(patsubst %.c,$(OBJDIR)/%.o,$(PC_NATIVE_LONG_SOURCES))

.PHONY: all check clean prepare submodules info
.DEFAULT_GOAL := all

all: $(TARGET)

# Compile every translation unit to a real i386 object.
check: $(OBJECTS)

submodules:
	git submodule update --init --recursive \
		include/recvx-decomp-cri \
		include/recvx-decomp-katana \
		include/recvx-decomp-mwcc

prepare: submodules
	bash pc/tools/make_include_shim.sh "$(ROOT)" "$(CC)" "$(CI_INC)"

$(OBJECTS): | prepare

$(PC_NATIVE_LONG_OBJECTS): CFLAGS += -DPC_NATIVE_LONG
$(OBJDIR)/pc/src/gfx/$(BACKEND)/%.o: CFLAGS += -DPC_NATIVE_LONG

$(OBJDIR)/%.o: %.c
	@mkdir -p "$(dir $@)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -MF "$(@:.o=.d)" -MT "$@" -c "$<" -o "$@"

$(TARGET): $(OBJECTS)
	@if [ -z "$(strip $(SDL3_LIBS))" ]; then \
		echo "SDL3 i386 development library not found."; \
		echo "Arch: install sdl3 and lib32-sdl3 (multilib), then run make again."; \
		echo "Other distributions: install the 32-bit SDL3 development package or set SDL3_LIBS."; \
		exit 1; \
	fi
	$(CC) $(LDFLAGS) -o "$@" $(OBJECTS) $(SDL3_LIBS) -lm -ldl -pthread
	@echo "Built $@ (ELF i386, backend=$(BACKEND))."

info:
	@echo "Root:       $(ROOT)"
	@echo "Backend:    $(BACKEND)"
	@echo "Compiler:   $(CC)"
	@echo "SDL3 flags: $(SDL3_CFLAGS)"
	@echo "SDL3 libs:  $(SDL3_LIBS)"
	@echo "Sources:    $(words $(SOURCES))"
	@echo "Target:     $(TARGET)"

clean:
	rm -rf "$(BUILD)/obj/$(BACKEND)" "$(BUILD)/obj/$(BACKEND)-ubsan" "$(BUILD)/recvx" "$(BUILD)/recvx_sdlgpu" "$(BUILD)/recvx-ubsan" "$(BUILD)/recvx_sdlgpu-ubsan"

-include $(DEPFILES)
