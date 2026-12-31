#!/usr/bin/env python3
"""Add the RECOMPILED ribbon to the two title-logo DXT5 textures in the decompressed title map."""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dxt5

W, H = 1024, 512
BW, BH = W // 4, H // 4
BUF_SIZE = 0x80000
# Start of the DXT5 buffer in the decompressed title map. The EU variant is a different
# logo ("Europe's Most Wanted") that fills the whole texture, and this disc uses the US
# "The Video Game" logo, so only that one gets the RECOMPILED ribbon.
LOGOS = [("us", 0x2415E66)]


def tiled_offset(x, y, pitch, l2):
    pitch = (pitch + 31) & ~31
    macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (l2 + 7)
    micro = ((x & 7) + ((y & 0xE) << 2)) << l2
    offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4)
    return (((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F))


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def encode_dxt5_block(pixels):
    """pixels: 16 (r,g,b,a) tuples in row-major order -> 16 bytes."""
    alphas = [p[3] for p in pixels]
    a0, a1 = max(alphas), min(alphas)
    if a0 == a1:
        abits = 0
    else:
        avals = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
        abits = 0
        for i, a in enumerate(alphas):
            best = min(range(8), key=lambda k: abs(avals[k] - a))
            abits |= best << (3 * i)
    c0 = (0, 0, 0)
    c1 = (0, 0, 0)
    # choose the farthest pair of colors as endpoints (min/max per channel is a good, fast proxy)
    rs = [p[0] for p in pixels]
    gs = [p[1] for p in pixels]
    bs = [p[2] for p in pixels]
    maxp = max(pixels, key=lambda p: p[0] + p[1] + p[2])
    minp = min(pixels, key=lambda p: p[0] + p[1] + p[2])
    c0 = rgb565(maxp[0], maxp[1], maxp[2])
    c1 = rgb565(minp[0], minp[1], minp[2])
    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        c1 = 0
    r0, g0, b0 = dxt5._rgb565(c0)
    r1, g1, b1 = dxt5._rgb565(c1)
    palette = [
        (r0, g0, b0),
        (r1, g1, b1),
        ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3),
        ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3),
    ]
    cbits = 0
    for i, p in enumerate(pixels):
        best = min(range(4), key=lambda k: (palette[k][0] - p[0]) ** 2 + (palette[k][1] - p[1]) ** 2 + (palette[k][2] - p[2]) ** 2)
        cbits |= best << (2 * i)
    out = bytearray(16)
    out[0] = a0
    out[1] = a1
    out[2:8] = (abits & ((1 << 48) - 1)).to_bytes(6, "little")
    struct.pack_into("<HH", out, 8, c0, c1)
    out[12:16] = (cbits & 0xFFFFFFFF).to_bytes(4, "little")
    return bytes(out)


def load_badge(path):
    raw = open(path, "rb").read()
    rows = []
    for y in range(H):
        row = bytearray(W * 4)
        base = y * W * 4
        for x in range(W):
            off = base + x * 4
            b, g, r, a = raw[off:off + 4]
            row[x * 4:x * 4 + 4] = bytes((r, g, b, a))
        rows.append(row)
    return rows


def main(title_raw, badge_raw, out_raw):
    b = bytearray(open(title_raw, "rb").read())
    badge = load_badge(badge_raw)
    for name, off in LOGOS:
        buf = bytes(b[off:off + BUF_SIZE])
        lin = bytearray(BUF_SIZE)
        for by in range(BH):
            for bx in range(BW):
                so = tiled_offset(bx, by, BW, 4)
                lin[(by * BW + bx) * 16:(by * BW + bx + 1) * 16] = buf[so:so + 16]
        rows = dxt5.decode_dxt5(bytes(lin), W, H)
        # Composite the badge over the decoded logo.
        for y in range(H):
            row = rows[y]
            for x in range(W):
                br, bg, bb, ba = badge[y][x * 4:x * 4 + 4]
                if ba == 0:
                    continue
                offp = x * 4
                da = row[offp + 3]
                oa = ba + (da * (255 - ba)) // 255
                if oa == 0:
                    continue
                for c, sc in enumerate((br, bg, bb)):
                    row[offp + c] = (sc * ba + row[offp + c] * da * (255 - ba) // 255) // oa if oa else 0
                row[offp + 3] = oa
        # Re-encode only the blocks touched by the badge.
        changed = 0
        for by in range(BH):
            for bx in range(BW):
                touched = False
                for py in range(4):
                    for px in range(4):
                        x, y = bx * 4 + px, by * 4 + py
                        if badge[y][x * 4 + 3] != 0:
                            touched = True
                if not touched:
                    continue
                pixels = []
                for py in range(4):
                    for px in range(4):
                        x = min(bx * 4 + px, W - 1)
                        y = min(by * 4 + py, H - 1)
                        pixels.append(tuple(rows[y][x * 4:x * 4 + 4]))
                block = encode_dxt5_block(pixels)
                so = tiled_offset(bx, by, BW, 4)
                b[off + so:off + so + 16] = block
                changed += 1
        print(f"{name}: composited {changed} DXT5 blocks")
        # Save a preview for inspection.
        newbuf = bytes(b[off:off + BUF_SIZE])
        lin2 = bytearray(BUF_SIZE)
        for by in range(BH):
            for bx in range(BW):
                so = tiled_offset(bx, by, BW, 4)
                lin2[(by * BW + bx) * 16:(by * BW + bx + 1) * 16] = newbuf[so:so + 16]
        new_rows = dxt5.decode_dxt5(bytes(lin2), W, H)
        dxt5.write_png(f"{out_raw}.{name}.png", new_rows, W, H, background=(30, 30, 30))
    open(out_raw, "wb").write(b)
    print("wrote", out_raw)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3])
