#!/usr/bin/env python3
"""
WiiTunarr Wii Menu Channel WAD builder (Title ID 00010001-TUNR)
----------------------------------------------------------------
Builds a standalone channel: WiiTunarr's boot.dol is stored INSIDE the channel
(content 2) and started by the NAND loader (content 1), so it runs with no SD
card. Settings are kept in the channel's own save folder in Wii memory.

Uses the Nintendoesn't channel WAD as the template (same proven NAND loader and
banner layout); only the art, title, title ID and DOL are replaced.

  python build_wad.py <template.wad> <boot.dol> <out.wad>

Needs: pip install pycryptodome pillow
"""

import hashlib
import os
import struct
import sys
from Crypto.Cipher import AES
from PIL import Image, ImageDraw, ImageFont

WII_COMMON_KEY = bytes.fromhex("ebe42a225e8593e448d9c5457381aaf7")
TUNR_TID = bytes.fromhex("0001000154554e52")  # 00010001-TUNR
IOS58_TID = 0x000000010000003A

NAVY_TOP = (10, 28, 72)
NAVY_BOT = (4, 11, 30)
HDR = (18, 48, 114)
CELL_A = (14, 38, 92)
CELL_B = (11, 31, 78)
BORDER = (66, 118, 214)
GOLD = (246, 192, 48)
CYAN = (120, 218, 255)
WHITE = (248, 250, 255)


def align(n: int, a: int) -> int:
    return (n + a - 1) & ~(a - 1)


def lz10_dec(src: bytes) -> bytes:
    if src[:4] == b"LZ77":
        src = src[4:]
    assert src[0] == 0x10, f"Not LZ10: {src[:4]}"
    out_len = src[1] | (src[2] << 8) | (src[3] << 16)
    out = bytearray()
    p = 4
    while len(out) < out_len and p < len(src):
        flags = src[p]
        p += 1
        for b in range(7, -1, -1):
            if len(out) >= out_len:
                break
            if flags & (1 << b):
                d1, d2 = src[p], src[p + 1]
                p += 2
                cnt = (d1 >> 4) + 3
                disp = (((d1 & 0xF) << 8) | d2) + 1
                for _ in range(cnt):
                    out.append(out[-disp])
            else:
                out.append(src[p])
                p += 1
    return bytes(out)


def encode_rgb5a3_tpl_pixels(img: Image.Image) -> bytes:
    """Convert PIL RGBA image into Wii GX RGB5A3 (fmt=5) 4x4 tiled pixel bytes."""
    im = img.convert("RGBA")
    w, h = im.size
    px = im.load()
    bw = align(w, 4)
    bh = align(h, 4)
    out = bytearray((bw * bh) * 2)
    pos = 0
    for ty in range(0, bh, 4):
        for tx in range(0, bw, 4):
            for dy in range(4):
                yy = ty + dy
                for dx in range(4):
                    xx = tx + dx
                    if xx < w and yy < h:
                        r, g, b, a = px[xx, yy]
                    else:
                        r, g, b, a = 0, 0, 0, 0
                    if a >= 0xE0:
                        # Opaque RGB555 with MSB=1
                        val = 0x8000 | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)
                    else:
                        # Translucent ARGB3444 with MSB=0
                        val = ((a >> 5) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)
                    out[pos] = (val >> 8) & 0xFF
                    out[pos + 1] = val & 0xFF
                    pos += 2
    return bytes(out)


def load_font(size: int, bold: bool = True):
    candidates = [
        r"C:\Windows\Fonts\segoeuib.ttf" if bold else r"C:\Windows\Fonts\segoeui.ttf",
        r"C:\Windows\Fonts\arialbd.ttf" if bold else r"C:\Windows\Fonts\arial.ttf",
        r"C:\Windows\Fonts\calibrib.ttf",
    ]
    for c in candidates:
        if os.path.exists(c):
            return ImageFont.truetype(c, size)
    return ImageFont.load_default()


def patch_u8_tpls(u8_bytes: bytes, replacements: dict) -> bytes:
    """Patch TPL pixel buffers in-place inside an uncompressed U8 archive."""
    buf = bytearray(u8_bytes)
    magic, root_off, hdr_sz, data_off = struct.unpack(">4sIII", buf[:16])
    assert magic == b"U\xaa8-"
    num_nodes = struct.unpack(">I", buf[root_off + 8 : root_off + 12])[0]
    str_off = root_off + num_nodes * 12

    for n in range(num_nodes):
        noff = root_off + n * 12
        t_name, do, sz = struct.unpack(">III", buf[noff : noff + 12])
        if (t_name >> 24) != 0:
            continue
        np = str_off + (t_name & 0xFFFFFF)
        name = buf[np : buf.find(b"\x00", np)].decode("ascii", "ignore")
        if name in replacements:
            tpl = buf[do : do + sz]
            ioff = struct.unpack(">I", tpl[12:16])[0]
            h, w, fmt, pix_off = struct.unpack(">HHII", tpl[ioff : ioff + 12])
            assert fmt == 5, f"Expected RGB5A3 (5), got {fmt}"
            new_img = replacements[name].resize((w, h), Image.Resampling.LANCZOS)
            pix = encode_rgb5a3_tpl_pixels(new_img)
            assert pix_off + len(pix) <= sz, f"TPL overflow for {name}: {pix_off+len(pix)} > {sz}"
            buf[do + pix_off : do + pix_off + len(pix)] = pix
            print(f"  [Banner] Patched {name} ({w}x{h} RGB5A3, {len(pix)} bytes)")
    return bytes(buf)


def wrap_imd5(payload: bytes) -> bytes:
    md5 = hashlib.md5(payload).digest()
    hdr = b"IMD5" + struct.pack(">I", len(payload)) + (b"\x00" * 8) + md5
    return hdr + payload


def rebuild_u8_three_files(banner_bin: bytes, icon_bin: bytes, sound_bin: bytes) -> bytes:
    """Build exact standard Wii opening.bnr outer U8 with /meta/{banner.bin,icon.bin,sound.bin}."""
    names = [b"", b"meta", b"banner.bin", b"icon.bin", b"sound.bin"]
    str_tbl = bytearray()
    name_offs = []
    for nm in names:
        name_offs.append(len(str_tbl))
        str_tbl.extend(nm + b"\x00")

    root_off = 0x20
    num_nodes = 5
    nodes_sz = num_nodes * 12
    hdr_sz = nodes_sz + len(str_tbl)
    data_off = align(root_off + hdr_sz, 0x20)

    off_banner = data_off
    off_icon = align(off_banner + len(banner_bin), 0x20)
    off_sound = align(off_icon + len(icon_bin), 0x20)

    out = bytearray(off_sound + len(sound_bin))
    struct.pack_into(">4sIII", out, 0, b"U\xaa8-", root_off, hdr_sz, data_off)

    # Nodes: (type<<24 | name_off, data_off_or_parent, size_or_next)
    node_defs = [
        (0x01000000 | name_offs[0], 0, 5),               # root
        (0x01000000 | name_offs[1], 0, 5),               # meta
        (0x00000000 | name_offs[2], off_banner, len(banner_bin)),
        (0x00000000 | name_offs[3], off_icon, len(icon_bin)),
        (0x00000000 | name_offs[4], off_sound, len(sound_bin)),
    ]
    for idx, (a, b, c) in enumerate(node_defs):
        struct.pack_into(">III", out, root_off + idx * 12, a, b, c)
    out[root_off + nodes_sz : root_off + nodes_sz + len(str_tbl)] = str_tbl

    out[off_banner : off_banner + len(banner_bin)] = banner_bin
    out[off_icon : off_icon + len(icon_bin)] = icon_bin
    out[off_sound : off_sound + len(sound_bin)] = sound_bin
    return bytes(out)


def fakesign_blob(blob: bytearray, pad_off: int) -> bytes:
    """Trucha fakesign Ticket or TMD: zero RSA sig and brute-force 2 bytes so SHA-1[0] == 0."""
    blob[0x04:0x104] = b"\x00" * 0x100
    for n in range(0x10000):
        struct.pack_into(">H", blob, pad_off, n)
        if hashlib.sha1(blob[0x140:]).digest()[0] == 0:
            return bytes(blob)
    raise RuntimeError("Fakesign failed")


def gradient(w, h, top, bot):
    im = Image.new("RGBA", (w, h))
    d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / max(1, h - 1)
        d.line([(0, y), (w, y)], fill=tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,))
    return im


def draw_tv(d, x, y, w, h):
    """Little CRT TV with SMPTE-style colour bars (scaled to box x,y,w,h)."""
    lw = max(1, w // 40)
    # antennas
    d.line([(x + w * 0.5, y + h * 0.18), (x + w * 0.28, y)], fill=WHITE, width=lw)
    d.line([(x + w * 0.5, y + h * 0.18), (x + w * 0.72, y)], fill=WHITE, width=lw)
    body = (x, y + h * 0.18, x + w, y + h)
    d.rounded_rectangle(body, radius=max(2, w // 10), fill=(36, 40, 52, 255), outline=GOLD, width=max(1, lw))
    sx0, sy0 = x + w * 0.09, y + h * 0.28
    sx1, sy1 = x + w * 0.74, y + h * 0.90
    bars = [(192, 192, 192), (192, 192, 0), (0, 192, 192), (0, 192, 0), (192, 0, 192), (192, 0, 0), (0, 0, 192)]
    bw = (sx1 - sx0) / len(bars)
    for i, c in enumerate(bars):
        d.rectangle([sx0 + i * bw, sy0, sx0 + (i + 1) * bw, sy1], fill=c + (255,))
    # knobs
    kx = x + w * 0.87
    for ky in (0.42, 0.66):
        r = w * 0.05
        d.ellipse([kx - r, y + h * ky - r, kx + r, y + h * ky + r], fill=GOLD)


def make_guide_bg(w, h, footer=""):
    """Navy cable-guide grid like the in-app EPG."""
    im = gradient(w, h, NAVY_TOP, NAVY_BOT)
    d = ImageDraw.Draw(im)
    big = h > 200
    hdr_h = int(h * 0.13)
    d.rectangle([0, 0, w, hdr_h], fill=HDR + (255,))
    d.rectangle([0, hdr_h, w, hdr_h + (3 if big else 1)], fill=GOLD + (255,))
    rows, top = 6, hdr_h + (10 if big else 3)
    row_h = (int(h * 0.80) - top) // rows
    ch_w = int(w * 0.16)
    for r in range(rows):
        y0 = top + r * row_h
        d.rectangle([0, y0, w, y0 + row_h - (3 if big else 1)], fill=(CELL_A if r % 2 == 0 else CELL_B) + (255,))
        d.rectangle([0, y0, ch_w, y0 + row_h - (3 if big else 1)], fill=(18, 52, 118, 255))
        # programme blocks
        x = ch_w + (6 if big else 2)
        widths = [0.22, 0.30, 0.18, 0.34] if r % 2 == 0 else [0.30, 0.16, 0.38, 0.20]
        for k, f in enumerate(widths):
            bwid = int(w * f)
            if x >= w - 4:
                break
            d.rectangle([x, y0 + (4 if big else 1), min(w, x + bwid - (6 if big else 2)), y0 + row_h - (7 if big else 2)],
                        outline=BORDER + (110,), width=1)
            x += bwid
    if footer:
        fnt = load_font(26 if big else 10, bold=True)
        tb = d.textbbox((0, 0), footer, font=fnt)
        fy = int(h * 0.86)
        d.text(((w - (tb[2] - tb[0])) // 2, fy), footer, font=fnt, fill=GOLD + (255,))
    return im


def make_logo(w, h, small=False):
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    pad, rad = (4, 18) if not small else (2, 9)
    d.rounded_rectangle([pad + 2, pad + 3, w - pad, h - pad], radius=rad, fill=(0, 0, 0, 110))
    d.rounded_rectangle([pad, pad, w - pad - 2, h - pad - 3], radius=rad, fill=HDR + (255,),
                        outline=GOLD + (255,), width=4 if not small else 2)
    if not small:
        draw_tv(d, 16, 18, 74, 74)
        d.text((100, 24), "WiiTunarr", font=load_font(26), fill=GOLD + (255,))
        d.text((101, 60), "CABLE TV GUIDE", font=load_font(13), fill=CYAN + (255,))
        d.rounded_rectangle([18, 104, w - 22, 128], radius=10, fill=(36, 92, 196, 255))
        lbl = "LIVE TUNARR CHANNELS"
        f3 = load_font(12)
        tb = d.textbbox((0, 0), lbl, font=f3)
        d.text(((w - (tb[2] - tb[0])) // 2 - 2, 109), lbl, font=f3, fill=WHITE + (255,))
    else:
        draw_tv(d, 7, 7, 30, 30)
        d.text((40, 12), "Wii", font=load_font(11), fill=WHITE + (255,))
        d.text((40, 24), "Tunarr", font=load_font(11), fill=GOLD + (255,))
        d.text((9, 40), "CABLE TV", font=load_font(9), fill=CYAN + (255,))
    return im


def unpack_bin(b):
    """banner.bin / icon.bin payload after the 32-byte IMD5 header: raw U8 or LZ10-compressed U8."""
    body = b[32:]
    return body if body[:4] == b"U\xaa8-" else lz10_dec(body)


def read_wad(path):
    raw = open(path, "rb").read()
    hdr_sz, _wt, cert_sz, _r, tik_sz, tmd_sz, data_sz, _f = struct.unpack(">I4sIIIIII", raw[:32])
    off = align(hdr_sz, 64)
    cert = raw[off:off + cert_sz]; off += align(cert_sz, 64)
    tik = raw[off:off + tik_sz]; off += align(tik_sz, 64)
    tmd = raw[off:off + tmd_sz]; off += align(tmd_sz, 64)
    data = raw[off:off + data_sz]
    key = AES.new(WII_COMMON_KEY, AES.MODE_CBC, tik[0x1DC:0x1E4] + b"\x00" * 8).decrypt(tik[0x1BF:0x1CF])
    n = struct.unpack(">H", tmd[0x1DE:0x1E0])[0]
    contents, doff = [], 0
    for i in range(n):
        cid, idx, ctype, csize = struct.unpack(">IHHQ", tmd[0x1E4 + i * 36:0x1E4 + i * 36 + 16])
        enc_len = align(csize, 16)
        dec = AES.new(key, AES.MODE_CBC, struct.pack(">H", idx) + b"\x00" * 14).decrypt(data[doff:doff + enc_len])[:csize]
        assert hashlib.sha1(dec).digest() == tmd[0x1E4 + i * 36 + 16:0x1E4 + i * 36 + 36], f"content {i} hash mismatch"
        contents.append(dec)
        doff += align(enc_len, 64)
    return cert, tik, tmd, contents


def build(template_wad, dol_path, out_wad):
    cert, tik_orig, tmd_orig, contents = read_wad(template_wad)
    assert len(contents) == 3, "template must be a 3-content forwarder-style WAD"

    c0 = contents[0]
    imet_off, u8_off = c0.find(b"IMET"), c0.find(b"U\xaa8-")
    assert imet_off == 0x80 and u8_off == 0x640
    outer = c0[u8_off:]
    _, root_off, _, _ = struct.unpack(">4sIII", outer[:16])
    num_nodes = struct.unpack(">I", outer[root_off + 8:root_off + 12])[0]
    str_off = root_off + num_nodes * 12
    parts = {}
    for n in range(num_nodes):
        t_name, do, sz = struct.unpack(">III", outer[root_off + n * 12:root_off + (n + 1) * 12])
        if (t_name >> 24) == 0:
            np_ = str_off + (t_name & 0xFFFFFF)
            parts[outer[np_:outer.find(b"\x00", np_)].decode()] = outer[do:do + sz]

    banner_u8 = patch_u8_tpls(unpack_bin(parts["banner.bin"]), {
        "BannerBack.tpl": make_guide_bg(832, 456, "YOUR TUNARR CHANNELS ON A 4:3 CRT"),
        "WadderMain.tpl": make_logo(242, 142),
    })
    icon_u8 = patch_u8_tpls(unpack_bin(parts["icon.bin"]), {
        "IconBack.tpl": make_guide_bg(170, 96),
        "WadderMainSmall.tpl": make_logo(98, 58, small=True),
    })
    banner_bin, icon_bin, sound_bin = wrap_imd5(banner_u8), wrap_imd5(icon_u8), parts["sound.bin"]
    outer_new = rebuild_u8_three_files(banner_bin, icon_bin, sound_bin)

    imet = bytearray(c0[:u8_off])
    struct.pack_into(">III", imet, imet_off + 0x10, len(icon_bin), len(banner_bin), len(sound_bin))
    title = "WiiTunarr".encode("utf-16-be").ljust(84, b"\x00")[:84]
    for lang in range(10):
        o = imet_off + 0x1C + lang * 84
        imet[o:o + 84] = title
    imet[0x630:0x640] = b"\x00" * 16
    imet[0x630:0x640] = hashlib.md5(imet[0x40:0x640]).digest()

    new_contents = [bytes(imet) + outer_new, contents[1], open(dol_path, "rb").read()]

    title_key = hashlib.sha1(b"WiiTunarr-TUNR-v1").digest()[:16]
    tik = bytearray(tik_orig)
    tik[0x1BF:0x1CF] = AES.new(WII_COMMON_KEY, AES.MODE_CBC, TUNR_TID + b"\x00" * 8).encrypt(title_key)
    tik[0x1DC:0x1E4] = TUNR_TID
    tik_signed = fakesign_blob(tik, 0x1F2)

    tmd = bytearray(tmd_orig)
    struct.pack_into(">Q", tmd, 0x184, IOS58_TID)
    tmd[0x18C:0x194] = TUNR_TID
    struct.pack_into(">I", tmd, 0x1D8, 0x00000003)  # AHBPROT + DVD access
    struct.pack_into(">H", tmd, 0x1DC, 1)           # title version 1
    struct.pack_into(">HH", tmd, 0x1DE, 3, 1)       # 3 contents, boot index 1 (NAND loader)

    enc_data = bytearray()
    for i, c in enumerate(new_contents):
        ro = 0x1E4 + i * 36
        struct.pack_into(">IHHQ", tmd, ro, i, i, 0x0001, len(c))
        tmd[ro + 16:ro + 36] = hashlib.sha1(c).digest()
        padded = c + b"\x00" * (align(len(c), 16) - len(c))
        enc = AES.new(title_key, AES.MODE_CBC, struct.pack(">H", i) + b"\x00" * 14).encrypt(padded)
        enc_data += enc + b"\x00" * ((64 - len(enc) % 64) % 64)
    tmd_signed = fakesign_blob(tmd, 0x1D4)

    hdr = struct.pack(">I4sIIIIII", 0x20, b"Is\x00\x00", len(cert), 0, len(tik_signed), len(tmd_signed), len(enc_data), 0)
    out = bytearray()
    for sec in (hdr, cert, tik_signed, tmd_signed, enc_data):
        out += sec + b"\x00" * ((64 - len(sec) % 64) % 64)
    open(out_wad, "wb").write(out)
    print(f"[WAD] {out_wad} ({len(out):,} bytes) | TID 00010001-TUNR | IOS58 | DOL {len(new_contents[2]):,} bytes")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    build(sys.argv[1], sys.argv[2], sys.argv[3])
