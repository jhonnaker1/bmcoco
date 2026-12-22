#!/usr/bin/env python3
#
# check_png.py - checks a BMCoco screen capture for run_tests.sh.
#
#   check_png.py FILE.png [SHOT.ppm]
#
# Reads the PNG strictly (signature, chunk order, lengths and CRCs, the
# compressed data's size and checksum), and compares it with a screenshot of
# the same picture from the simulator, if given: all but the frame counter
# (and its colour fringe) that make_test_rom.py's ROM has at the top right.
#

import struct
import sys
import zlib


def read_png(name):
    data = open(name, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos, chunks = 8, []
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        crc = struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])[0]
        assert len(body) == length and zlib.crc32(kind + body) == crc, "bad %s chunk" % kind
        chunks.append((kind, body))
        pos += 12 + length
    kinds = [k for k, _ in chunks]
    assert kinds[:2] == [b"IHDR", b"pHYs"] and kinds[-1] == b"IEND", "chunks: %s" % kinds
    assert set(kinds[2:-1]) == {b"IDAT"}, "chunks: %s" % kinds
    w, h, depth, colour, comp, filt, lace = struct.unpack(">IIBBBBB", chunks[0][1])
    assert (depth, colour, comp, filt, lace) == (8, 2, 0, 0, 0), "format"
    raw = zlib.decompress(b"".join(b for k, b in chunks if k == b"IDAT"))
    stride = 1 + w * 3
    assert len(raw) == stride * h, "%d bytes of picture, not %d" % (len(raw), stride * h)
    rows = [raw[y * stride:(y + 1) * stride] for y in range(h)]
    assert all(r[0] == 0 for r in rows), "row filters"
    return w, h, b"".join(r[1:] for r in rows)


def read_ppm(name):
    data = open(name, "rb").read()
    magic, w, h, depth = data.split(None, 4)[:4]
    assert magic == b"P6" and depth == b"255"
    w, h = int(w), int(h)
    return w, h, data[len(data) - w * h * 3:]


def main():
    w, h, pixels = read_png(sys.argv[1])
    print("%dx%d, %d colours" % (w, h, len({pixels[i:i + 3] for i in range(0, len(pixels), 3)})))
    if len(sys.argv) > 2:
        sw, sh, shot = read_ppm(sys.argv[2])
        assert (w, h) == (sw, sh), "the screenshot is %dx%d" % (sw, sh)
        # 5 and 6 bit colours, rounded to 8 bits in two ways.
        worst = max(abs(a - b) for i, (a, b) in enumerate(zip(pixels, shot))
                    if not (556 <= i // 3 % w < 580 and 8 <= i // 3 // w < 32))
        assert worst <= 1, "a colour is %d off" % worst


try:
    main()
except (AssertionError, OSError, zlib.error, struct.error) as e:
    print("%s: %s" % (sys.argv[1], e))
    sys.exit(1)
