#!/usr/bin/env bash
# GullDW one-shot builder.
#
# - installs base packages (Debian/Arch) needed by the toolchain and ports
# - downloads/installs the OpenOrbis PS4 Toolchain (illusion0001 build 0.0.1.416;
#   its create-fself supports --authinfo, which current firmware 13.x requires)
# - optionally builds the SDL-PS4 port (Piglet GLES renderer, REQUIRED on
#   firmware 13.x - the bundled 2020 libSDL2 crashes there) and PacBrew
#   ps4-openorbis-portlibs (curl for HTTPS)
# - compiles GullDW and packs the installable .pkg
#
# Usage:
#   ./build.sh            # build (uses existing toolchain if OO_PS4_TOOLCHAIN is set)
#   ./build.sh --install-deps   # also apt/pacman install host prerequisites
#   ./build.sh --with-curl      # build the libcurl port for https:// support
#   ./build.sh --with-sdl2      # build the SDL-PS4 port into the toolchain
#                               # (firmware 13.x needs it; CI always builds it)
#   ./build.sh --skip-pkg       # compile + link only (no .pkg)
set -euo pipefail

TC_VERSION="0.0.1.416"
TC_URL="https://github.com/illusion0001/OpenOrbis-PS4-Toolchain/releases/download/${TC_VERSION}/toolchain.tar.gz"
TC_DEFAULT_DIR="/opt/openorbis"
TC_DIR="${OO_PS4_TOOLCHAIN:-$TC_DEFAULT_DIR}"
PORTLIBS_URL="https://github.com/PacBrew/ps4-openorbis-portlibs.git"
FONT_URL="https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.tar.bz2"
PROJ="$(cd "$(dirname "$0")" && pwd)"

log() { printf '\033[1;36m[gulldw]\033[0m %s\n' "$*"; }
die() { printf '\033[1;31m[gulldw] ERROR:\033[0m %s\n' "$*" >&2; exit 1; }

INSTALL_DEPS=0
WITH_CURL=0
WITH_SDL2=0
SKIP_PKG=0
for arg in "$@"; do
  case "$arg" in
    --install-deps) INSTALL_DEPS=1 ;;
    --with-curl) WITH_CURL=1 ;;
    --with-sdl2) WITH_SDL2=1 ;;
    --skip-pkg) SKIP_PKG=1 ;;
    *) die "unknown option: $arg" ;;
  esac
done

# ---------------------------------------------------------------------------
# 0. host prerequisites
# ---------------------------------------------------------------------------
if [[ "$INSTALL_DEPS" == 1 ]]; then
  if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y build-essential curl git tar gzip cmake ninja-build \
      python3 autoconf automake libtool pkg-config
  elif command -v pacman >/dev/null 2>&1; then
    sudo pacman -S --needed --noconfirm base-devel curl git cmake ninja python3
  else
    log "no apt/pacman found - assuming base build tools are present"
  fi
fi

for tool in curl tar gzip make python3 clang clang++ ld.lld; do
  command -v "$tool" >/dev/null 2>&1 || die "missing tool: $tool (install clang+lld, see docs/BUILDING.md)"
done

# ---------------------------------------------------------------------------
# 1. OpenOrbis toolchain
# ---------------------------------------------------------------------------
if [[ -x "$TC_DIR/bin/linux/PkgTool.Core" || -f "$TC_DIR/link.x" ]]; then
  log "toolchain found at $TC_DIR"
else
  log "installing OpenOrbis toolchain $TC_VERSION into $TC_DIR"
  TMP=$(mktemp -d)
  curl -fL "$TC_URL" -o "$TMP/tc.tar.gz" || die "toolchain download failed"
  sudo mkdir -p "$TC_DIR"
  [[ -d "$TC_DIR" && $(ls -A "$TC_DIR" 2>/dev/null | wc -l) -gt 0 ]] && die "$TC_DIR exists and is not empty"
  sudo tar xzf "$TMP/tc.tar.gz" -C "$TC_DIR"
  # release tarball nests the toolchain under OpenOrbis/PS4Toolchain - flatten
  if [[ ! -f "$TC_DIR/link.x" && -d "$TC_DIR/OpenOrbis/PS4Toolchain" ]]; then
    sudo cp -a "$TC_DIR/OpenOrbis/PS4Toolchain/." "$TC_DIR/"
    sudo rm -rf "$TC_DIR/OpenOrbis"
  fi
  [[ -f "$TC_DIR/link.x" ]] || die "unexpected toolchain layout in $TC_DIR (no link.x)"
  [[ -f "$TC_DIR/lib/crt1.o" ]] || die "toolchain incomplete: lib/crt1.o missing"
  rm -rf "$TMP"
fi
export OO_PS4_TOOLCHAIN="$TC_DIR"

# Locate the tool binaries (release layout: bin/linux/..., bin/macos/...)
TCBIN=""
for c in "$TC_DIR/bin/linux" "$TC_DIR/bin/macos" "$TC_DIR/bin"; do
  [[ -d "$c" ]] && TCBIN="$c" && break
done
[[ -n "$TCBIN" && -d "$TCBIN" ]] || die "cannot find $TC_DIR/bin/{linux,macos}"
log "using toolchain binaries from $TCBIN"
export PATH="$TCBIN:$PATH"

# ---------------------------------------------------------------------------
# 2. fonts + assets
# ---------------------------------------------------------------------------
if [[ ! -f "$PROJ/assets/fonts/DejaVuSans.ttf" ]]; then
  log "fetching UI font (DejaVuSans.ttf)"
  TMP=$(mktemp -d)
  curl -fL "$FONT_URL" -o "$TMP/dejavu.tar.bz2" \
    || die "font download failed - place any TTF at assets/fonts/DejaVuSans.ttf"
  tar xjf "$TMP/dejavu.tar.bz2" -C "$TMP" \
    || die "font archive extraction failed"
  cp "$TMP"/dejavu-fonts-ttf-*/ttf/DejaVuSans.ttf "$PROJ/assets/fonts/DejaVuSans.ttf" \
    || die "DejaVuSans.ttf not found inside the archive"
  rm -rf "$TMP"
fi
[[ -f "$PROJ/sce_sys/icon0.png" ]] || python3 "$PROJ/tools/make_icon.py" "$PROJ/sce_sys/icon0.png"

# ---------------------------------------------------------------------------
# 3. optional libcurl port (HTTPS support)
# ---------------------------------------------------------------------------
if [[ "$WITH_CURL" == 1 && ! -f "$TC_DIR/lib/libcurl.a" ]]; then
  log "building libcurl port (takes a few minutes)"
  TMP=$(mktemp -d)
  git clone --depth 1 "$PORTLIBS_URL" "$TMP/ports" || die "portlibs clone failed"
  if [[ -d "$TMP/ports/ports/curl" ]]; then
    make -C "$TMP/ports/ports/curl" -j"$(nproc)" install \
      OO_PS4_TOOLCHAIN="$TC_DIR" || die "curl port build failed"
  else
    log "curl port not found in portlibs layout - building skipped"
    log "  (looked for $TMP/ports/ports/curl)"
  fi
  rm -rf "$TMP"
fi

# ---------------------------------------------------------------------------
# 3b. optional SDL-PS4 port (Piglet GLES renderer)
# ---------------------------------------------------------------------------
# The toolchain's bundled libSDL2.a (2020 OpenOrbis VideoOut port) crashes on
# firmware 13.x inside SDL_Init (CE-34878-0). The bucanero SDL-PS4 port is
# what shipped homebrew uses there; CI builds it automatically, local builds
# opt in with --with-sdl2 (overwrites $TC_DIR/lib/libSDL2.a).
if [[ "$WITH_SDL2" == 1 ]]; then
  log "building SDL-PS4 port (Piglet GLES renderer)"
  TMP=$(mktemp -d)
  git clone --depth 1 -b ps4 "https://github.com/bucanero/SDL-PS4.git" "$TMP/sdl2" \
    || die "SDL-PS4 clone failed"
  OO_PS4_TOOLCHAIN="$TC_DIR" cmake -S "$TMP/sdl2" -B "$TMP/sdl2/orbis" \
    --toolchain "$TMP/sdl2/cmake/openorbis.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DHAVE_GCC_WERROR_DECLARATION_AFTER_STATEMENT=FALSE \
    || die "SDL-PS4 cmake configure failed"
  cmake --build "$TMP/sdl2/orbis" -j"$(nproc)" || die "SDL-PS4 build failed"
  cp "$TMP/sdl2/orbis/libSDL2.a" "$TC_DIR/lib/libSDL2.a" \
    || die "cannot install libSDL2.a into the toolchain"
  log "libSDL2.a installed into $TC_DIR/lib"
  rm -rf "$TMP"
fi

# ---------------------------------------------------------------------------
# 4. compile
# ---------------------------------------------------------------------------
cd "$PROJ"

# PkgTool.Core is a .NET Core 3.x tool: needs OpenSSL 1.1 libs at runtime.
# Modern Debian/Ubuntu only ship libssl3, so fetch libssl1.1 locally if the
# system does not provide it (no root required).
if ! ldd "$TCBIN/PkgTool.Core" 2>/dev/null | grep -q libssl; then
  SSL11_FOUND=0
  for d in /usr/lib/x86_64-linux-gnu /lib/x86_64-linux-gnu /usr/lib64 "$TC_DIR/lib" \
           "${LD_LIBRARY_PATH:-//}"; do
    [[ -f "$d/libssl.so.1.1" ]] && SSL11_FOUND=1 && break
  done
  if [[ "$SSL11_FOUND" == 0 ]]; then
    log "fetching libssl1.1 for PkgTool.Core (local, no root)"
    DEPS="$PROJ/build/deps"
    mkdir -p "$DEPS"
    curl -sfL "http://archive.ubuntu.com/ubuntu/pool/main/o/openssl/libssl1.1_1.1.1f-1ubuntu2_amd64.deb" \
      -o "$DEPS/libssl1.1.deb" \
      || curl -sfL "http://security.ubuntu.com/ubuntu/pool/main/o/openssl/libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb" \
      -o "$DEPS/libssl1.1.deb" \
      || die "cannot fetch libssl1.1 - install it manually or point LD_LIBRARY_PATH at it"
    ar x "$DEPS/libssl1.1.deb" data.tar.xz
    tar xJf data.tar.xz -C "$DEPS" ./usr/lib/x86_64-linux-gnu 2>/dev/null || tar xJf data.tar.xz -C "$DEPS"
    find "$DEPS/usr" -name "libssl.so.1.1" -o -name "libcrypto.so.1.1" \
      | xargs -I{} cp {} "$DEPS/"
    export LD_LIBRARY_PATH="$DEPS:${LD_LIBRARY_PATH:-}"
    log "using local OpenSSL 1.1: $DEPS"
  fi
fi
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1

log "compiling GullDW"
make -j"$(nproc)"

# link verification
for o in build/*.o; do
  [[ -s "$o" ]] || die "empty object file: $o"
done
[[ -s build/gulldw.elf ]] || die "link produced no ELF - check the errors above"
[[ -s eboot.bin ]] || die "create-fself produced no eboot.bin"
log "link OK: build/gulldw.elf + eboot.bin"

# ---------------------------------------------------------------------------
# 5. package
# ---------------------------------------------------------------------------
if [[ "$SKIP_PKG" == 0 ]]; then
  make
  PKG="$(ls -1 *.pkg 2>/dev/null | head -n1)"
  [[ -n "$PKG" && -s "$PKG" ]] || die "pkg build failed"
  log "BUILD COMPLETE: $PROJ/$PKG ($(du -h "$PKG" | cut -f1))"
  log "install via: Settings > Debug Settings > Game > Package Installer (USB or /data/pkg)"
else
  log "BUILD COMPLETE (compile only, --skip-pkg)"
fi
