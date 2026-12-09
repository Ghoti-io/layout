#!/usr/bin/env python3
#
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

"""Generate src/flow/quotes_cldr.c, the quotation marks of `quotes: auto`, from CLDR.

Usage:
  gen_quotes.py [--check] [--data DIR] [--out FILE]

DIR (default third_party/cldr) is what tools/cldr/fetch.sh puts there: LICENSE and every main/<locale>/delimiters.json
of the package tools/cldr/MANIFEST pins. It is checked against the MANIFEST's content digest before it is read; a
directory that is missing or does not match fails, naming tools/cldr/fetch.sh.

The output is a table from each CLDR locale id, lowercased (`fr-ch`, `zh-hant`, `und`), to its four quotation marks
(quotationStart, quotationEnd, alternateQuotationStart, alternateQuotationEnd), and the lookup quotes_internal.h
declares: RFC 4647 Lookup, the tag truncated subtag by subtag until it names a locale, `und` when none does. A locale
whose marks are those the lookup would give it without its own row (those of the first locale its truncation reaches)
is left out; `und` is always kept. Every locale is then looked up in the table as written, and a locale that does not
come back with its own marks fails the generator.

With --check nothing is written: the output is compared with FILE, and a difference fails with a summary of it.

Output is a pure function of the data: rows sorted by id (bytes), no timestamps.
"""

import argparse
import difflib
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
MANIFEST = ROOT / "tools" / "cldr" / "MANIFEST"
FETCH = "tools/cldr/fetch.sh"
KEYS = ("quotationStart", "quotationEnd", "alternateQuotationStart", "alternateQuotationEnd")


def show(path):
    """`path` relative to the library's root when it is under it, as the messages name it."""
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def fail(message):
    print("gen_quotes: %s" % message, file=sys.stderr)
    sys.exit(1)


def read_manifest():
    pins = {}
    for line in MANIFEST.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        key, _, value = line.partition("\t")
        pins[key] = value
    for key in ("package", "version", "url", "sha256", "content", "files"):
        if not pins.get(key):
            fail("tools/cldr/MANIFEST has no %s" % key)
    return pins


def content_digest(data):
    """The MANIFEST's content digest over every regular file under `data`."""
    lines = []
    for path in data.rglob("*"):
        if path.is_symlink() or not (path.is_file() or path.is_dir()):
            fail("%s is not a regular file: run %s" % (show(path), FETCH))
        if path.is_file():
            rel = path.relative_to(data).as_posix()
            lines.append((rel.encode("utf-8"), "%s  %s\n" % (hashlib.sha256(path.read_bytes()).hexdigest(), rel)))
    lines.sort()
    return hashlib.sha256("".join(line for _, line in lines).encode("utf-8")).hexdigest(), len(lines)


def truncate(tag):
    """One step of RFC 4647 section 3.4 Lookup: the last subtag removed; None when nothing is left. Must agree with the
    C below. Lookup also removes a single-character subtag left at the end, which no locale id ends in (load() checks),
    so a tag ending in one matches nothing and the next step removes it: the same answer, one lookup later."""
    cut = tag.rfind("-")
    if cut < 0:
        return None
    return tag[:cut]


def lookup(table, tag):
    while tag is not None:
        if tag in table:
            return table[tag]
        tag = truncate(tag)
    return table["und"]


def load(data):
    locales = {}
    for path in sorted((data / "main").iterdir()):
        name = path.name
        if not name.isascii() or not all(c.isalnum() or c == "-" for c in name) or "" in name.split("-"):
            fail("%s: not a locale id" % name)
        if len(name.split("-")) > 1 and len(name.split("-")[-1]) == 1:
            fail("%s: a locale id ending in a single-character subtag, which the lookup would not try" % name)
        try:
            doc = json.loads((path / "delimiters.json").read_text(encoding="utf-8"))
            delimiters = doc["main"][name]["delimiters"]
        except (OSError, ValueError, KeyError, TypeError) as e:
            fail("%s/delimiters.json: %s" % (name, e))
        marks = []
        for key in KEYS:
            value = delimiters.get(key)
            if not isinstance(value, str) or not value or "\0" in value:
                fail("%s/delimiters.json: %s is not a non-empty string" % (name, key))
            marks.append(value)
        lower = name.lower()
        if lower in locales:
            fail("%s: two locales with this id ignoring case" % name)
        locales[lower] = tuple(marks)
    if "und" not in locales:
        fail("no `und` locale")
    return locales


def compact(locales):
    kept = {"und": locales["und"]}
    # A locale's truncations are shorter, so deciding them first decides what it would get without a row.
    for lid in sorted(locales, key=lambda i: (i.count("-"), len(i), i.encode("utf-8"))):
        if lid == "und":
            continue
        if lookup(kept, truncate(lid)) != locales[lid]:
            kept[lid] = locales[lid]
    for lid, marks in locales.items():
        if lookup(kept, lid) != marks:
            fail("%s: the compacted table answers %r, CLDR %r" % (lid, lookup(kept, lid), marks))
    return kept


def c_string(s):
    return '"' + "".join(chr(b) if 0x20 <= b < 0x7F and chr(b) not in '"\\?' else "\\%03o" % b
                         for b in s.encode("utf-8")) + '"'


def codepoints(s):
    return " ".join("U+%04X" % ord(c) for c in s)


HEADER = """\
/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 *
 * Ghoti.io Layout is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * Generated by tools/cldr/gen_quotes.py, do not edit.
 *
 * The quotation marks of `quotes: auto` (quotes_internal.h), from the CLDR
 * data of the npm package %(package)s %(version)s,
 *   %(url)s
 *   SHA-256 %(sha256)s
 * fetched by tools/cldr/fetch.sh. The data is under the Unicode License v3
 * (SPDX Unicode-3.0); its notice is in THIRD_PARTY_NOTICES.md.
 *
 * %(kept)d of CLDR's %(total)d locales have a row: a locale whose marks are those
 * its truncation would reach without its row is left out.
 */

#include "quotes_internal.h"

#include <stddef.h>
#include <stdint.h>

"""

LOOKUP = """\
/* -1, 0 or 1 as `tag` (its first `length` bytes, ASCII letters folded to lower case) sorts before, as or after `id`. */
static int compare(const char * tag, size_t length, const char * id) {
  size_t i = 0;
  for (; i < length && id[i] != '\\0'; ++i) {
    unsigned char c = (unsigned char)tag[i];
    unsigned char d = (unsigned char)id[i];
    if (c >= 'A' && c <= 'Z') {
      c = (unsigned char)(c - 'A' + 'a');
    }
    if (c != d) {
      return c < d ? -1 : 1;
    }
  }
  if (i < length) {
    return 1;
  }
  return id[i] == '\\0' ? 0 : -1;
}

static const GLAY_QuoteMarks * find(const char * tag, size_t length) {
  size_t lo = 0;
  size_t hi = sizeof(locales) / sizeof(locales[0]);
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = compare(tag, length, locales[mid].id);
    if (c == 0) {
      return &marks[locales[mid].marks];
    }
    if (c < 0) {
      hi = mid;
    }
    else {
      lo = mid + 1;
    }
  }
  return NULL;
}

const GLAY_QuoteMarks * glay__quotes_for_language(const char * tag, size_t length) {
  if (tag != NULL) {
    while (length > 0) {
      const GLAY_QuoteMarks * found = find(tag, length);
      if (found != NULL) {
        return found;
      }
      /* RFC 4647 section 3.4: remove the last subtag. (It removes a single-character subtag left at the end too;
         no locale id ends in one, so trying it matches nothing and the next step removes it.) */
      while (length > 0 && tag[length - 1] != '-') {
        --length;
      }
      if (length == 0) {
        break;
      }
      --length;
    }
  }
  return &marks[UND];
}
"""


def generate(pins, locales, kept):
    sets = sorted(set(kept.values()), key=lambda m: tuple(s.encode("utf-8") for s in m))
    if len(sets) > 255:
        fail("%d distinct sets of marks do not fit the uint8_t index" % len(sets))
    index = {m: i for i, m in enumerate(sets)}
    out = [HEADER % dict(pins, kept=len(kept), total=len(locales))]
    out.append("/* Each distinct set: {open: quotationStart, alternateQuotationStart}, "
               "{close: quotationEnd, alternateQuotationEnd}. */\n")
    out.append("static const GLAY_QuoteMarks marks[%d] = {\n" % len(sets))
    for i, (qs, qe, aqs, aqe) in enumerate(sets):
        out.append("  {{%s, %s}, {%s, %s}}, /* %d: %s %s, %s %s */\n" % (
            c_string(qs), c_string(aqs), c_string(qe), c_string(aqe), i,
            codepoints(qs), codepoints(qe), codepoints(aqs), codepoints(aqe)))
    out.append("};\n\n")
    out.append("#define UND %d\n\n" % index[kept["und"]])
    out.append("/* Sorted by id (bytes), which compare() and find() rely on. */\n")
    out.append("static const struct {\n  const char * id;\n  uint8_t marks;\n} locales[%d] = {\n" % len(kept))
    for lid in sorted(kept, key=lambda i: i.encode("utf-8")):
        out.append("  {%s, %d},\n" % (c_string(lid), index[kept[lid]]))
    out.append("};\n\n")
    out.append(LOOKUP)
    return "".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="compare with FILE instead of writing it")
    parser.add_argument("--data", type=Path, default=ROOT / "third_party" / "cldr")
    parser.add_argument("--out", type=Path, default=ROOT / "src" / "flow" / "quotes_cldr.c")
    args = parser.parse_args()

    pins = read_manifest()
    if not args.data.is_dir():
        fail("%s is missing: run %s" % (show(args.data), FETCH))
    digest, count = content_digest(args.data)
    if digest != pins["content"]:
        fail("%s: content digest %s (%d files), pinned %s: run %s" % (show(args.data), digest, count, pins["content"], FETCH))

    locales = load(args.data)
    kept = compact(locales)
    text = generate(pins, locales, kept)

    if args.check:
        try:
            have = args.out.read_text(encoding="utf-8")
        except OSError as e:
            fail("%s: %s: run tools/cldr/gen_quotes.py" % (show(args.out), e.strerror))
        if have != text:
            diff = list(difflib.unified_diff(have.splitlines(), text.splitlines(), show(args.out), "generated", lineterm=""))
            changed = sum(1 for line in diff[2:] if line[:1] in "+-")
            for line in diff[:40]:
                print(line, file=sys.stderr)
            if len(diff) > 40:
                print("... %d more diff lines" % (len(diff) - 40), file=sys.stderr)
            fail("%s is out of date (%d lines differ): run tools/cldr/gen_quotes.py" % (show(args.out), changed))
        return
    args.out.write_bytes(text.encode("ascii"))


if __name__ == "__main__":
    main()
