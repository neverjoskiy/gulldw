# GullDW — PS4 Installation & Usage Guide

Target: a jailbroken PS4 (Pro included) running **GoldHEN**. GullDW is a
standard homebrew `.pkg` app, so it installs and runs like any other
GoldHEN homebrew on all GoldHEN-supported firmwares (6.72 through 12.02+ —
whatever your GoldHEN version supports).

---

## 1. Installing GullDW on the PS4

You built or downloaded `IV0000-GULL00001_00-GULLDWPKG0000000.pkg`. Pick any
of these methods:

### Method A — USB stick (recommended)

1. Format a USB stick as **exFAT** or **FAT32** (MBR partition table).
2. Copy `IV0000-GULL00001_00-GULLDWPKG0000000.pkg` to the **root** of the stick.
3. Insert it into any USB port of the PS4.
4. On the XMB: **Settings → Debug Settings → Game → Package Installer**
   (GoldHEN exposes this menu; on some setups it is under
   *GoldHEN menu → Debug Settings → Package Installer*).
5. Select *Install Package File (USB)* / the listed package and press `Cross`.
6. GullDW appears on the home screen with its orange arrow icon.

### Method B — via FTP (no USB stick)

1. Start your FTP homebrew of choice (e.g. FTPSrv / FTP client built into
   ezRemote Client) on the PS4.
2. From your PC, upload `IV0000-GULL00001_00-GULLDWPKG0000000.pkg` to
   `/data/pkg`.
3. Install it the same way as in Method A steps 4–6 (the debug package
   installer can list packages from `/data/pkg` on GoldHEN setups; otherwise
   use a USB stick for the initial app install).

### First launch

The app needs **network + a signed-in user** (for the install APIs):

1. Make sure the PS4 is connected to your LAN (Wi-Fi or Ethernet).
2. Launch **GullDW**. On first launch it:
   - creates `/data/pkg` (the download destination) and `/data/gulldw`,
   - detects the console IP and shows the **web remote address** in the top
     bar of the UI, e.g. `Web remote: http://192.168.1.42:8080`,
   - starts the built-in web server on port **8080**.

---

## 2. Sending download links from a PC / phone (the easy way)

1. Open the address shown in the UI from any browser on the same network —
   phone, tablet, laptop: `http://<PS4-IP>:8080`.
2. You get a dark single-page manager (AB Download Manager style):
   - **Add download** card: paste the direct `.pkg` URL, optionally set a
     file name, pick the thread count (**1 / 2 / 4 / 8 / 16 connections**),
     press **Start Download**.
   - **Downloads** list: live total progress bar, per-connection mini bars,
     downloaded / total size, percentage, **speed in MB/s**, **ETA**, status
     badges, and per-job actions (**Stop**, **Resume**, **Install on PS4**,
     **Remove**).
3. Keep the page open while downloading (it polls every second; closing it
   does NOT stop the download — the PS4 app keeps running).

> Where do I get direct `.pkg` URLs? Any URL that serves the package file
> directly (`…/gameupdate/…pkg`, CDN links, your own NAS). URLs that lead to
> HTML pages (store pages, link protectors) will fail with an HTTP error —
> the app reports the server's status code.

### Download destination

All files land in **`/data/pkg/<name>.pkg`** on the internal HDD. The file is
pre-allocated to its final size, so the free-space check happens immediately.

---

## 3. Using the DualShock 4 (controller-only workflow)

| Button | Action |
|---|---|
| `Up / Down` | move the selection through downloads |
| `Triangle` | open the **PS4 system keyboard** (`sceImeDialog`) to type/paste a URL; press Go to start the download with the current thread preset |
| `Cross (X)` | context action: **install** a finished item, **resume** a stopped/failed one |
| `Square` | stop the selected running download (progress is saved, resumable) |
| `Circle` | remove the selected entry from the list (files stay on disk) |
| `L1 / R1` | change the thread preset used by the keyboard flow (1/2/4/8/16) |
| `OPTIONS` | exit GullDW (active downloads are finalized into resumable state first) |

Each row shows: file name, state badge, total progress bar, size/percent/
speed/ETA meta line and up to **16 per-connection mini progress bars**.

---

## 4. Installing the downloaded `.pkg` files

Once a row shows **READY TO INSTALL**:

1. Press `Cross` on the PS4 (or click **Install on PS4** in the web UI).
2. GullDW registers the package with the PS4's own install system (BGFT
   storage task). The console shows the standard *"Downloading…"* →
   *"Installing…"* notification flow; the UI switches the row to
   **INSTALLING** with the install percentage.
3. When it finishes, the content appears on the home screen as usual.

Fallbacks (handled automatically, in order):

1. If BGFT registration is refused, GullDW tries
   `sceAppInstUtilAppInstallPkg` (direct local install).
2. If both fail, the row shows **INSTALL FAILED** with the error code, and
   the package file stays in `/data/pkg`. Install it manually:
   **Settings → Debug Settings → Game → Package Installer** (it can pick up
   packages from `/data/pkg` on GoldHEN) — or move it to a USB stick and use
   Method A above.

> Tip: only queue installs while the console is idle. If a game is running,
> BGFT may defer the install until it closes.

---

## 5. Resume behavior (interruption-proof downloads)

- Pressing `Square`, losing network, rebooting the PS4 or closing the app
  mid-download leaves `<name>.pkg.gulldw` next to the partial file.
- On the next start, GullDW lists the orphaned download as **STOPPED –
  RESUMABLE** with the exact progress.
- Resume with `Cross` (or re-add the same URL in the web UI — it is detected
  automatically). Downloads continue **byte-accurately inside the segment**,
  not just from the last completed segment.
- Only after 100 % completion is the metadata file deleted and the package
  added to the library (`/data/gulldw/library.txt`), so finished packages
  stay visible (and re-installable) across restarts.

---

## 6. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Web page does not open | phone/PC not on the same network; VPN on the phone; wrong IP — check the top bar in the app or the log (`/data/gulldw/gulldw.log` via FTP) |
| `probe failed: …` on add | server does not allow direct GET (HTML page, hotlink protection, geo-block). Try the direct file URL |
| HTTPS rejected | this build has no libcurl — use `http://` mirrors or rebuild with `--with-curl` (see `docs/BUILDING.md`) |
| Download stalls / fails with `receive failed` | server-side timeout or rate limit; lower the thread count; resume picks up automatically |
| Install fails `0x80A3000B` / `0x80A30004` | the package is an add-on whose base game is missing or incompatible — download/verify the base first |
| Install fails `0x80020012` | storage path rejected by firmware — install manually via Debug Settings → Package Installer |
| No text in the UI | the pkg was built without the font — rebuild with `assets/fonts/DejaVuSans.ttf` present |
| Keyboard does not open | some firmwares need the user to be signed in; GullDW logs the IME error in the log; the web UI always works |
| App exits immediately | make sure GoldHEN is active and the app was installed from the pkg (not run from an ELF loader); check `/data/gulldw/gulldw.log` |

---

## 7. Daily-driver tips

- **Thread count**: 4–8 connections saturate a gigabit LAN with most CDNs;
  16 helps on slow per-connection servers, but can hurt on cheap routers.
- **Multiple downloads**: GullDW queues as many jobs as you add; each gets
  its own worker pool, so 2×8 connections = 16 concurrent sockets.
- **Free space**: packages are pre-allocated; a 60 GB game needs 60 GB free
  *plus* what the install itself will need.
- **Log**: `/data/gulldw/gulldw.log` (fetch via FTP) records every probe,
  segment retry, BGFT result code and crash context — include it when
  reporting issues.
