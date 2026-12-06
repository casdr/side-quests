"""Builds a channel banner (00000000.app) from scratch: IMET header, U8 archive
with icon.bin, banner.bin and sound.bin. The file formats follow Nintendo's own
channel banners (checked against the Photo Channel's with check_banner.py):
brlyt layouts with picture panes, brlan animations, RGB5A3 TPL textures, a
silent BNS sound."""
import hashlib
import io
import struct

import libWiiPy

# --- TPL -------------------------------------------------------------------


def rgb5a3(img):
    """RGBA PIL image -> TPL RGB5A3 data, in 4x4 tiles."""
    w, h = img.size
    assert w % 4 == 0 and h % 4 == 0
    px = img.convert("RGBA").load()
    out = io.BytesIO()
    for ty in range(0, h, 4):
        for tx in range(0, w, 4):
            for y in range(ty, ty + 4):
                for x in range(tx, tx + 4):
                    r, g, b, a = px[x, y]
                    if a >= 0xE0:
                        v = 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3)
                    else:
                        v = (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4)
                    out.write(struct.pack(">H", v))
    return out.getvalue()


def tpl(img):
    """One-image TPL, laid out like Nintendo's: image table at 0x0C, image
    header at 0x14, data at 0x40."""
    w, h = img.size
    data = rgb5a3(img)
    hdr = struct.pack(">III", 0x0020AF30, 1, 0x0C)
    hdr += struct.pack(">II", 0x14, 0)
    # height, width, format 5 (RGB5A3), data offset, wrap s/t clamp,
    # min/mag linear, LOD bias, edge LOD, min LOD, max LOD, unpacked.
    hdr += struct.pack(">HHIIIIIIfBBBB", h, w, 5, 0x40, 0, 0, 1, 1, 0.0, 0, 0, 0, 0)
    hdr += b"\0" * (0x40 - len(hdr))
    return hdr + data


# --- BRLYT -----------------------------------------------------------------


def _name(s, n):
    b = s.encode()
    assert len(b) < n
    return b + b"\0" * (n - len(b))


def _section(magic, body):
    return magic + struct.pack(">I", 8 + len(body)) + body


def _pane_fields(name, x, y, w, h, flags=0x01, alpha=0xFF):
    # flags (visible), origin 4 (centre), alpha, pad, name, user data,
    # translate xyz, rotate xyz, scale xy, size.
    return (struct.pack(">BBBB", flags, 4, alpha, 0) + _name(name, 16) + b"\0" * 8 +
            struct.pack(">3f3f2f2f", x, y, 0, 0, 0, 0, 1, 1, w, h))


def _material(name, tex):
    # Same as every textured material in Nintendo's banners: TEV colours
    # black/white/white, konst white, one texture map, one SRT, one texgen.
    m = _name(name, 20)
    m += struct.pack(">4h", 0, 0, 0, 0) + struct.pack(">4h", 255, 255, 255, 255)
    m += struct.pack(">4h", 255, 255, 255, 255) + b"\xff" * 16
    m += struct.pack(">I", 0x111)
    m += struct.pack(">HBB", tex, 0, 0)
    m += struct.pack(">5f", 0, 0, 0, 1, 1)
    m += bytes.fromhex("01041e00")
    return m


def brlyt(width, height, pics):
    """pics: [(pane name, texture file, x, y, w, h)], drawn in order, each with
    its own material. Returns the layout and the list of texture names."""
    secs = [_section(b"lyt1", struct.pack(">B3xff", 1, width, height))]

    texnames = []
    for p in pics:
        if p[1] not in texnames:
            texnames.append(p[1])
    names = b""
    entries = b""
    base = 8 * len(texnames)
    for t in texnames:
        entries += struct.pack(">II", base + len(names), 0)
        names += t.encode() + b"\0"
    body = struct.pack(">HH", len(texnames), 0) + entries + names
    body += b"\0" * (-(8 + len(body)) % 4)
    secs.append(_section(b"txl1", body))

    mats = [_material(p[0], texnames.index(p[1])) for p in pics]
    off = 12 + 4 * len(mats)
    table = b""
    for m in mats:
        table += struct.pack(">I", off)
        off += len(m)
    secs.append(_section(b"mat1", struct.pack(">HH", len(mats), 0) + table + b"".join(mats)))

    secs.append(_section(b"pan1", _pane_fields("RootPane", 0, 0, width, height)))
    secs.append(_section(b"pas1", b""))
    for i, (name, _, x, y, w, h) in enumerate(pics):
        body = _pane_fields(name, x, y, w, h)
        body += b"\xff" * 16                       # vertex colours
        body += struct.pack(">HBB", i, 1, 0)       # material, 1 texcoord set
        body += struct.pack(">8f", 0, 0, 1, 0, 0, 1, 1, 1)
        secs.append(_section(b"pic1", body))
    secs.append(_section(b"pae1", b""))
    secs.append(_section(b"grp1", _name("RootGroup", 16) + struct.pack(">HH", 0, 0)))

    data = b"".join(secs)
    hdr = b"RLYT" + struct.pack(">HHIHH", 0xFEFF, 0x0008, 0x10 + len(data), 0x10, len(secs))
    return hdr + data


# --- BRLAN -----------------------------------------------------------------

# Animation targets of an RLPA (pane SRT) tag.
TRANS_X, TRANS_Y, ROT_Z, SCALE_X, SCALE_Y = 0, 1, 5, 6, 7
# RLVC (vertex colour) target for the pane's own alpha.
ALPHA = 0x10


def _tag(magic, tracks):
    """tracks: [(target, [(frame, value, slope)])], Hermite keyframes."""
    head = magic + struct.pack(">B3x", len(tracks))
    off = 8 + 4 * len(tracks)
    table = b""
    blobs = b""
    for target, keys in tracks:
        table += struct.pack(">I", off + len(blobs))
        blobs += struct.pack(">BBBxHHI", 0, target, 2, len(keys), 0, 12)
        for k in keys:
            blobs += struct.pack(">3f", *k)
    return head + table + blobs


def brlan(frames, panes):
    """panes: [(pane name, [(tag magic, tracks)])]."""
    entries = []
    for name, tags in panes:
        tagdata = [_tag(m, tr) for m, tr in tags]
        e = _name(name, 20) + struct.pack(">BBxx", len(tagdata), 0)
        off = 24 + 4 * len(tagdata)
        for t in tagdata:
            e += struct.pack(">I", off)
            off += len(t)
        entries.append(e + b"".join(tagdata))
    # pai1 header is 20 bytes; the entry table follows it directly.
    off = 20 + 4 * len(entries)
    table = b""
    for e in entries:
        table += struct.pack(">I", off)
        off += len(e)
    body = struct.pack(">HBBHHI", frames, 1, 0, 0, len(entries), 20) + table + b"".join(entries)
    pai = _section(b"pai1", body)
    return b"RLAN" + struct.pack(">HHIHH", 0xFEFF, 0x0008, 0x10 + len(pai), 0x10, 1) + pai


# --- Archives --------------------------------------------------------------


def u8(files):
    """files: {"dir/sub/name": bytes}. Builds the U8 with directories in
    order, like Nintendo's tools."""
    arc = libWiiPy.archive.U8Archive()
    Node = libWiiPy.archive.u8._U8Node
    arc.file_name_list.append("")
    arc.file_data_list.append(b"")
    arc.u8_node_list.append(Node(1, 0, 0, 0))

    tree = {}
    for path, data in files.items():
        d = tree
        parts = path.split("/")
        for p in parts[:-1]:
            d = d.setdefault(p, {})
        d[parts[-1]] = data

    def add(d, parent):
        for name in sorted(d, key=lambda n: (isinstance(d[n], dict), n)):
            v = d[name]
            idx = len(arc.u8_node_list)
            arc.file_name_list.append(name)
            if isinstance(v, dict):
                arc.file_data_list.append(b"")
                node = Node(1, 0, parent, 0)
                arc.u8_node_list.append(node)
                add(v, idx)
                node.size = len(arc.u8_node_list)
            else:
                arc.file_data_list.append(v)
                arc.u8_node_list.append(Node(0, 0, 0, len(v)))

    add(tree, 0)
    arc.u8_node_list[0].size = len(arc.u8_node_list)
    return arc.dump()


def imd5(data):
    return b"IMD5" + struct.pack(">I8x", len(data)) + hashlib.md5(data).digest() + data


def lz77(data):
    out = libWiiPy.archive.compress_lz77(data, 1)
    assert out[:4] == b"LZ77" and libWiiPy.archive.decompress_lz77(out) == data
    return out


def silent_bns(seconds=0.5, rate=32000):
    """Mono DSP-ADPCM BNS of silence: zero frames decode to zero samples."""
    samples = int(seconds * rate)
    frames = (samples + 13) // 14
    data = b"\0" * (frames * 8)
    # INFO, offsets from its data start (as in the Photo Channel's): codec 0
    # (ADPCM), no loop, 1 channel, rate, loop start, samples, channel table
    # at 0x18, then one entry (data offset, coefficient block at 0x28, 0)
    # and the block: 16 coefficients, gain, predictor/scale, history, loop
    # context.
    info = struct.pack(">BBBxHxxII", 0, 0, 1, rate, 0, samples)
    info += struct.pack(">II", 0x18, 0)
    info += struct.pack(">I", 0x1C) + struct.pack(">III", 0, 0x28, 0)
    info += b"\0" * 32 + b"\0" * 16
    assert len(info) == 0x58
    info += b"\0" * (-(len(info) + 8) % 32)
    info_chunk = b"INFO" + struct.pack(">I", 8 + len(info)) + info
    data_chunk = b"DATA" + struct.pack(">I", 8 + len(data)) + data
    hdr_len = 0x20
    hdr = b"BNS " + struct.pack(">HHIHH", 0xFEFF, 0x0100, hdr_len + len(info_chunk) + len(data_chunk), hdr_len, 2)
    hdr += struct.pack(">IIII", hdr_len, len(info_chunk), hdr_len + len(info_chunk), len(data_chunk))
    return hdr + info_chunk + data_chunk


def imet(sizes, name, build_tag=b"ha-dashboard"):
    """Channel banner header: a 0x40 build tag, then IMET (0x600 bytes) whose
    MD5 covers the IMET part with the hash zeroed."""
    # The hashed block starts with 0x40 zeros; IMET sits at 0x40 in it.
    h = b"\0" * 0x40 + b"IMET" + struct.pack(">II", 0x600, 3) + struct.pack(">3I", *sizes) + struct.pack(">I", 0)
    n = name.encode("utf-16-be")
    assert len(n) <= 84
    h += (n + b"\0" * (84 - len(n))) * 10
    h += b"\0" * (0x5F0 - len(h)) + b"\0" * 16
    h = h[:0x5F0] + hashlib.md5(h).digest()
    return build_tag.ljust(0x40, b"\0") + h


def opening_bnr(name, icon_files, banner_files):
    """icon_files / banner_files: the arc/ trees, {"arc/blyt/x.brlyt": ...}."""
    icon = u8(icon_files)
    banner = u8(banner_files)
    sound = silent_bns()
    meta = u8({
        "meta/banner.bin": imd5(lz77(banner)),
        "meta/icon.bin": imd5(lz77(icon)),
        "meta/sound.bin": imd5(sound),
    })
    return imet([len(icon), len(banner), len(sound)], name) + meta
