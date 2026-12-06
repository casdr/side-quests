"""Builds ha-dashboard.wad: a channel that starts usb:/apps/ha-dashboard/boot.dol
through forwarder/forwarder.dol, with its own banner.

    python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
    .venv/bin/python make_wad.py

Downloads Nintendo's public certificate chain and the Photo Channel's
ticket/TMD (used only as a template) from the update server once, into
cache/."""
import os
import sys

import libWiiPy
from libWiiPy.title.crypto import encrypt_content
from PIL import Image, ImageDraw, ImageFont

import banner as bnr

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FONT = os.path.join(ROOT, "fonts", "comfortaa_bold.ttf")

TITLE_ID = "0001000148414442"   # 00010001 "HADB"
IOS = 58                        # USB 2.0, what HBC runs on too
NAME = "Home Assistant"

ACCENT = (42, 165, 216)
SELECT = (52, 190, 237)
TEXT = (90, 90, 90)
BG_TOP = (255, 255, 255)
BG_BOTTOM = (226, 230, 234)

SS = 4  # supersampling for anti-aliased shapes


def gradient(w, h, top, bottom, stripes=False):
    img = Image.new("RGBA", (w, h))
    px = img.load()
    for y in range(h):
        t = y / max(1, h - 1)
        c = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom))
        for x in range(w):
            px[x, y] = c + (255,)
    if stripes:
        d = ImageDraw.Draw(img)
        for y in range(0, h, 4):
            d.line([(0, y), (w, y)], fill=(234, 237, 240, 255))
    return img


def house(size):
    """The Wii-style tile: white rounded square, blue outline, house glyph."""
    s = size * SS
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = s * 0.06
    d.rounded_rectangle([pad, pad + s * 0.03, s - pad, s - pad + s * 0.03], radius=s * 0.22,
                        fill=(0, 0, 0, 50))
    d.rounded_rectangle([pad, pad, s - pad, s - pad], radius=s * 0.22, fill=(255, 255, 255, 255),
                        outline=SELECT + (255,), width=round(s * 0.035))
    cx = s / 2
    roof = [(cx, s * 0.22), (s * 0.78, s * 0.50), (s * 0.70, s * 0.50), (s * 0.70, s * 0.76),
            (s * 0.30, s * 0.76), (s * 0.30, s * 0.50), (s * 0.22, s * 0.50)]
    d.polygon(roof, fill=ACCENT + (255,))
    d.rounded_rectangle([cx - s * 0.07, s * 0.57, cx + s * 0.07, s * 0.76], radius=s * 0.03,
                        fill=(255, 255, 255, 255))
    return img.resize((size, size), Image.LANCZOS)


def text_image(w, h, lines):
    """lines: [(text, size, colour, y)], centred."""
    img = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for text, size, colour, y in lines:
        f = ImageFont.truetype(FONT, size * SS)
        tw = d.textlength(text, font=f)
        d.text(((w * SS - tw) / 2, y * SS), text, font=f, fill=colour + (255,))
    return img.resize((w, h), Image.LANCZOS)


def bob(pane, y, amount, frames):
    half = frames / 2
    return (pane, [(b"RLPA", [(bnr.TRANS_Y, [(0, y, 0), (half, y + amount, 0), (frames, y, 0)])])])


def icon_files():
    bg = gradient(128, 96, BG_TOP, BG_BOTTOM, stripes=True)
    bg.alpha_composite(text_image(128, 24, [("Home", 15, TEXT, 2)]), (0, 70))
    pics = [("bg", "icon_bg.tpl", 0, 0, 128, 96),
            ("house", "icon_house.tpl", 0, 10, 60, 60)]
    anim = bnr.brlan(120, [bob("house", 10, 3, 120)])
    return {
        "arc/anim/icon_Rso0.brlan": anim,
        "arc/anim/icon_Rso1.brlan": anim,
        "arc/blyt/icon.brlyt": bnr.brlyt(608, 456, pics),
        "arc/timg/icon_bg.tpl": bnr.tpl(bg),
        "arc/timg/icon_house.tpl": bnr.tpl(house(64)),
    }


def banner_files(subtitle):
    bg = gradient(8, 64, BG_TOP, BG_BOTTOM)
    title = text_image(512, 128, [(NAME, 54, TEXT, 8), (subtitle, 30, ACCENT, 80)])
    pics = [("bg", "banner_bg.tpl", 0, 0, 608, 456),
            ("title", "banner_title.tpl", 0, -100, 512, 128),
            ("house", "banner_house.tpl", 0, 70, 160, 160)]
    anim = bnr.brlan(180, [bob("house", 70, 8, 180)])
    return {
        "arc/anim/banner_Rso0.brlan": anim,
        "arc/anim/banner_Rso1.brlan": anim,
        "arc/blyt/banner.brlyt": bnr.brlyt(608, 456, pics),
        "arc/timg/banner_bg.tpl": bnr.tpl(bg),
        "arc/timg/banner_title.tpl": bnr.tpl(title),
        "arc/timg/banner_house.tpl": bnr.tpl(house(160)),
    }


def template():
    cache = os.path.join(HERE, "cache")
    os.makedirs(cache, exist_ok=True)
    paths = {k: os.path.join(cache, k) for k in ("cert", "tmd", "tik")}
    if not all(os.path.exists(p) for p in paths.values()):
        tid = "0001000248415941"  # Photo Channel 1.1
        data = {
            "cert": libWiiPy.title.download_cert_chain(),
            "tmd": libWiiPy.title.download_tmd(tid),
            "tik": libWiiPy.title.download_ticket(tid),
        }
        for k, v in data.items():
            with open(paths[k], "wb") as f:
                f.write(v)
    return [open(paths[k], "rb").read() for k in ("cert", "tmd", "tik")]


def main():
    subtitle = sys.argv[1] if len(sys.argv) > 1 else "Living room"
    dol = bytearray(open(os.path.join(ROOT, "forwarder", "forwarder.dol"), "rb").read())
    # A channel's boot DOL is entered with address translation off, so the
    # entry point must be physical (Nintendo's own loaders say 0x3400).
    # libogc's crt0 sets up the BATs itself from there.
    # It is also entered at 0x3400, where Nintendo's loaders start, so add
    # a text section there with one relative branch to libogc's entry.
    entry = int.from_bytes(dol[0xE0:0xE4], "big")
    word = lambda i: int.from_bytes(dol[4 * i:4 * i + 4], "big")
    slot = next(i for i in range(7) if word(36 + i) == 0)
    assert all(not word(36 + i) or word(18 + i) >= 0x80003420 for i in range(18))
    dol += b"\0" * (-len(dol) % 32)
    off = len(dol)
    branch = 0x48000000 | ((entry - 0x80003400) & 0x03FFFFFC)
    dol += branch.to_bytes(4, "big") + b"\0" * 28
    for field, value in ((slot, off), (18 + slot, 0x80003400), (36 + slot, 32)):
        dol[4 * field:4 * field + 4] = value.to_bytes(4, "big")
    dol[0xE0:0xE4] = (0x3400).to_bytes(4, "big")
    dol = bytes(dol)
    app0 = bnr.opening_bnr(NAME, icon_files(), banner_files(subtitle))

    cert, tmd, tik = template()
    t = libWiiPy.title.Title()
    t.load_cert_chain(cert)
    t.load_tmd(tmd)
    t.load_ticket(tik)
    t.set_title_id(TITLE_ID)
    t.set_title_version(4)
    t.tmd.ios_tid = "%016x" % (0x100000000 + IOS)
    t.tmd.access_rights = 0
    t.tmd.region = 3  # region free

    t.content = libWiiPy.title.content.ContentRegion()
    key = t.ticket.get_title_key()
    import hashlib
    for index, data in enumerate([app0, dol]):
        t.content.add_enc_content(encrypt_content(data, key, index), index, index, 1,
                                  len(data), hashlib.sha1(data).hexdigest().encode())
    t.tmd.content_records = t.content.content_records
    t.tmd.num_contents = 2
    t.tmd.boot_index = 1
    t.fakesign()

    out = os.path.join(HERE, "ha-dashboard.wad")
    with open(out, "wb") as f:
        f.write(t.dump_wad())
    with open(os.path.join(HERE, "00000000.app"), "wb") as f:
        f.write(app0)
    print(f"{out}: {os.path.getsize(out)} bytes, banner {len(app0)} bytes")


if __name__ == "__main__":
    main()
