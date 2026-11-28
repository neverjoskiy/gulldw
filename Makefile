# GullDW - PS4 Multi-Thread Downloader (OpenOrbis PS4 Toolchain)
#
# Requires: export OO_PS4_TOOLCHAIN=/path/to/toolchain
# Build:    make            -> GullDW pkg (IV0000-GULL00001_00-GULLDWPKG0000000.pkg)
#           make clean
#
# The Makefile auto-detects optional static libs in the toolchain:
#   libSDL2_ttf.a -> text via SDL2_ttf, otherwise FreeType fallback
#   libcurl.a     -> HTTPS support, otherwise http:// only

# Package metadata.
TITLE       := GullDW
VERSION     := 1.00
TITLE_ID    := GULL00001
CONTENT_ID  := IV0000-GULL00001_00-GULLDWPKG0000000

# Process permission profile baked into eboot.bin (SELF signature region).
# create-fself without --authinfo writes an EMPTY authinfo; the Orbis OS
# loader on current firmwares (13.x with recent GoldHEN) rejects such SELFs
# at launch with "The application data is corrupted". This is the well-known
# permission profile of flatz's ps4_remote_pkg_installer, used by shipping
# homebrew (RemotePkgInstallerNextGen, NULL_store). PAID stays unchanged.
AUTHINFO    := $(shell cat tools/authinfo.hex)

# Layout.
TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
SRCDIR      := source
INTDIR      := build
TARGET      := gulldw
FONT        := assets/fonts/DejaVuSans.ttf

# ---------------- optional libraries ----------------
SDL2_TTF_LIB := $(wildcard $(TOOLCHAIN)/lib/libSDL2_ttf.a)
CURL_LIB     := $(wildcard $(TOOLCHAIN)/lib/libcurl.a)

OPT_LIBS    :=
OPT_CFLAGS  :=
ifneq ($(SDL2_TTF_LIB),)
OPT_LIBS    += -lSDL2_ttf
OPT_CFLAGS  += -DGULL_HAVE_SDL2_TTF
endif
ifneq ($(CURL_LIB),)
OPT_LIBS    += -lcurl
OPT_CFLAGS  += -DGULL_HAVE_LIBCURL
# static libcurl pulls its TLS/compression deps after it (mbedtls per the
# PacBrew portlibs recipe); add them only when present in the toolchain
ifneq ($(wildcard $(TOOLCHAIN)/lib/libmbedtls.a),)
OPT_LIBS    += -lmbedtls -lmbedx509 -lmbedcrypto
endif
ifneq ($(wildcard $(TOOLCHAIN)/lib/libz.a),)
OPT_LIBS    += -lz
endif
endif

# sce_sys/about/right.sprx is optional; copy it from the toolchain if present.
ifneq ($(wildcard $(TOOLCHAIN)/src/modules/right.sprx),)
ABOUT_SRC   := $(TOOLCHAIN)/src/modules/right.sprx
endif
ifneq ($(wildcard $(TOOLCHAIN)/extra/sce_sys/about/right.sprx),)
ABOUT_SRC   := $(TOOLCHAIN)/extra/sce_sys/about/right.sprx
endif
ifneq ($(ABOUT_SRC),)
ABOUT_SPRX  := sce_sys/about/right.sprx
endif

# ---------------- compile / link flags ----------------
# Libraries linked into the ELF (mirrors the OpenOrbis SDL2 sample):
# - SDL2 comes from the SDL-PS4 port (bucanero), which renders through
#   Piglet GLES - hence -lScePigletv2VSH; the port loads the module itself.
# - service libs that must degrade gracefully (libSceBgft / libSceAppInstUtil)
#   are resolved at RUNTIME via sceKernelLoadStartModule + sceKernelDlsym and
#   are intentionally NOT linked statically.
LIBS        := -lc -lkernel -lc++ \
	       -lSceUserService -lSceVideoOut -lSceAudioOut -lScePad \
	       -lSceSysmodule -lSceFreeType -lSDL2 -lScePigletv2VSH \
	       -lSceImeDialog -lSceCommonDialog -lSceNetCtl -lSceSystemService \
	       -lSceNet \
	       $(OPT_LIBS)

# -mstackrealign: SSE code assumes a 16-byte-aligned stack; without it newer
# clang builds crash inside library code on PS4 (see NULL_store's Makefile).
CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -mstackrealign -c \
	       -std=gnu++17 -O2 -Wall -Wextra \
	       $(OPT_CFLAGS) \
	       -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include \
	       -isystem $(TOOLCHAIN)/include/c++/v1
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr \
	       -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o \
	       -Map=$(INTDIR)/$(TARGET).map

# ---------------- objects ----------------
SRCS        := $(wildcard $(SRCDIR)/*.cpp)
OBJS        := $(patsubst $(SRCDIR)/%.cpp, $(INTDIR)/%.o, $(SRCS))

_unused     := $(shell mkdir -p $(INTDIR))

# ---------------- tools ----------------
# clang/ld.lld come from the system (see toolchain README: apt install clang
# lld / pacman -S clang lld / brew install llvm). The OpenOrbis packaging
# tools live in $(TOOLCHAIN)/bin/$(CDIR)/.
UNAME_S     := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
	CC      := clang
	CCX     := clang++
	LD      := ld.lld
	CDIR    := linux
endif
ifeq ($(UNAME_S),Darwin)
	CC      := clang
	CCX     := clang++
	LD      := ld.lld
	CDIR    := macos
endif

# ---------------- targets ----------------
# PkgTool.Core is a .NET tool; on hosts without ICU it needs invariant mode.
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT := 1

all: $(CONTENT_ID).pkg

$(CONTENT_ID).pkg: pkg.gp4
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core pkg_build $< .

pkg.gp4: eboot.bin sce_sys/param.sfo sce_sys/icon0.png $(ABOUT_SPRX) $(FONT)
	$(TOOLCHAIN)/bin/$(CDIR)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

# param.sfo process profile. CATEGORY 'gde' + ATTRIBUTE 32 is the homebrew
# "mini-app"/GLES profile (flatz's OpenGL ES write-up): Piglet GLES - which
# the SDL-PS4 renderer uses - only initializes for processes with this
# profile (a regular 'gd'/0 process dies inside scePigletSetConfigurationVSH
# on firmware 13.x). Same values as RemotePkgInstallerNextGen.
sce_sys/param.sfo: Makefile
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_new $@
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 32
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gde'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ PARENTAL_LEVEL --type Integer --maxsize 4 --value 1
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS) tools/authinfo.hex
	$(LD) $(OBJS) -o $(INTDIR)/$(TARGET).elf $(LDFLAGS)
	@test -n "$(AUTHINFO)" || { echo "tools/authinfo.hex is missing or empty"; exit 1; }
	$(TOOLCHAIN)/bin/$(CDIR)/create-fself -in=$(INTDIR)/$(TARGET).elf -out=$(INTDIR)/$(TARGET).oelf --eboot "eboot.bin" --paid 0x3800000000000011 --authinfo "$(AUTHINFO)"
	@ls -la eboot.bin

$(INTDIR)/%.o: $(SRCDIR)/%.cpp
	@mkdir -p $(INTDIR)
	$(CCX) $(CFLAGS) -o $@ $<

# optional right.sprx (only requested when the toolchain ships one)
$(ABOUT_SPRX):
	@mkdir -p $(@D)
	cp $(ABOUT_SRC) $(ABOUT_SPRX)

check-env:
ifndef OO_PS4_TOOLCHAIN
	$(error OO_PS4_TOOLCHAIN is not set - run: export OO_PS4_TOOLCHAIN=/opt/openorbis)
endif

clean:
	rm -rf $(INTDIR) eboot.bin pkg.gp4 $(CONTENT_ID).pkg \
	       sce_sys/param.sfo sce_sys/about/right.sprx

.PHONY: all clean check-env
