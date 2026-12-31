#!/usr/bin/env python3
"""Minimal DXT5 decode/encode and PNG writer (pure Python)."""
import struct
import zlib


def _rgb565(c):
    r = (c >> 11) & 31
    g = (c >> 5) & 63
    b = c & 31
    return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))


def _build_color_palette(c0, c1):
    r0, g0, b0 = _rgb565(c0)
    r1, g1, b1 = _rgb565(c1)
    if c0 > c1:
        return [
            (r0, g0, b0, 255),
            (r1, g1, b1, 255),
            ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3, 255),
            ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3, 255),
        ]
    c2 = ((r0 + r1) // 2, (g0 + g1) // 2, (b0 + b1) // 2, 255)
    return [(r0, g0, b0, 255), (r1, g1, b1, 255), c2, (0, 0, 0, 0)]


def decode_dxt5(data: bytes, width: int, height: int):
    """Returns list of rows, each a bytearray RGBA."""
    bw = (width + 3) // 4
    bh = (height + 3) // 4
    out = [bytearray(width * 4) for _ in range(height)]
    pos = 0
    for by in range(bh):
        for bx in range(bw):
            block = data[pos:pos + 16]
            pos += 16
            a0, a1 = block[0], block[1]
            abits = int.from_bytes(block[2:8], "little")
            if a0 > a1:
                alphas = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
            else:
                alphas = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
            c0, c1 = struct.unpack_from("<HH", block, 8)
            palette = _build_color_palette(c0, c1)
            cbits = int.from_bytes(block[12:16], "little")
            for py in range(4):
                y = by * 4 + py
                if y >= height:
                    break
                row = out[y]
                for px in range(4):
                    x = bx * 4 + px
                    if x >= width:
                        break
                    i = py * 4 + px
                    r, g, b, _ = palette[(cbits >> (2 * i)) & 3]
                    a = alphas[(abits >> (3 * i)) & 7]
                    off = x * 4
                    row[off] = r
                    row[off + 1] = g
                    row[off + 2] = b
                    row[off + 3] = a
    return out


def write_png(path: str, rows, width: int, height: int, background=None):
    """Writes RGBA rows as an 8-bit RGBA PNG. If background is (r,g,b), alpha-blends."""
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        row = rows[y]
        if background is None:
            raw += row
        else:
            br, bg, bb = background
            for x in range(width):
                off = x * 4
                a = row[off + 3]
                raw.append((row[off] * a + br * (255 - a)) // 255)
                raw.append((row[off + 1] * a + bg * (255 - a)) // 255)
                raw.append((row[off + 2] * a + bb * (255 - a)) // 255)
                raw.append(255)

    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)


if __name__ == "__main__":
    import sys
    raw = open(sys.argv[1], "rb").read()
    off = int(sys.argv[2], 0)
    w = int(sys.argv[3])
    h = int(sys.argv[4])
    rows = decode_dxt5(raw[off:off + ((w + 3) // 4) * ((h + 3) // 4) * 16], w, h)
    write_png(sys.argv[5], rows, w, h, background=(40, 40, 40))
    print("wrote", sys.argv[5])
