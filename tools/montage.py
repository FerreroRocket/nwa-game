#!/usr/bin/env python3
"""Tile PNG screenshots into one sheet (for looking at many at once).

usage: python3 tools/montage.py OUT.png COLS IN1.png IN2.png ...
Pure Python (no PIL); RGB 8-bit PNGs as written by the desktop build."""
import struct
import sys
import zlib


def read_png(path):
    data = open(path, 'rb').read()
    i, idat = 8, b''
    while i < len(data):
        n = struct.unpack('>I', data[i:i + 4])[0]
        t, c = data[i + 4:i + 8], data[i + 8:i + 8 + n]
        i += 12 + n
        if t == b'IHDR':
            w, h = struct.unpack('>II', c[:8])
            ct = c[9]
        elif t == b'IDAT':
            idat += c
    raw = zlib.decompress(idat)
    bpp = 3 if ct == 2 else 4
    rows, prev, k = [], bytearray(w * bpp), 0
    for _ in range(h):
        f = raw[k]
        k += 1
        line = bytearray(raw[k:k + w * bpp])
        k += w * bpp
        for x in range(len(line)):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        if bpp == 4:
            line = bytearray(b for j, b in enumerate(line) if j % 4 != 3)
        rows.append(bytes(line))
        prev = bytearray(raw[k - w * bpp:k]) if False else prev
        prev = line if bpp == 3 else prev
    return w, h, rows


def write_png(path, w, h, rows):
    raw = b''.join(b'\x00' + r for r in rows)

    def chunk(t, c):
        return struct.pack('>I', len(c)) + t + c + struct.pack('>I', zlib.crc32(t + c) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def main():
    out, cols, paths = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    imgs = [read_png(p) for p in paths]
    w, h = imgs[0][0], imgs[0][1]
    nrows = (len(imgs) + cols - 1) // cols
    W, H = cols * (w + 2), nrows * (h + 2)
    sheet = [bytearray(b'\x20' * (W * 3)) for _ in range(H)]
    for i, (iw, ih, rows) in enumerate(imgs):
        ox, oy = (i % cols) * (w + 2), (i // cols) * (h + 2)
        for y in range(ih):
            sheet[oy + y][ox * 3:(ox + iw) * 3] = rows[y]
    write_png(out, W, H, [bytes(r) for r in sheet])


if __name__ == '__main__':
    main()
