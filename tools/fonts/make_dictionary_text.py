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
"""Make tests/data/fonts/dictionary-text.ttf, a font for text a line breaks by
dictionary or by phrase: Lao, Khmer, Myanmar and Japanese, with Basic Latin.

Every glyph is a box, so only the advances matter: an ideograph, kana or
full-width form is 1 em, a half-width form, a Latin character and a space are
half an em, a Lao, Khmer or Myanmar letter or spacing sign is 0.6 em, and a
combining mark has no advance. The line box is Ahem's, ascent 0.8 em and
descent 0.2 em. No outline is taken from another font.

Usage: make_dictionary_text.py OUTPUT
"""

import struct
import sys
import unicodedata

UPEM = 1000
ASCENT = 800
DESCENT = -200

# The blocks taken whole (their assigned characters).
BLOCKS = [(0x0020, 0x007E), (0x0E81, 0x0EDF), (0x1000, 0x109F), (0x1780, 0x17F9), (0x3000, 0x30FF), (0xFF00, 0xFF9F)]

# The ideographs of the Japanese phrase texts.
IDEOGRAPHS = "明日天気良散歩行今図書館本借友達公園予定彼難言後答午時駅会読文章含語技術進"


def advance(cp):
    category = unicodedata.category(chr(cp))
    if category in ("Mn", "Me", "Cf"):
        return 0
    if cp < 0x80 or 0xFF61 <= cp <= 0xFF9F:
        return 500
    if cp < 0x3000:
        return 600
    return 1000


def codepoints():
    found = {ord(c) for c in IDEOGRAPHS}
    for first, last in BLOCKS:
        found.update(cp for cp in range(first, last + 1) if unicodedata.category(chr(cp)) != "Cn")
    return sorted(found)


def box(width):
    """A rectangle inside the advance, clockwise; nothing for a zero advance."""
    if not width:
        return b""
    x0, y0, x1, y1 = width // 10, 0, width - width // 10, 700
    data = struct.pack(">hhhhhHH", 1, x0, y0, x1, y1, 3, 0)
    data += bytes([1, 1, 1, 1])  # four on-curve points, 16-bit deltas
    data += struct.pack(">hhhh", x0, 0, x1 - x0, 0)
    data += struct.pack(">hhhh", y0, y1 - y0, 0, y0 - y1)
    return data + b"\0" * (-len(data) % 4)


def cmap(cps):
    """A format 4 subtable: one segment a run of characters whose glyphs run too (glyph i + 1 is cps[i])."""
    segments = []
    for glyph, cp in enumerate(cps, 1):
        if segments and segments[-1][1] == cp - 1:
            segments[-1][1] = cp
        else:
            segments.append([cp, cp, glyph])
    segments.append([0xFFFF, 0xFFFF, 0])
    n = len(segments)
    power = 1
    while power * 2 <= n:
        power *= 2
    body = b"".join(struct.pack(">H", s[1]) for s in segments) + struct.pack(">H", 0)
    body += b"".join(struct.pack(">H", s[0]) for s in segments)
    body += b"".join(struct.pack(">H", (s[2] - s[0]) & 0xFFFF) for s in segments)
    body += struct.pack(">H", 0) * n
    sub = struct.pack(">HHHHHHH", 4, 14 + len(body), 0, n * 2, power * 2, power.bit_length() - 1, n * 2 - power * 2) + body
    return struct.pack(">HHHHIHHI", 0, 2, 0, 3, 20, 3, 1, 20) + sub


def name():
    records = [(1, "Dictionary Text"), (2, "Regular"), (3, "Ghoti.io: Dictionary Text"), (4, "Dictionary Text"),
               (5, "Version 1.0"), (6, "DictionaryText")]
    strings = b""
    entries = b""
    for name_id, text in records:
        encoded = text.encode("utf-16-be")
        entries += struct.pack(">HHHHHH", 3, 1, 0x409, name_id, len(encoded), len(strings))
        strings += encoded
    return struct.pack(">HHH", 0, len(records), 6 + len(entries)) + entries + strings


def checksum(data):
    data += b"\0" * (-len(data) % 4)
    return sum(struct.unpack(">%dI" % (len(data) // 4), data)) & 0xFFFFFFFF


def build():
    cps = codepoints()
    advances = [600] + [advance(cp) for cp in cps]
    glyphs = [box(600)] + [b"" if cp in (0x20, 0x3000) else box(a) for cp, a in zip(cps, advances[1:])]
    offsets = [0]
    for g in glyphs:
        offsets.append(offsets[-1] + len(g))
    count = len(glyphs)
    lsb = [a // 10 if g else 0 for a, g in zip(advances, glyphs)]
    tables = {
        b"OS/2": struct.pack(">HhHHHhhhhhhhhhhh10sIIII4sHHHhhhHHIIhhHHH", 4, 600, 400, 5, 0, 650, 700, 0, 140, 650, 700,
                             0, 480, 50, 250, 0, b"\0" * 10, 0, 0, 0, 0, b"GHOT", 0x40 | 0x80, cps[0], cps[-1],
                             ASCENT, DESCENT, 0, ASCENT, -DESCENT, 1, 0, 500, 700, 0, 0x20, 0),
        b"cmap": cmap(cps),
        b"glyf": b"".join(glyphs),
        b"head": struct.pack(">IIIIHHqqhhhhHHhhh", 0x10000, 0x10000, 0, 0x5F0F3CF5, 3, UPEM, 0, 0, 0, 0, 900, 700, 0, 8,
                             2, 1, 0),
        b"hhea": struct.pack(">IhhhHhhhhhhhhhhhH", 0x10000, ASCENT, DESCENT, 0, 1000, 0, 0, 900, 1, 0, 0, 0, 0, 0, 0, 0,
                             count),
        b"hmtx": b"".join(struct.pack(">Hh", a, b) for a, b in zip(advances, lsb)),
        b"loca": b"".join(struct.pack(">I", o) for o in offsets),
        b"maxp": struct.pack(">IHHHHHHHHHHHHHH", 0x10000, count, 4, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0),
        b"name": name(),
        b"post": struct.pack(">IIhhIIIII", 0x30000, 0, -100, 50, 0, 0, 0, 0, 0),
    }
    n = len(tables)
    power = 1
    while power * 2 <= n:
        power *= 2
    header = struct.pack(">IHHHH", 0x10000, n, power * 16, power.bit_length() - 1, n * 16 - power * 16)
    offset = 12 + 16 * n
    directory = b""
    body = b""
    head_at = 0
    for tag in sorted(tables):
        data = tables[tag]
        if tag == b"head":
            head_at = offset
        directory += struct.pack(">4sIII", tag, checksum(data), offset, len(data))
        padded = data + b"\0" * (-len(data) % 4)
        body += padded
        offset += len(padded)
    font = bytearray(header + directory + body)
    struct.pack_into(">I", font, head_at + 8, (0xB1B0AFBA - checksum(bytes(font))) & 0xFFFFFFFF)
    return bytes(font)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: make_dictionary_text.py OUTPUT")
    with open(sys.argv[1], "wb") as out:
        out.write(build())
