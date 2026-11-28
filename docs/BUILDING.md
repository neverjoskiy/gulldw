# GullDW — Compilation Guide

Two supported paths: a local Linux build (Arch/Debian/Ubuntu) or GitHub
Actions (push-and-forget). Both produce the same installable
`IV0000-GULL00001_00-GULLDWPKG0000000.pkg`.

The whole pipeline is verified against the real **OpenOrbis PS4 Toolchain**
(illusion0001 build **0.0.1.416**): the code compiles and links with **zero
errors and zero warnings**, `create-fself` produces `eboot.bin`, and
`create-gp4` + `PkgTool.Core pkg_build` produce the final `.pkg`.

> **Why not the official v0.5.4 release?** Its `create-fself` does not accept
> `--authinfo` and bakes an EMPTY permission profile (all-zero signature
> region) into `eboot.bin`. Current firmware (13.x with recent GoldHEN)
> rejects such SELFs at launch with "The application data is corrupted" —
> while `pkg` files themselves remain cryptographically valid. The Makefile
> therefore passes `--authinfo` from `tools/authinfo.hex` (the well-known
> permission profile of flatz's `ps4_remote_pkg_installer`, the same one
> shipped by working homebrew) and the build scripts install the
> illusion0001 toolchain build, whose `create-fself` supports the flag.

---

## 1. Local build (Debian / Ubuntu)

### Step 1 — host tools

```bash
sudo apt update
sudo apt install -y build-essential clang lld curl git python3 libssl1.1
```

Notes:
- `clang` + `lld` are the compiler/linker (the OpenOrbis toolchain ships the
  PS4 headers, stub libs and packaging tools but not clang itself).
- `libssl1.1` is needed at runtime by `PkgTool.Core` (a .NET Core 3.x tool).
  On distros that only ship OpenSSL 3, `build.sh` fetches libssl1.1 into
  `build/deps` automatically and points `LD_LIBRARY_PATH` at it — no root
  required.

Arch Linux equivalent:

```bash
sudo pacman -S --needed base-devel clang lld curl git python3
```

### Step 2 — one-shot build

```bash
cd GullDW
./build.sh
```

`build.sh` does everything:

1. downloads/installs the OpenOrbis toolchain (illusion0001 build `0.0.1.416`)
   into `/opt/openorbis` (set `OO_PS4_TOOLCHAIN` to override the location);
2. `--with-sdl2` (needed for firmware 13.x — see below): builds the
   [SDL-PS4](https://github.com/bucanero/SDL-PS4) port (Piglet GLES renderer)
   and replaces the toolchain's bundled `libSDL2.a` with it;
3. fetches the UI font (DejaVu Sans) into `assets/fonts/`;
3. regenerates `sce_sys/icon0.png` via `tools/make_icon.py`;
4. compiles all sources (`make -j`), links `build/gulldw.elf`, runs
   `create-fself` → `eboot.bin`;
5. generates `pkg.gp4` with `create-gp4`, builds `param.sfo` with
   `PkgTool.Core sfo_new/sfo_setentry`, and produces the final `.pkg` with
   `PkgTool.Core pkg_build`;
6. verifies every artifact exists and prints the result.

Optional flags:

```bash
./build.sh --install-deps   # also apt/pacman install the host prerequisites
./build.sh --with-curl      # clone + build the libcurl port for https:// support
./build.sh --skip-pkg       # compile + link only (no .pkg)
```

### Step 3 — manual build (what the script runs)

```bash
export OO_PS4_TOOLCHAIN=/opt/openorbis
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1   # PkgTool without ICU

# assets (idempotent)
python3 tools/make_icon.py sce_sys/icon0.png
# place a TTF at assets/fonts/DejaVuSans.ttf if it is not there already

# compile + link + fake-sign
make -j"$(nproc)"          # builds build/*.o → build/gulldw.elf → eboot.bin

# packaging (param.sfo + pkg.gp4 + .pkg)
make                       # remaining targets

# expected output
ls -la eboot.bin build/gulldw.elf *.pkg
# eboot.bin                        ~2.9 MB  (fake-signed SELF)
# build/gulldw.elf                 ~3.4 MB  (linked ELF)
# IV0000-GULL00001_00-GULLDWPKG0000000.pkg  ~6.6 MB
```

`make clean` removes all intermediates.

### Verifying zero linker errors

The build fails loudly if anything is missing (`set -e` in `build.sh`, plus
explicit artifact checks). To inspect the link result:

```bash
$OO_PS4_TOOLCHAIN/bin/linux/readoelf build/gulldw.oelf   # OELF inspector
strings -a build/gulldw.oelf | grep -E '^libSce'          # import table
```

You should see all imported system modules: `libkernel`,
`libSceUserService`, `libSceVideoOut`, `libSceAudioOut`, `libScePad`,
`libSceSysmodule`, `libSceFreeType`, `libSDL2`, `libSceImeDialog`,
`libSceCommonDialog`, `libSceNetCtl`, `libSceSystemService`, `libSceNet`.
(`libSceBgft` / `libSceAppInstUtil` are intentionally resolved at runtime via
`sceKernelLoadStartModule` + `sceKernelDlsym` so the app still boots on
setups where those services are unavailable.)

### Pure-logic unit tests (no PS4 SDK needed)

```bash
tools/host_test.sh
```

Compiles `util.cpp` + `json.cpp` with the host g++ and checks URL/file-name
sanitization, UTF-16/UTF-8 conversion, JSON round-trips and atomic file
writes.

---

## 2. Enabling HTTPS (optional libcurl port)

Without extra steps GullDW handles `http://` perfectly and refuses
`https://` with a clear message. To add TLS support:

1. Clone the PacBrew portlibs:
   ```bash
   git clone --depth 1 https://github.com/PacBrew/ps4-openorbis-portlibs
   ```
2. Build the curl port into the toolchain (their Makefile installs headers
   and static libs into `$OO_PS4_TOOLCHAIN`):
   ```bash
   cd ps4-openorbis-portlibs/ports/curl   # path per repo layout
   make -j"$(nproc)" install OO_PS4_TOOLCHAIN=/opt/openorbis
   ```
3. Rebuild GullDW — the Makefile auto-detects `lib/libcurl.a` and adds
   `-lcurl -DGULL_HAVE_LIBCURL`. The web UI's `/api/version` will then report
   `"https":"yes"`.

Any community libcurl port works as long as it installs
`$OO_PS4_TOOLCHAIN/lib/libcurl.a` and headers under
`$OO_PS4_TOOLCHAIN/include`.

---

## 3. GitHub Actions build

`.github/workflows/build.yml` builds the `.pkg` on every push:

1. `ubuntu-22.04` runner, installs `clang`, `lld`, `cmake`, `libssl1.1`;
2. downloads/caches the OpenOrbis toolchain 0.0.1.416 (`/opt/openorbis`);
3. builds/caches the [SDL-PS4](https://github.com/bucanero/SDL-PS4) port and
   installs its `libSDL2.a` into the toolchain (the bundled 2020 libSDL2
   crashes on firmware 13.x — see `docs/TROUBLESHOOTING.md` §6.1);
4. builds/caches zlib + mbedtls + curl per the PacBrew portlibs PKGBUILD
   recipes and installs them into the toolchain — HTTPS downloads work
   (`GULL_HAVE_LIBCURL` is detected by the Makefile, static deps
   `-lmbedtls -lmbedx509 -lmbedcrypto -lz` are linked after `-lcurl`);
5. fetches DejaVu Sans, regenerates `icon0.png`;
6. runs `tools/host_test.sh`;
7. `make -j` → artifact upload **GullDW-pkg** (`*.pkg` + `eboot.bin` +
   `build/gulldw.map` — the linker map, for symbolizing crash addresses).

Download the artifact from the run's *Summary* page — no local setup needed.

---

## 4. Troubleshooting

| Symptom | Fix |
|---|---|
| `OO_PS4_TOOLCHAIN is not set` | `export OO_PS4_TOOLCHAIN=/opt/openorbis` |
| `ld.lld: unable to find library -lSDL2` | toolchain layout mismatch — confirm `$OO_PS4_TOOLCHAIN/lib/libSDL2.a` exists |
| `missing tool: clang` / `ld.lld` | install clang + lld (Step 1) |
| `Couldn't find a valid ICU package` from PkgTool | keep `DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1` (Makefile sets it) |
| `No usable version of libssl was found` | install libssl1.1 or let `build.sh` fetch it into `build/deps` |
| `unexpected toolchain layout` from build.sh | re-run `./build.sh` with an empty `$TC_DIR` — the release tarball nests the toolchain under `OpenOrbis/PS4Toolchain`, `build.sh` flattens it automatically |
| `create-fself: unrecognized option '--authinfo'` | your toolchain is older than illusion0001 build 0.0.1.416 — reinstall it via `./build.sh` or the CI workflow |
| Font warnings / no text in UI | ensure `assets/fonts/DejaVuSans.ttf` is committed before `make` — the file is packed into the pkg |
