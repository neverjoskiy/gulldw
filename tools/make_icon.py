#!/usr/bin/env python3
"""Generates sce_sys/icon0.png (512x512, 24-bit RGB, no alpha) for GullDW.

The PS4 package spec requires a 24-bit PNG without alpha transparency,
so this script writes raw RGB rows. Pure stdlib (zlib) implementation.
"""
import struct
import sys
import zlib

W = H = 512

# Palette (dark modern UI theme)
BG_TOP = (15, 18, 25)       # #0F1219
BG_BOT = (27, 34, 48)       # #1B2230
ACCENT = (232, 115, 74)     # #E8734A (orange)
ACCENT2 = (56, 189, 248)    # #38BDF8 (sky blue)
WHITE = (240, 244, 250)     # #F0F4FA


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def in_rect(x, y, rx, ry, rw, rh):
    return rx <= x < rx + rw and ry <= y < ry + rh


def in_circle(x, y, cx, cy, r):
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def rounded_rect(x, y, rx, ry, rw, rh, r):
    if not (rx <= x < rx + rw and ry <= y < ry + rh):
        return False
    # corners
    if x < rx + r and y < ry + r:
        return (x - (rx + r)) ** 2 + (y - (ry + r)) ** 2 <= r * r
    if x >= rx + rw - r and y < ry + r:
        return (x - (rx + rw - r - 1)) ** 2 + (y - (ry + r)) ** 2 <= r * r
    if x < rx + r and y >= ry + rh - r:
        return (x - (rx + r)) ** 2 + (y - (ry + rh - r - 1)) ** 2 <= r * r
    if x >= rx + rw - r and y >= ry + rh - r:
        return (x - (rx + rw - r - 1)) ** 2 + (y - (ry + rh - r - 1)) ** 2 <= r * r
    return True


def render_pixel(x, y):
    # Vertical gradient background
    c = lerp(BG_TOP, BG_BOT, y / (H - 1))
    cx, cy = W // 2, H // 2

    # Soft accent glow behind the arrow
    glow = (x - cx) ** 2 + (y - (cy - 20)) ** 2
    if glow < 150 * 150:
        t = 1.0 - (glow / (150 * 150))
        c = lerp(c, (38, 50, 74), t * 0.9)

    # Download arrow (stem + head), white
    stem = in_rect(x, y, cx - 34, cy - 150, 68, 130)
    head_left = (y - (cy - 30)) * 78 <= (cx + 78 - x) * 120 if y >= cy - 40 else False
    head_right = (y - (cy - 30)) * 78 <= (x - (cx - 78)) * 120 if y >= cy - 40 else False
    head = (
        y >= cy - 40 and y <= cy + 60
        and abs(x - cx) <= (y - (cy - 40)) * 78 // 100 + 14
    )
    if stem or head:
        c = WHITE

    # Tray (rounded bar) with accent color
    if rounded_rect(x, y, cx - 120, cy + 92, 240, 26, 13):
        c = ACCENT

    # Two "gull wing" arcs top-left / top-right as brand accent (simple dots arc)
    for sign in (-1, 1):
        gx = cx + sign * 150
        gy = cy - 170
        if in_circle(x, y, gx, gy, 10):
            c = ACCENT2

    return c


def make_png():
    rows = bytearray()
    for y in range(H):
        rows.append(0)  # filter type 0 (None)
        for x in range(W):
            r, g, b = render_pixel(x, y)
            rows += struct.pack("BBB", r & 0xFF, g & 0xFF, b & 0xFF)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)  # 8-bit, color type 2 (RGB)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", ihdr)
    png += chunk(b"IDAT", zlib.compress(bytes(rows), 9))
    png += chunk(b"IEND", b"")
    return png


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "sce_sys/icon0.png"
    data = make_png()
    with open(out, "wb") as f:
        f.write(data)
    print(f"Wrote {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
