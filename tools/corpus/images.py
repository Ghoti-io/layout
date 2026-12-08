#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout.
#
# Ghoti.io Layout is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""The images layout's corpus cases use (design.md §11), written by this script and by nothing else.

Usage:
  images.py DIR        write every image into DIR (made if missing), each as /images/<name> serves it

Nothing is fetched: each image is made here from its description, byte by byte, with Python's standard library. The
recordings name this file's SHA-256 (record.py writes it into each recording's header, and corpus.py refuses one
made with another version), so an image cannot change under a recording. The driver serves DIR at /images/, and the
corpus's answers read the same files (answers.c measures them as a browser's decoder would: a PNG's and a JPEG's
pixel size, a JPEG's EXIF orientation, an SVG's `width`, `height` and `viewBox`).

The images:

- png-40x20.png, png-30x30.png, png-10x10.png, png-1x1.png: solid-colored raster images, no resolution chunk (so
  their natural size is their pixel size at 1dppx in both browsers).
- jpeg-40x20-turned.jpg: a 40x20-pixel grayscale baseline JPEG whose EXIF orientation is 6 (turned a quarter
  clockwise): under `image-orientation: from-image`, the initial value, its natural size is 20x40.
- svg-40x20.svg: `width="40" height="20"`: a natural size and a ratio of 2.
- svg-ratio.svg: `viewBox="0 0 200 100"` and no size: a ratio of 2 and no natural size.
- svg-w40.svg: `width="40"` and nothing else: a natural width, no height, no ratio.
- svg-none.svg: no size and no viewBox: nothing natural (the default object size applies).
"""

import os
import struct
import sys
import zlib


def png(width, height, rgb):
    """A truecolor PNG of one color, no ancillary chunks."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    row = b"\x00" + bytes(rgb) * width  # filter type 0 (None) for every scanline
    raw = row * height
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)  # 8-bit, truecolor, deflate, adaptive, no interlace
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def jpeg(width, height, orientation):
    """A grayscale baseline JPEG, every 8x8 block mid-gray (a zero DC difference and an immediate end of block), with
    an EXIF APP1 segment holding one tag, the orientation. Each Huffman table holds the one code it needs, `0` of length
    1: the DC table category 0, the AC table end-of-block."""
    def segment(marker, payload):
        return struct.pack(">BBH", 0xFF, marker, len(payload) + 2) + payload

    # TIFF, big-endian: the header, then IFD0 at offset 8 with one entry (0x0112 Orientation, SHORT, count 1), no next IFD.
    tiff = b"MM\x00\x2a" + struct.pack(">I", 8) + struct.pack(">H", 1)
    tiff += struct.pack(">HHIHH", 0x0112, 3, 1, orientation, 0) + struct.pack(">I", 0)
    app1 = segment(0xE1, b"Exif\x00\x00" + tiff)
    dqt = segment(0xDB, b"\x00" + b"\x01" * 64)
    sof0 = segment(0xC0, struct.pack(">BHHB", 8, height, width, 1) + b"\x01\x11\x00")
    one_code = bytes([1] + [0] * 15) + b"\x00"  # one code of length 1, for symbol 0
    dht = segment(0xC4, b"\x00" + one_code + b"\x10" + one_code)
    sos = segment(0xDA, b"\x01" + b"\x01\x00" + b"\x00\x3f\x00")
    blocks = ((width + 7) // 8) * ((height + 7) // 8)
    bits = "00" * blocks  # per block: DC `0` (category 0), AC `0` (end of block)
    bits += "1" * (-len(bits) % 8)  # padded with ones to a whole byte
    data = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
    assert b"\xff" not in data  # no byte to stuff
    return b"\xff\xd8" + app1 + dqt + sof0 + dht + sos + data + b"\xff\xd9"


def svg(attributes):
    return ('<svg xmlns="http://www.w3.org/2000/svg"%s><rect x="0" y="0" width="100%%" height="100%%" fill="green"/></svg>\n'
            % attributes).encode()


IMAGES = {
    "png-40x20.png": lambda: png(40, 20, (0, 128, 0)),
    "png-30x30.png": lambda: png(30, 30, (0, 0, 128)),
    "png-10x10.png": lambda: png(10, 10, (128, 0, 0)),
    "png-1x1.png": lambda: png(1, 1, (0, 0, 0)),
    "jpeg-40x20-turned.jpg": lambda: jpeg(40, 20, 6),
    "svg-40x20.svg": lambda: svg(' width="40" height="20"'),
    "svg-ratio.svg": lambda: svg(' viewBox="0 0 200 100"'),
    "svg-w40.svg": lambda: svg(' width="40"'),
    "svg-none.svg": lambda: svg(""),
}


def write(directory):
    os.makedirs(directory, exist_ok=True)
    for name, make in sorted(IMAGES.items()):
        with open(os.path.join(directory, name), "wb") as handle:
            handle.write(make())


def main(argv):
    if len(argv) != 2:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    write(argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
