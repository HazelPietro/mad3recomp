#!/usr/bin/env python3
"""Read and write Vicious Engine archives (MAP, GAM, LOC, LS, RGN, ...).

Header (big endian):
  8 bytes  magic / signature
  uint32   uncompressed size
  uint32   chunk count
  uint32   chunk[k] offsets; the top bit marks an uncompressed 32 KiB chunk
  data     LZF-compressed chunks (or raw 32 KiB chunks when the top bit is set)
"""
import argparse
import struct
import sys

CHUNK = 32768
RAW_FLAG = 0x80000000


def lzf_decompress(src: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(src)
    while i < n:
        ctrl = src[i]
        i += 1
        if ctrl < 32:
            length = ctrl + 1
            out += src[i:i + length]
            i += length
        else:
            length = ctrl >> 5
            offset = (ctrl & 0x1F) << 8
            if length == 7:
                length += src[i]
                i += 1
            offset += src[i]
            i += 1
            ref = len(out) - offset - 1
            if ref < 0:
                raise ValueError(f"bad LZF reference at input offset {i}")
            length += 2
            if ref + length <= len(out):
                out += out[ref:ref + length]
            else:
                for k in range(length):
                    out.append(out[ref + k])
    return bytes(out)


def lzf_compress(src: bytes) -> bytes:
    """Standard LZF; returns a stream that lzf_decompress recovers."""
    out = bytearray()
    n = len(src)
    table = {}
    lit = 0
    i = 0

    def flush_literals(end: int):
        nonlocal lit
        while lit < end:
            run = min(end - lit, 32)
            out.append(run - 1)
            out.extend(src[lit:lit + run])
            lit += run

    while i < n:
        best_len = 0
        best_off = 0
        if i + 2 < n:
            key = src[i:i + 3]
            candidates = table.get(key)
            if candidates:
                for ref in reversed(candidates[-32:]):
                    off = i - ref - 1
                    if off < 0 or off >= 8192:
                        continue
                    max_len = min(264, n - i)
                    length = 0
                    while length < max_len and src[ref + length] == src[i + length]:
                        length += 1
                    if length > best_len:
                        best_len = length
                        best_off = off
                        if length == max_len:
                            break
            table.setdefault(key, []).append(i)
            if len(table[key]) > 64:
                del table[key][:-32]
        if best_len >= 3:
            flush_literals(i)
            length = best_len - 2
            if length < 7:
                out.append((length << 5) | (best_off >> 8))
            else:
                out.append((7 << 5) | (best_off >> 8))
                out.append(length - 7)
            out.append(best_off & 0xFF)
            # index the bytes covered by the match
            end = min(i + best_len, n - 2)
            for j in range(i + 1, end):
                k = src[j:j + 3]
                table.setdefault(k, []).append(j)
                if len(table[k]) > 64:
                    del table[k][:-32]
            i += best_len
            lit = i
        else:
            i += 1
    flush_literals(n)
    return bytes(out)


def unpack_archive(data: bytes):
    if len(data) < 16:
        raise ValueError("file too short")
    magic = data[:8]
    usize, count = struct.unpack_from(">II", data, 8)
    # The offset table has one more entry than the number of chunks: the last entry
    # is the end-of-file sentinel.
    if count < 2:
        raise ValueError("archive has no payload chunks")
    raw_offsets = struct.unpack_from(f">{count}I", data, 16)
    offsets = [x & 0x7FFFFFFF for x in raw_offsets]
    out = bytearray()
    for ci in range(count - 1):
        start = offsets[ci]
        end = offsets[ci + 1]
        chunk = data[start:end]
        if raw_offsets[ci] & RAW_FLAG:
            out += chunk
        else:
            out += lzf_decompress(chunk)
    if len(out) != usize:
        raise ValueError(f"unexpected uncompressed size {len(out)}, header says {usize}")
    return magic, bytes(out)


def pack_archive(magic: bytes, raw: bytes, compress_level: int = 0) -> bytes:
    """compress_level 0 compresses every chunk that shrinks (like the original)."""
    chunks = []
    raw_flags = []
    for i in range(0, max(1, len(raw)), CHUNK):
        block = raw[i:i + CHUNK]
        if not block:
            break
        packed = lzf_compress(block)
        if len(packed) >= len(block):
            chunks.append(block)
            raw_flags.append(True)
        else:
            chunks.append(packed)
            raw_flags.append(False)
    # Original archives store chunk_count + 1 offsets; the final offset is the file size.
    count_field = len(chunks) + 1
    header_size = 16 + 4 * count_field
    offsets = []
    pos = header_size
    for chunk in chunks:
        offsets.append(pos)
        pos += len(chunk)
    offsets.append(pos)  # end-of-file sentinel
    out = bytearray(magic)
    out += struct.pack(">II", len(raw), count_field)
    for off, is_raw in zip(offsets[:-1], raw_flags):
        out += struct.pack(">I", off | (RAW_FLAG if is_raw else 0))
    out += struct.pack(">I", offsets[-1])
    for chunk in chunks:
        out += chunk
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)
    ex = sub.add_parser("extract")
    ex.add_argument("archive")
    ex.add_argument("raw")
    pk = sub.add_parser("pack")
    pk.add_argument("archive")
    pk.add_argument("raw")
    args = ap.parse_args()
    if args.cmd == "extract":
        magic, raw = unpack_archive(open(args.archive, "rb").read())
        open(args.raw, "wb").write(raw)
        print(f"{args.archive}: magic={magic.hex()} raw={len(raw)}")
    else:
        data = open(args.archive, "rb").read()
        magic = data[:8]
        raw = open(args.raw, "rb").read()
        packed = pack_archive(magic, raw)
        open(args.archive, "wb").write(packed)
        print(f"{args.archive}: magic={magic.hex()} raw={len(raw)} packed={len(packed)}")


if __name__ == "__main__":
    main()
