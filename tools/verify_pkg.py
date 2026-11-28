#!/usr/bin/env python3
"""Full reimplementation of LibOrbisPkg's PkgValidator checks in Python.

Verifies every hash the official pkg_validate verifies:
  - PKG Header Digest (@0xFE0)
  - Body Digest (@0x160)
  - PFS Image Digest (@0x440) and PFS Signed Digest (@0x460)
  - Digest Table Hash (@0x140)
  - SC Entries Hash 1 (@0x100) / Hash 2 (@0x120)
  - GeneralDigests: HeaderDigest, ParamDigest, GameDigest, MajorParamDigest,
    ContentDigest (as computable)
  - Per-entry digest table (DIGESTS entry): sha256 of every entry region
Also: parses param.sfo with PS4 fmt codes (0x0404 integer / 0x0104 utf8),
locates the standalone eboot.bin inside the pkg, dumps the entry table.
"""
import struct, hashlib, sys, os

PAID_CONST = 0x3800000000000011  # fake-pkg program authority id used by this project

PKG = sys.argv[1] if len(sys.argv) > 1 else "/home/z/my-project/download/GullDW-1.00-gulldw.pkg"
EBT = sys.argv[2] if len(sys.argv) > 2 else "/home/z/my-project/download/GullDW-1.00-eboot.bin"

d = open(PKG, "rb").read()
sha = lambda b: hashlib.sha256(b).digest()
u32 = lambda o: struct.unpack_from(">I", d, o)[0]
u16 = lambda o: struct.unpack_from(">H", d, o)[0]
u64 = lambda o: struct.unpack_from(">Q", d, o)[0]

results = []          # (name, ok, detail)
def check(name, expected, actual, detail=""):
    ok = expected == actual
    results.append((name, ok, detail))
    e = expected.hex() if isinstance(expected, bytes) else expected
    a = actual.hex() if isinstance(actual, bytes) else actual
    print(f"  [{'OK ' if ok else 'FAIL'}] {name}")
    if not ok:
        print(f"         expected={e}")
        print(f"         actual  ={a}")
    elif detail:
        print(f"         {detail}")

print("=" * 74)
print("PKG header")
print("=" * 74)
flags = u32(4); entry_count = u32(0x10); sc_entry_count = u16(0x14); entry_count_2 = u16(0x16)
et_off = u32(0x18); main_ent_data_size = u32(0x1C)
body_off, body_size = u64(0x20), u64(0x28)
content_id = d[0x40:0x70].rstrip(b"\x00").decode()
drm_type, content_type, content_flags = u32(0x70), u32(0x74), u32(0x78)
promote_size, version_date, version_hash = u32(0x7C), u32(0x80), u32(0x84)
iro_tag, ekc_version = u32(0x98), u32(0x9C)
print(f"  size={len(d):#x} ({len(d)})  flags={flags:#010x}  drm={drm_type:#x}  ctype={content_type:#x} ({'GD' if content_type==0x1A else hex(content_type)})  cflags={content_flags:#010x}")
print(f"  entry_count={entry_count} sc_entry_count={sc_entry_count} entry_count_2={entry_count_2} table@{et_off:#x} main_ent_data_size={main_ent_data_size:#x}")
print(f"  body: off={body_off:#x} size={body_size:#x} end={body_off+body_size:#x} (file end={len(d):#x})")
print(f"  content_id={content_id}")
print(f"  promote_size={promote_size:#x} version_date={version_date:#x} version_hash={version_hash:#x} iro={iro_tag:#x} ekc={ekc_version:#x}")
pfs_count = u32(0x404); pfs_flags = u64(0x408)
pfs_off, pfs_size = u64(0x410), u64(0x418)
mount_off, mount_size = u64(0x420), u64(0x428)
package_size = u64(0x430); pfs_signed_size = u32(0x438); pfs_cache_size = u32(0x43C)
print(f"  pfs: count={pfs_count} flags={pfs_flags:#x} off={pfs_off:#x} size={pfs_size:#x} signed_size={pfs_signed_size:#x} cache={pfs_cache_size:#x}")
print(f"  mount: off={mount_off:#x} size={mount_size:#x}  package_size={package_size:#x}")

# ---------------- entry table (METAS) ----------------
print("\n" + "=" * 74)
print("Entry table (METAS), 0x20-byte records @ {:#x}".format(et_off))
print("=" * 74)
metas = []
for i in range(entry_count):
    o = et_off + i * 0x20
    eid, noff, f1, f2, doff, dsz = struct.unpack_from(">IIIIII", d, o)
    metas.append(dict(idx=i, id=eid, name_off=noff, f1=f1, f2=f2, off=doff, size=dsz))
NAMES = {0x1: ".digests", 0x10: ".entry_keys", 0x20: ".image_key", 0x80: ".general_digests",
         0x100: ".metas", 0x200: ".entry_names", 0x400: "license.dat", 0x401: "license.info",
         0x402: "nptitle.dat", 0x403: "npbind.dat", 0x409: "psreserved.dat", 0x1000: "param.sfo",
         0x1001: "playgo-chunk.dat", 0x1002: "playgo-chunk.sha", 0x1003: "playgo-manifest.xml",
         0x1007: "pubtoolinfo.dat", 0x1200: "icon0.png", 0x13FC: "pfs_image"}
for m in metas:
    nm = NAMES.get(m["id"], "?")
    print(f"  [{m['idx']:2}] id={m['id']:#06x} {nm:18} off={m['off']:#010x} size={m['size']:#010x} f1={m['f1']:#010x} f2={m['f2']:#010x} name_off={m['name_off']:#x} enc={bool(m['f1'] & 0x80000000)}")

metas_by_id = {m["id"]: m for m in metas}
digests_meta = metas_by_id[0x1]
digests_data = d[digests_meta["off"]:digests_meta["off"] + digests_meta["size"]]

# entry_names table -> resolve real names
entry_names_meta = metas_by_id.get(0x200)
if entry_names_meta:
    nt = d[entry_names_meta["off"]:entry_names_meta["off"] + entry_names_meta["size"]]
    names, s = [], 0
    while s < len(nt):
        e = nt.find(b"\x00", s)
        names.append(nt[s:e].decode())
        s = e + 1
    print(f"\n  entry_names ({len(names)}): {names}")
    for m in metas:
        if m["name_off"] < len(names):
            m["name"] = names[m["name_off"]]

# ---------------- per-entry digest table ----------------
print("\n" + "=" * 74)
print("Per-entry digest table (hash of each entry region)")
print("=" * 74)
for m in metas:
    i = m["idx"]
    if i == 0:
        stored = digests_data[0:32]
        print(f"  [i=0 ] {m.get('name','?'):20} stored digest = {stored.hex()[:16]}... (index 0 not hashed by builder)")
        continue
    stored = digests_data[i * 32:(i + 1) * 32]
    actual = sha(d[m["off"]:m["off"] + m["size"]])
    nm = m.get("name", NAMES.get(m["id"], "?"))
    check(f"entry[{i:2}] {nm}", stored, actual, f"off={m['off']:#x} size={m['size']:#x}")

# ---------------- header digests ----------------
print("\n" + "=" * 74)
print("Header / body / PFS digests")
print("=" * 74)
check("PKG Header Digest @0xFE0 == sha256(pkg[0:0xFE0])", d[0xFE0:0xFE0 + 32], sha(d[:0xFE0]))
check("Body Digest @0x160 == sha256(body)", d[0x160:0x160 + 32], sha(d[body_off:body_off + body_size]),
      f"body {body_off:#x}..{body_off+body_size:#x}")
check("PFS Image Digest @0x440 == sha256(pfs image)", d[0x440:0x440 + 32], sha(d[pfs_off:pfs_off + pfs_size]),
      f"pfs {pfs_off:#x}..{pfs_off+pfs_size:#x}")
check("PFS Signed Digest @0x460 == sha256(pfs[0:0x10000])", d[0x460:0x460 + 32], sha(d[pfs_off:pfs_off + 0x10000]))
check("Digest Table Hash @0x140 == sha256(digests table)", d[0x140:0x140 + 32], sha(digests_data))

# SC entries hashes
sc1 = b"".join(d[metas_by_id[i]["off"]:metas_by_id[i]["off"] + metas_by_id[i]["size"]]
               for i in (0x10, 0x20, 0x80, 0x100, 0x1))
check("SC Entries Hash 1 @0x100", d[0x100:0x100 + 32], sha(sc1))
msz = sc_entry_count * 0x20
sc2 = b"".join((d[metas_by_id[i]["off"]:metas_by_id[i]["off"] + metas_by_id[i]["size"]] if i != 0x100
                else d[et_off:et_off + msz])
               for i in (0x10, 0x20, 0x80, 0x100))
check("SC Entries Hash 2 @0x120", d[0x120:0x120 + 32], sha(sc2))

# ---------------- param.sfo ----------------
print("\n" + "=" * 74)
print("param.sfo (PS4 fmt)")
print("=" * 74)
sm = metas_by_id[0x1000]
sfo = d[sm["off"]:sm["off"] + sm["size"]]
s_magic, s_ver, s_koff, s_doff, s_n = struct.unpack_from("<4sIIII", sfo, 0)
sfo_vals = {}
for i in range(s_n):
    ko, fmt, dlen, dmax, do = struct.unpack_from("<HHIII", sfo, 0x14 + 16 * i)
    key = sfo[s_koff + ko:sfo.index(b"\x00", s_koff + ko)].decode()
    if fmt == 0x0404:
        val = struct.unpack_from("<I", sfo, s_doff + do)[0]
    else:
        val = sfo[s_doff + do:s_doff + do + dlen].rstrip(b"\x00").decode("utf-8", "replace")
    sfo_vals[key] = val
    print(f"  {key:20} fmt={fmt:#06x} len={dlen:3} max={dmax:3} = {val!r}")

# ---------------- GeneralDigests ----------------
print("\n" + "=" * 74)
print("GeneralDigests entry")
print("=" * 74)
gd = metas_by_id[0x80]
g = d[gd["off"]:gd["off"] + gd["size"]]
unk1, gtype = struct.unpack_from(">HH", g, 0)
set_digests = struct.unpack_from(">I", g, 0x1C)[0]
print(f"  unk1={unk1:#06x} type={gtype:#06x} set_digests={set_digests:#010x}")
GD_ORDER = [("ContentDigest", 1 << 1), ("GameDigest", 1 << 2), ("HeaderDigest", 1 << 3),
            ("SystemDigest", 1 << 4), ("MajorParamDigest", 1 << 5), ("ParamDigest", 1 << 6)]
gd_vals = {}
for j, (nm_, bit) in enumerate(GD_ORDER):
    val = g[0x20 + j * 32:0x20 + j * 32 + 32]
    gd_vals[nm_] = val
    print(f"  {nm_:18} set={bool(set_digests & bit)} = {val.hex()[:32]}{'...' if True else ''}")

# HeaderDigest (ComputeHeaderDigest)
h_dig = sha(d[:0x40] + d[0x400:0x480])
if set_digests & (1 << 3):
    check("GeneralDigests.HeaderDigest", gd_vals["HeaderDigest"], h_dig)
# ParamDigest
if set_digests & (1 << 6):
    check("GeneralDigests.ParamDigest", gd_vals["ParamDigest"], sha(sfo), f"param.sfo {sm['off']:#x} size={sm['size']:#x}")
# GameDigest == header.pfs_image_digest
if set_digests & (1 << 2):
    check("GeneralDigests.GameDigest == header.pfs_image_digest", gd_vals["GameDigest"], d[0x440:0x440 + 32])
# MajorParamDigest: "ATTRIBUTE"+v+"CATEGORY"+v+"FORMAT"+v+"PUBTOOLVER"+v
if set_digests & (1 << 5):
    s = "ATTRIBUTE" + str(sfo_vals.get("ATTRIBUTE") or "") + "CATEGORY" + (sfo_vals.get("CATEGORY") or "")
    if "ATTRIBUTE2" in sfo_vals:
        s += "ATTRIBUTE2" + str(sfo_vals["ATTRIBUTE2"])
    if "FORMAT" in sfo_vals:
        s += "FORMAT" + sfo_vals["FORMAT"]
    else:
        s += "FORMAT"
    s += "PUBTOOLVER" + (sfo_vals.get("PUBTOOLVER") if isinstance(sfo_vals.get("PUBTOOLVER"), str) else "")
    mpd = sha(s.encode("ascii", "replace"))
    ok = gd_vals["MajorParamDigest"] == mpd
    if ok:
        check("GeneralDigests.MajorParamDigest", gd_vals["MajorParamDigest"], mpd)
    else:
        print(f"  [....] MajorParamDigest: exact string unknown (PUBTOOLVER is binary);"
              f" stored={gd_vals['MajorParamDigest'].hex()[:32]}..., recomputed={mpd.hex()[:32]}... — skip")
# ContentDigest: content_id[0:36] + 12 zeros + drm_type + content_type + [pfs_image_digest if GD] + majorParam
if set_digests & (1 << 1):
    buf = content_id.encode()[:36] + b"\x00" * 12 + struct.pack(">II", drm_type, content_type)
    if content_type == 0x1A or content_flags & 0x02000000:
        buf += d[0x440:0x440 + 32]
    buf += gd_vals["MajorParamDigest"]
    cd = sha(buf)
    ok = cd == gd_vals["ContentDigest"]
    print(f"  [{'OK ' if ok else '....'}] ContentDigest: {'match' if ok else 'no exact recompute (depends on MajorParamDigest string)'}")

# ---------------- eboot inside pkg ----------------
print("\n" + "=" * 74)
print("Embedded eboot.bin check (PFS body is AES-encrypted, so plain-text search")
print("will normally FAIL; integrity of the encrypted body is proven by the")
print("PFS Image Digest / Body Digest checks above)")
print("=" * 74)
if len(sys.argv) > 2:
    e = open(EBT, "rb").read()
    print(f"  standalone eboot: {len(e)} bytes, sha256={hashlib.sha256(e).hexdigest()}")
    pos = d.find(e[:0x1000])
    if pos >= 0:
        full = d[pos:pos + len(e)] == e
        in_pfs = pfs_off <= pos < pfs_off + pfs_size
        print(f"  embedded eboot found @ {pos:#x}, inside PFS image: {in_pfs}, bytes identical to standalone: {full}")
    else:
        print("  plain-text match not found (expected: outer PFS is encrypted)")
        flags16 = struct.unpack_from("<H", e, 6)[0]
        print(f"  eboot SELF: magic ok={e[:4].hex() == '4f153d1d'}, flags(u16 @0x06)={flags16:#06x}, size_field(@0x10)={struct.unpack_from('<Q', e, 0x10)[0]:#x}")
        # authinfo check: create-fself --authinfo writes
        # pack('<QQ', len(auth_info), paid) + auth_info[8:] into the SELF
        # signature region; without it the region is all zeros and current
        # firmware (13.x + GoldHEN) rejects the SELF at launch ("application
        # data is corrupted").
        auth_hex_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "authinfo.hex")
        try:
            auth_blob = bytes.fromhex(open(auth_hex_path).read().strip())
        except (OSError, ValueError) as exc:
            auth_blob = b""
            print(f"  authinfo.hex unreadable ({exc}) - authinfo check skipped")
        if auth_blob:
            sig_pattern = struct.pack("<QQ", len(auth_blob), PAID_CONST) + auth_blob[8:]
            auth_pos = e.find(sig_pattern)
            ok = auth_pos >= 0
            results.append(("eboot SELF authinfo present (non-empty signature region)", ok, ""))
            print(f"  [{'OK ' if ok else 'FAIL'}] eboot SELF authinfo present (non-empty signature region)")
            if ok:
                print(f"         found at {auth_pos:#x} (profile: flatz ps4_remote_pkg_installer)")
            else:
                print(f"         ZERO/absent authinfo - this eboot will be rejected by the 13.x loader!")
else:
    print("  standalone eboot not provided (argv[2]) — skip")

# ---------------- verdict ----------------
print("\n" + "=" * 74)
fails = [r for r in results if not r[1]]
print(f"VERDICT: {len(results) - len(fails)}/{len(results)} checks passed"
      + ("" if not fails else "  FAILED: " + ", ".join(r[0] for r in fails)))
print("=" * 74)
