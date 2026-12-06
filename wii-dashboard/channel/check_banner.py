"""Walks a channel banner (00000000.app) and checks every header, offset and
hash the Wii menu relies on. Run it on Nintendo's own banner too: both must
pass.   python check_banner.py 00000000.app [ha-dashboard.wad]"""
import hashlib
import struct
import sys

import libWiiPy

errors = []


def check(cond, msg):
    if not cond:
        errors.append(msg)
    return cond


def u8_files(data):
    a = libWiiPy.archive.U8Archive()
    a.load(data)
    check(data[:4] == b"\x55\xaa\x38\x2d", "U8 magic")
    out = {}
    stack = []
    for i, (name, node) in enumerate(zip(a.file_name_list, a.u8_node_list)):
        while stack and stack[-1][1] <= i:
            stack.pop()
        if node.type == 1:
            if i:
                stack.append((name, node.size))
            continue
        path = "/".join([s[0] for s in stack] + [name])
        out[path] = a.file_data_list[i]
        check(len(a.file_data_list[i]) == node.size, f"U8 size {path}")
    return out


def sections(d, magic):
    check(d[:4] == magic, f"{magic} magic")
    bom, ver, size, hsize, n = struct.unpack(">HHIHH", d[4:16])
    check(bom == 0xFEFF and ver == 8, f"{magic} bom/version")
    check(size == len(d), f"{magic} file size {size} != {len(d)}")
    o = hsize
    out = []
    for _ in range(n):
        m = d[o:o + 4]
        s = struct.unpack(">I", d[o + 4:o + 8])[0]
        check(s >= 8 and o + s <= len(d), f"{magic} section {m} size")
        check(s % 4 == 0, f"{magic} section {m} unaligned")
        out.append((m, d[o:o + s]))
        o += s
    check(o == len(d), f"{magic} trailing bytes")
    return out


def check_brlyt(name, d, files):
    secs = sections(d, b"RLYT")
    kinds = [m for m, _ in secs]
    check([k for k in kinds[:4] if k != b"fnl1"][:3] == [b"lyt1", b"txl1", b"mat1"],
          f"{name} starts lyt1/txl1/(fnl1)/mat1")
    texs = []
    nmat = 0
    depth = 0
    for m, s in secs:
        if m == b"txl1":
            n = struct.unpack(">H", s[8:10])[0]
            base = 12
            for i in range(n):
                off = struct.unpack(">I", s[base + 8 * i:base + 8 * i + 4])[0]
                t = s[base + off:s.index(b"\0", base + off)].decode()
                texs.append(t)
                check("arc/timg/" + t in files, f"{name}: texture {t} missing")
        elif m == b"mat1":
            nmat = struct.unpack(">H", s[8:10])[0]
            offs = list(struct.unpack(f">{nmat}I", s[12:12 + 4 * nmat])) + [len(s)]
            for i in range(nmat):
                e = s[offs[i]:offs[i + 1]]
                flags = struct.unpack(">I", e[0x3C:0x40])[0]
                ntex = flags & 15
                want = 0x40 + 4 * ntex + 20 * (flags >> 4 & 15) + 4 * (flags >> 8 & 15)
                check(len(e) >= want, f"{name}: material {i} short")
                for k in range(ntex):
                    ti = struct.unpack(">H", e[0x40 + 4 * k:0x42 + 4 * k])[0]
                    check(ti < len(texs), f"{name}: material {i} texture index")
        elif m == b"pic1":
            check(len(s) == 128 or len(s) > 128, f"{name}: pic1 size")
            mi = struct.unpack(">H", s[0x5C:0x5E])[0]
            check(mi < nmat, f"{name}: pic1 material index {mi}")
        elif m == b"pas1":
            depth += 1
        elif m == b"pae1":
            depth -= 1
    check(depth == 0, f"{name}: pas1/pae1 unbalanced")
    panes = [s[0x0C:0x1C].rstrip(b"\0") for m, s in secs if m in (b"pan1", b"pic1", b"txt1", b"bnd1", b"wnd1")]
    return panes


def check_brlan(name, d, panes):
    secs = sections(d, b"RLAN")
    check(len(secs) == 1 and secs[0][0] == b"pai1", f"{name}: one pai1")
    s = secs[0][1]
    frames, loop, _, nt, ne, eo = struct.unpack(">HBBHHI", s[8:20])
    check(frames > 0, f"{name}: frames")
    offs = struct.unpack(f">{ne}I", s[eo:eo + 4 * ne])
    for o in offs:
        pname = s[o:o + 20].rstrip(b"\0")
        check(pname in panes, f"{name}: animates unknown pane {pname}")
        ntag = s[o + 20]
        for t in struct.unpack(f">{ntag}I", s[o + 24:o + 24 + 4 * ntag]):
            T = o + t
            check(s[T:T + 4] in (b"RLPA", b"RLVC", b"RLTS", b"RLTP", b"RLMC", b"RLVI", b"RLIM"), f"{name}: tag magic")
            n = s[T + 4]
            for e in struct.unpack(f">{n}I", s[T + 8:T + 8 + 4 * n]):
                E = T + e
                _, target, typ, nkeys, _, ko = struct.unpack(">BBBxHHI", s[E:E + 12])
                # 2: Hermite keys (12 bytes); 1: step keys, smaller.
                check(typ in (1, 2) and nkeys > 0 and E + ko + 12 * nkeys <= len(s), f"{name}: keyframes")


def check_tpl(name, d):
    check(d[:4] == bytes.fromhex("0020af30"), f"{name}: TPL magic")
    n, table = struct.unpack(">II", d[4:12])
    for i in range(n):
        ih, ph = struct.unpack(">II", d[table + 8 * i:table + 8 * i + 8])
        h, w, fmt, off = struct.unpack(">HHII", d[ih:ih + 12])
        bpp = {0: 4, 1: 8, 2: 8, 3: 16, 4: 16, 5: 16, 6: 32, 14: 4}[fmt]
        bw, bh = {4: (8, 8), 8: (8, 4), 16: (4, 4), 32: (4, 4)}[bpp]
        size = -(-w // bw) * bw * (-(-h // bh) * bh) * bpp // 8
        check(off + size <= len(d), f"{name}: TPL data short ({w}x{h} fmt {fmt})")


def check_bin(name, data, compressed=True):
    check(data[:4] == b"IMD5", f"{name}: IMD5")
    size = struct.unpack(">I", data[4:8])[0]
    body = data[0x20:]
    check(size == len(body), f"{name}: IMD5 size")
    check(hashlib.md5(body).digest() == data[0x10:0x20], f"{name}: IMD5 md5")
    if compressed:
        check(body[:4] == b"LZ77", f"{name}: LZ77")
        body = libWiiPy.archive.decompress_lz77(body)
    return body


def check_bns(data):
    check(data[:4] == b"BNS ", "sound: BNS magic")
    size, hs, n, io, isz, do, dsz = struct.unpack(">IHHIIII", data[8:32])
    check(size == len(data) and n == 2, "sound: BNS header")
    check(data[io:io + 4] == b"INFO" and data[do:do + 4] == b"DATA", "sound: chunks")
    D = io + 8
    codec, loop, ch, rate, ls, samples, table = struct.unpack(">BBBxHxxIII", data[D:D + 20])
    check(codec == 0 and 1 <= ch <= 2 and rate in (32000, 48000), "sound: format")
    entries = struct.unpack(f">{ch}I", data[D + table:D + table + 4 * ch])
    for e in entries:
        doff, coff, _ = struct.unpack(">III", data[D + e:D + e + 12])
        check(D + coff + 48 <= do, "sound: coefficient block")
        check(doff + (samples + 13) // 14 * 8 <= dsz - 8 + 8, "sound: data length")
    return samples / rate


def check_app0(app):
    check(app[0x80:0x84] == b"IMET", "IMET at 0x80")
    h = bytearray(app[0x40:0x640])
    md5 = bytes(h[0x5F0:0x600])
    h[0x5F0:0x600] = b"\0" * 16
    check(hashlib.md5(h).digest() == md5, "IMET md5")
    sizes = struct.unpack(">3I", app[0x8C:0x98])
    name = app[0x9C + 84:0x9C + 168].decode("utf-16-be").rstrip("\0")
    meta = u8_files(app[0x640:])
    check(set(meta) == {"meta/banner.bin", "meta/icon.bin", "meta/sound.bin"}, f"meta files {set(meta)}")
    icon = check_bin("icon.bin", meta["meta/icon.bin"])
    banner = check_bin("banner.bin", meta["meta/banner.bin"])
    sound = check_bin("sound.bin", meta["meta/sound.bin"], compressed=False)
    check(list(sizes) == [len(icon), len(banner), len(sound)], f"IMET sizes {sizes}")
    secs = check_bns(sound)
    for kind, arc in (("icon", icon), ("banner", banner)):
        files = u8_files(arc)
        lyt = f"arc/blyt/{kind}.brlyt"
        if not check(lyt in files, f"{kind}: {lyt} missing"):
            continue
        panes = check_brlyt(kind, files[lyt], files)
        anims = [f for f in files if f.startswith("arc/anim/")]
        check(anims, f"{kind}: no animation")
        for f in anims:
            check_brlan(f, files[f], panes)
        for f in files:
            if f.startswith("arc/timg/"):
                check_tpl(f, files[f])
        print(f"  {kind}: {len(arc)} bytes, {len(files)} files, panes {[p.decode() for p in panes]}")
    print(f"  name '{name}', sound {secs:.1f} s")


def check_wad(path, app0):
    t = libWiiPy.title.Title()
    t.load_wad(open(path, "rb").read())
    check(t.tmd.get_is_fakesigned() and t.ticket.get_is_fakesigned(), "WAD fakesigned")
    check(t.tmd.boot_index == 1 and t.tmd.num_contents == 2, "WAD contents/boot index")
    check(t.get_content_by_index(0) == app0, "WAD content 0 is the banner")
    dol = t.get_content_by_index(1)
    entry = struct.unpack(">I", dol[0xE0:0xE4])[0]
    print(f"  WAD {t.tmd.title_id} IOS {int(t.tmd.ios_tid, 16) & 0xff} boot DOL entry {entry:#x}, {len(dol)} bytes")


if __name__ == "__main__":
    app = open(sys.argv[1], "rb").read()
    if app[:4] == b"\0\0\0\x20" or sys.argv[1].endswith(".wad"):
        t = libWiiPy.title.Title()
        t.load_wad(app)
        app = t.get_content_by_index(0)
    check_app0(app)
    if len(sys.argv) > 2:
        check_wad(sys.argv[2], app)
    print("\n".join(errors) if errors else "  OK")
    sys.exit(1 if errors else 0)
