#!/usr/bin/env python3
"""Writes raw.dng: a tiny camera RAW for the Develop tests.

A 64 x 48 Bayer (RGGB) DNG from a pretend camera whose sensor sees linear sRGB, shot under warm light (about 3200 K, so
AsShotNeutral is that light's white): the left half a gray card at 18%, the right half white at 70%.
"""
import math
import struct
import sys

W, H = 64, 48
WHITE = 4095


def planckian(t):
    t2, t3 = t * t, t * t * t
    if t <= 4000:
        x = -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910
    else:
        x = -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390
    x2, x3 = x * x, x * x * x
    if t <= 2222:
        y = -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
    elif t <= 4000:
        y = -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
    else:
        y = 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483
    return x, y


XYZ_TO_SRGB = [[3.2404542, -1.5371385, -0.4985314], [-0.9692660, 1.8760108, 0.0415560], [0.0556434, -0.2040259, 1.0572252]]


def white(t):
    x, y = planckian(t)
    xyz = [x / y, 1.0, (1 - x - y) / y]
    rgb = [sum(XYZ_TO_SRGB[i][j] * xyz[j] for j in range(3)) for i in range(3)]
    return [v / rgb[1] for v in rgb]


light = white(3200)


def value(x, y, channel):
    reflectance = 0.18 if x < W // 2 else 0.7
    v = reflectance * light[channel] / max(light)
    return max(0, min(WHITE, round(v * WHITE)))


pixels = bytearray()
for y in range(H):
    for x in range(W):
        channel = [[0, 1], [1, 2]][y % 2][x % 2]
        pixels += struct.pack('<H', value(x, y, channel))


def rational(v, signed=False):
    d = 10000
    return (round(v * d), d)


entries = []


def tag(code, kind, values):
    entries.append((code, kind, values))


SHORT, LONG, ASCII, BYTE, RATIONAL, SRATIONAL = 3, 4, 2, 1, 5, 10
tag(254, LONG, [0])
tag(256, LONG, [W])
tag(257, LONG, [H])
tag(258, SHORT, [16])
tag(259, SHORT, [1])
tag(262, SHORT, [32803])
tag(271, ASCII, b'Test\0')
tag(272, ASCII, b'Camera\0')
tag(273, LONG, [0])  # Strip offset, patched below.
tag(274, SHORT, [1])
tag(277, SHORT, [1])
tag(278, LONG, [H])
tag(279, LONG, [len(pixels)])
tag(284, SHORT, [1])
tag(33421, SHORT, [2, 2])
tag(33422, BYTE, [0, 1, 1, 2])
tag(50706, BYTE, [1, 4, 0, 0])
tag(50707, BYTE, [1, 1, 0, 0])
tag(50708, ASCII, b'Test Camera\0')
tag(50714, LONG, [0])
tag(50717, LONG, [WHITE])
tag(50721, SRATIONAL, [rational(v) for row in XYZ_TO_SRGB for v in row])
tag(50728, RATIONAL, [rational(v / max(light)) for v in light])
tag(50778, SHORT, [21])

SIZES = {SHORT: 2, LONG: 4, ASCII: 1, BYTE: 1, RATIONAL: 8, SRATIONAL: 8}


def encode(kind, values):
    if kind == ASCII:
        return bytes(values)
    if kind == BYTE:
        return bytes(values)
    if kind == SHORT:
        return b''.join(struct.pack('<H', v) for v in values)
    if kind == LONG:
        return b''.join(struct.pack('<I', v) for v in values)
    if kind == RATIONAL:
        return b''.join(struct.pack('<II', n, d) for n, d in values)
    return b''.join(struct.pack('<ii', n, d) for n, d in values)


entries.sort()
ifd_offset = 8
ifd_size = 2 + 12 * len(entries) + 4
data_offset = ifd_offset + ifd_size
extra = bytearray()
encoded = []
for code, kind, values in entries:
    blob = encode(kind, values)
    count = len(values)
    if len(blob) <= 4:
        encoded.append((code, kind, count, blob.ljust(4, b'\0'), None))
    else:
        encoded.append((code, kind, count, None, len(extra)))
        extra += blob
        if len(extra) % 2:
            extra += b'\0'
strip_offset = data_offset + len(extra)
out = bytearray(b'II*\0' + struct.pack('<I', ifd_offset))
out += struct.pack('<H', len(entries))
for code, kind, count, inline, offset in encoded:
    if code == 273:
        inline = struct.pack('<I', strip_offset)
    out += struct.pack('<HHI', code, kind, count)
    out += inline if inline is not None else struct.pack('<I', data_offset + offset)
out += struct.pack('<I', 0)
out += extra
out += pixels
with open(sys.argv[1] if len(sys.argv) > 1 else 'raw.dng', 'wb') as f:
    f.write(out)
