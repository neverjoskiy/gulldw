# GullDW — PS4 Multi-Thread Downloader

A native PlayStation 4 homebrew application (OpenOrbis PS4 Toolchain, C++17)
that downloads large `.pkg` files over HTTP(S) directly to the PS4's internal
HDD using multiple concurrent connections (HTTP Range requests), and can
trigger their installation via the PS4's own package system.

**Inspired by [AB Download Manager](https://abdownloadmanager.com).**

```
          phone / PC browser                DualShock 4 (Triangle)
                 │  http://<PS4-IP>:8080           │
                 ▼                                 ▼
        ┌──────────────────┐   add url   ┌──────────────────┐
        │  Web server :8080│────────────▶│                  │
        └──────────────────┘             │   Downloader     │
        ┌──────────────────┐             │  N workers/job   │
        │  SDL2 dark UI    │────────────▶│  pwrite / segs   │
        │  (queue, bars)   │             └────────┬─────────┘
        └──────────────────┘                      │ pwrite(fd, ..., offset)
                                                  ▼
                                        /data/pkg/<name>.pkg
                                        /data/pkg/<name>.pkg.gulldw (resume meta)
                                                  │
                                                  ▼  press X / "Install on PS4"
                                    BGFT (sceBgftServiceInt…ByStorageEx)
```

## Features

- **Multi-connection downloads** — file is split into segments; up to 16
  worker threads each stream one segment with `GET … Range: bytes=a-b` and
  write at exact offsets through a single shared `pwrite()`-based file
  descriptor (no corruption).
- **Resume support** — progress metadata (`<name>.pkg.gulldw`) is written
  atomically while downloading and scanned again at app start. Stop a
  download, kill the app, reboot the PS4: re-adding the URL (or pressing X on
  the stopped entry) continues where it left off, down to the byte inside a
  segment.
- **Web remote control** — embedded HTTP server on port **8080**: open
  `http://<PS4-IP>:8080` from any phone/PC on the LAN, paste a URL, pick the
  thread count (1/2/4/8/16), watch live progress bars (per-connection + total),
  speed, ETA, and trigger Stop / Resume / Install.
- **On-screen keyboard** — `Triangle` opens the PS4 system IME keyboard
  (`sceImeDialog`) as the controller-only fallback for entering URLs.
- **Install integration** — `Cross` on a completed item registers the package
  with the PS4 download/install system (BGFT,
  `sceBgftServiceIntDownloadRegisterTaskByStorageEx`, ABI verified against
  shipping homebrew). Fallback: `sceAppInstUtilAppInstallPkg`. If both
  refuse, the `.pkg` stays in `/data/pkg` and can be installed manually via
  **Settings → Debug Settings → Game → Package Installer**.
- **Dark modern UI** — 1080p SDL2 interface (accelerated Piglet GLES renderer
  via the [SDL-PS4](https://github.com/bucanero/SDL-PS4) port) with per-thread
  progress bars, DS4 navigation, total + per-connection speed, ETA and status
  chips.
- **HTTPS** — plain HTTP works with raw POSIX sockets; HTTPS is enabled
  automatically when a `libcurl` static port is present in the toolchain
  (`-DGULL_HAVE_LIBCURL`, see `docs/BUILDING.md`).

## Repository layout

```
GullDW/
├── source/
│   ├── main.cpp              startup glue (storage, log, net, web, UI)
│   ├── downloader.hpp/.cpp   job queue, segments, workers, resume meta, speed/ETA
│   ├── http_client.hpp/.cpp  HTTP/1.1 range engine (raw sockets) + libcurl for https
│   ├── webserver.hpp/.cpp    port 8080 server + embedded single-page web UI
│   ├── ui.hpp/.cpp           SDL2 dark UI, DS4 navigation, FreeType/SDL2_ttf text
│   ├── bgft_installer.hpp/.cpp  BGFT + AppInstUtil package installation
│   ├── ime_dialog.hpp/.cpp   sceImeDialog on-screen keyboard wrapper
│   ├── net_util.hpp/.cpp     IP discovery + connect-with-timeout
│   ├── orbis_api.hpp/.cpp    direct imports + loadStartModule/dlsym helpers
│   ├── json.hpp/.cpp         minimal JSON parser/writer (REST API)
│   ├── log.hpp/.cpp          file logger (/data/gulldw/gulldw.log)
│   └── util.hpp/.cpp         strings, URL/file helpers, formatting
├── tools/
│   ├── make_icon.py          generates sce_sys/icon0.png (512x512 RGB PNG)
│   ├── host_test.cpp/.sh     host-side unit tests (g++, no SDK needed)
├── assets/fonts/DejaVuSans.ttf   UI font (DejaVu, free license)
├── sce_sys/                  package metadata (icon0.png, param.sfo at build)
├── Makefile                  compile → link → create-fself → create-gp4 → pkg
├── build.sh                  one-shot: deps + toolchain + ports + build + pkg
├── .github/workflows/build.yml   CI: builds the .pkg on every push
├── docs/ARCHITECTURE.md      how the pieces interact
├── docs/BUILDING.md          step-by-step build guide (Linux + GitHub Actions)
├── docs/USAGE.md             install on PS4 + daily usage guide
└── docs/TROUBLESHOOTING.md   corrupted-data / install / transfer diagnostics (RU)
```

## Quick start (full guide in `docs/BUILDING.md`)

```bash
# Debian/Ubuntu
sudo apt install build-essential clang lld curl git python3 libssl1.1
./build.sh                    # toolchain (auto-download) + assets + compile + pkg
# → IV0000-GULL00001_00-GULLDWPKG0000000.pkg
```

Or push the repo to GitHub — Actions builds `GullDW-pkg` on every commit.

## Quick start (PS4, full guide in `docs/USAGE.md`)

1. Copy `IV0000-GULL00001_00-GULLDWPKG0000000.pkg` to a USB drive (exFAT/FAT32).
2. On the PS4 (GoldHEN): **Settings → Debug Settings → Game → Package Installer** → install it.
3. Launch **GullDW** on the PS4. The UI shows the web address, e.g.
   `http://192.168.1.42:8080`.
4. From phone/PC: open that address, paste a `.pkg` URL, choose threads, **Start
   Download**. Or press `Triangle` on the PS4 to type a URL with the system keyboard.
5. When a row says *READY TO INSTALL*, press `Cross` (or hit **Install on PS4** in
   the browser) — the PS4 installs the package through its own notification-based
   installer.

> If the PS4 reports **"The application data is corrupted / Данные приложения
> повреждены"**, see `docs/TROUBLESHOOTING.md` — the most common cause is
> launching the app before GoldHEN is active (the exploit must be re-run after
> every reboot).

## Verification status

- Compiled and linked with the real **OpenOrbis Toolchain** (illusion0001
  build 0.0.1.416): **zero errors, zero warnings**.
- `eboot.bin` produced by `create-fself` (paid `0x3800000000000011`,
  `--authinfo` from `tools/authinfo.hex` — the flatz `ps4_remote_pkg_installer`
  permission profile; an empty authinfo is rejected by 13.x firmware with
  "The application data is corrupted", see `docs/TROUBLESHOOTING.md` §1.10),
  package produced by `create-gp4` + `PkgTool.Core pkg_build` — the exact flow
  of the official OpenOrbis samples.
- Host unit tests for the pure-logic helpers pass (`tools/host_test.sh`).
- `tools/verify_pkg.py` validates the artifact (24 checks incl. the eboot
  authinfo presence). Reference artifact of the pre-authinfo build:
  `GullDW-1.00-gulldw.pkg` = 6 619 136 bytes,
  SHA-256 `fbd1d4bf23621b235e76228c34c38b6c83ea313cd0c4ce3253e8d9b1dc89b258`;
  fresh CI builds have a different size/hash — verify with
  `tools/verify_pkg.py` before transferring to the PS4 (see
  `docs/TROUBLESHOOTING.md` §1.3).
- BGFT ABI (104-byte param struct, `packageSize` at offset 96), IME dialog
  struct (0x60 bytes), storage-path mapping (`/data/...` → `/user/data/...`)
  cross-checked against the ABI of a shipping GoldHEN installer homebrew.

## License

MIT for the GullDW sources. Bundled font: DejaVu Sans (free license, see
`assets/fonts/`). This project is not affiliated with Sony. Homebrew only.
