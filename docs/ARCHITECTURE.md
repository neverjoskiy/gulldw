# GullDW — Architecture Overview

This document explains how the pieces of GullDW interact: the download engine,
the shared-file write strategy, the web remote, the SDL2 UI, and the package
installation path.

## 1. Process model

`main.cpp` starts, in order:

1. `mkdir -p /data/pkg` (0777) and `/data/gulldw` — the only two writable
   locations the app needs. `/data/pkg` holds the downloaded packages and the
   `.gulldw` resume metadata; `/data/gulldw` holds the log and the library
   file of previously completed downloads.
2. File logger (`/data/gulldw/gulldw.log`).
3. IP discovery (`net_util`) — UDP `connect()` + `getsockname()` trick first
   (zero dependencies), `sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS)`
   as fallback.
4. `httpx::init_global()` (curl global init when built with libcurl).
5. `dl::Downloader::init()` — scans `/data/pkg/*.gulldw` and turns each
   metadata file into a `Stopped` (resumable) job; also loads the completed
   library so finished packages remain visible across restarts.
6. `web::WebServer::start(&downloader, 8080)` — accept loop thread.
7. `ime::init()` — loads libSceCommonDialog/libSceImeDialog/libSceIme and
   initializes the common-dialog system (best effort).
8. `ui::run()` — the SDL2 event/render loop; blocks until the user presses
   OPTIONS.
9. Shutdown: stop web server, `Downloader::shutdown()` (sets the cancel flag
   on every active job so workers persist their meta files and exit), curl
   cleanup, close log.

Threading summary:

| Thread | Role |
|---|---|
| main / UI | SDL2 events + rendering (15 fps), IME polling, controller actions |
| web accept | blocking `accept()` loop |
| web conn (per request) | parse request, build response, short-lived |
| job setup (per job) | URL probe, segment split, `ftruncate` preallocation |
| worker N (per job) | one HTTP connection, streams one segment at a time |

Shared state is guarded by two mutexes (`Downloader::jobsM` for the job map,
`Job::segM` for segment table) plus `std::atomic` counters. No lock is held
while doing socket I/O.

## 2. Download engine (`downloader.cpp`)

### Segment model

```
file:  [ --------------------------------------------------------- ]
        seg0     seg1     seg2     ...            segN (nseg = threads*3, ≤ 64,
        2 MB minimum per segment, last segment absorbs rounding)
```

- If the server answers `Range: bytes=0-0` with `206 + Content-Range` (probed
  on add), the file is split into `threads*3` segments (clamped 1..64, each
  ≥ 2 MB). If ranges are unsupported, the job degrades to a single-threaded
  stream (and if the size is unknown, it downloads until EOF and records the
  real size).
- Each worker loops: claim the first unfinished segment under `segM`, then run
  `GET <url> Range: bytes=(start+done)-(end)`. The HTTP engine follows
  redirects (301/302/303/307/308, up to 5), decodes both `Content-Length` and
  `chunked` bodies, and honors a 416 as "already complete".
- Per-segment retries: up to 4 attempts with a 2 s backoff. A segment that
  exhausts its attempts fails the job (state `FAILED`, meta kept so the user
  can resume later).

### Shared file writes (why pwrite)

All workers share ONE file descriptor opened `O_WRONLY|O_CREAT`. Every chunk
is written with:

```c
pwrite(fd, buf, n, (off_t)absolute_offset);
```

`pwrite()` takes the offset as a parameter, so the file position is never
shared or mutated between threads — on FreeBSD (the PS4's kernel lineage)
each `pwrite` is a single syscall with an explicit offset and is safe to call
concurrently. There is no `lseek` shared-state race, no `O_APPEND` surprises,
and no separate-fd juggling. Before the workers start, the coordinator calls
`ftruncate(fd, total)` to pre-allocate the file on the HDD so segments can be
written at their exact offsets in any order (sparse file, filled in place).

Completion: the last worker to see an all-finished segment table calls
`fsync`, closes the fd, deletes the `.gulldw` meta, appends the file to
`/data/gulldw/library.txt`, and flips the job to `DONE`.

### Resume metadata

`<target>.gulldw` is a small line-based file, rewritten atomically
(`write-to-tmp` + `rename`) whenever a segment completes, and at most every
1.5 s otherwise:

```
gulldw_v1
url <full url>
name <file name>
total <n>
threads <n>
ranges 1
sizeknown 1
seg 0 0 10485759 10485759 1      ← start end done finished
seg 1 10485760 20971519 3145728 0 ← partially done, resumes at 10485760+3145728
...
```

Resuming re-reads this file, re-opens the target, and starts each unfinished
segment at `start + done` — even a half-written segment continues instead of
restarting. On app start, `scan_resume_metas()` finds orphaned meta files and
offers them as `Stopped` rows in the UI.

### Speed / ETA

The UI and the web API both obtain snapshots through `Downloader::list()`,
which internally samples each job's `downloaded` counter against a monotonic
clock (300 ms gate) and stores a smoothed `speedBps`. ETA = remaining / speed.

## 3. HTTP engine (`http_client.cpp`)

- **Plain HTTP**: raw POSIX sockets, exactly like the OpenOrbis
  `samples/networking` app (no net-module init is required in app context).
  Non-blocking `connect()` + `select()` with a 20 s timeout, 15 s
  send/receive timeouts, `SO_NOSIGPIPE`/`MSG_NOSIGNAL` guards, manual
  `recv`-loop header parsing, redirect handling, `Content-Length` /
  `chunked` / stream-until-EOF body modes, and cancel-through-callback
  (returning `false` from `on_body` closes the socket and unwinds).
- **HTTPS**: delegated to libcurl when the build detects
  `$OO_PS4_TOOLCHAIN/lib/libcurl.a` (`-DGULL_HAVE_LIBCURL`): `CURLOPT_RANGE`
  for segments, header callback to capture the final status line, write
  callback that streams into the same `pwrite` path. Without curl, `https://`
  URLs are rejected with a clear message and `http://` keeps working.
- **Probe**: `GET` with `Range: bytes=0-0`; a `206` response means the server
  supports ranges and the `Content-Range` tail carries the total size. A
  `200` means no range support → single-threaded mode.

## 4. Web remote (`webserver.cpp`)

A ~250-line HTTP/1.1 server bound to `0.0.0.0:8080`:

| Route | Purpose |
|---|---|
| `GET /` | embedded dark single-page UI (vanilla JS, no CDNs) |
| `GET /api/status` | JSON snapshot of all jobs (progress, per-worker bars, speed, ETA) |
| `POST /api/add` | `{url, name?, threads}` → starts a download (form/query fallback also accepted) |
| `GET /api/stop?id=` | cancel (keeps resume meta) |
| `GET /api/resume?id=` | continue a stopped/failed job |
| `GET /api/install?id=` | register BGFT install task |
| `GET /api/remove?id=` | drop the entry from the list |
| `GET /api/version` | build info (https support etc.) |

The page polls `/api/status` every second, renders progress bars + per-worker
mini bars + badges, and exposes the same actions as the controller. The
response for `/api/status` embeds the destination path so the user always
knows where the file lands.

## 5. SDL2 UI (`ui.cpp`)

- `SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK)`, `SDL_CreateWindow` 1920×1080,
  `SDL_GetWindowSurface` + `SDL_CreateSoftwareRenderer`,
  `SDL_UpdateWindowSurface` per frame — the exact proven pattern of the
  OpenOrbis SDL2 sample (the znullptr SDL-PS4 port renders over VideoOut).
- DS4 input comes through the joystick API with the port's button indexes
  (`0`=Cross, `1`=Circle, `2`=Square, `3`=Triangle, `4/5`=L1/R1, `9`=OPTIONS,
  `13/14`=Up/Down).
- Text: **SDL2_ttf** when the build links it (`GULL_HAVE_SDL2_TTF`), otherwise
  an embedded **FreeType** renderer (the toolchain ships freetype headers and
  the `libSceFreeType` stub; the `ORBIS_SYSMODULE_FREETYPE_OL` sysmodule is
  loaded like the official sample does). Glyphs are rasterized into ARGB
  surfaces and blitted through the software renderer.
- Layout: top bar (title, web address, thread preset), scrollable job rows
  (name, badge, progress bar, meta line, up to 16 per-thread mini bars),
  footer button hints, dimmed overlay + status while the IME keyboard is up.
- Controller actions: `Cross` install/resume, `Triangle` add URL via IME,
  `Square` stop, `Circle` remove entry, `L1/R1` thread preset, `OPTIONS` exit.

## 6. Package installation (`bgft_installer.cpp`)

Two routes, tried in order:

1. **BGFT storage task** (the PS4's own downloader/installer pipeline):
   - load `/system/common/lib/libSceBgft.sprx` via `sceKernelLoadStartModule`
     and resolve `sceBgftServiceIntInit`,
     `sceBgftServiceIntDownloadRegisterTaskByStorageEx`,
     `sceBgftServiceDownloadGetProgress` with `sceKernelDlsym` (the same
     runtime-loading pattern used by shipping GoldHEN installer homebrew).
   - allocate a 1 MB heap, `sceBgftServiceIntInit`.
   - build the 104-byte `SceBgftDownloadParam` (**ABI-verified**:
     `packageSize` is `uint64` at offset 96 — the OpenOrbis header wrongly
     declares `uint32_t`, so GullDW defines its own struct with
     `static_assert`s) wrapped in the 112-byte `…ByStorageEx` variant with
     `slot = 0`.
   - **Path mapping**: the BGFT service runs outside the app sandbox, so
     `/data/pkg/x.pkg` must be passed as `/user/data/pkg/x.pkg`.
   - `option = 0x10000` (`SCE_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM`),
     `entitlementType = 5`, empty `packageType`/`packageSubType`, display
     name = file name, `packageSize` = real file size.
   - Success ⇒ the PS4 shows the download notification and installs the
     package itself; GullDW polls `sceBgftServiceDownloadGetProgress` for the
     install percentage.
2. **Fallback: `sceAppInstUtilAppInstallPkg`** from
   `/system/common/lib/libSceAppInstUtil.sprx` (direct local install; here the
   *global* `/data/...` path is used).
3. **Last resort (manual)**: the `.pkg` is already in `/data/pkg` — install it
   with Settings → Debug Settings → Game → Package Installer.

Errors are surfaced both in the UI and through `/api/install` so the web user
sees exactly why a registration was refused (e.g. `0x80A3000B` = add-on
content rejected, `0x80020012` = storage path rejected).

## 7. Why the pieces stay decoupled

- The downloader knows nothing about SDL2 or sockets' consumers: it only
  exposes `add/stop/resume/remove/install/list`.
- The HTTP engine is a pure library (`httpx`) used by the downloader; swapping
  raw sockets for curl changes nothing above it.
- The web server and the SDL2 UI are independent clients of the same
  `Downloader` snapshot API, so they always agree on state and neither can
  corrupt the other.
- Everything PS4-specific (`sce*`) lives in `orbis_api`, `ime_dialog`,
  `bgft_installer`, `net_util` and `ui`; the download core compiles against
  plain POSIX only (and is host-tested via `tools/host_test.sh`).
