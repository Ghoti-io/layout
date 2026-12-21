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

"""Generate the operator dictionary of MathML Core, and check the text's tables against each other.

Usage:
  gen_operators.py [--check] [--data DIR] [--out-dir DIR]

--data (default third_party/mathml) is what tools/math/fetch.sh puts there; every file is checked against the SHA-256 in
tools/math/SOURCES before it is read. Two files are written, under --out-dir (default the library's root):

  src/math/dict_table.c            the dictionary, the stretch axis and the combining equivalences, for src/math/dict.c
  tests/data/math/operators.tsv    the human-readable dictionary, which the unit tests look up entry by entry

The first is made from the normative tables: the category of each (content, form) and each category's values. The second
is made from the informative table, so the tests do not compare the library with its own source. Before either is
written, category() below, which is the text's algorithm over its hexadecimal table, answers for every entry of every
reading, and these must agree or the generator fails:

  - the category table and the hexadecimal table, entry for entry;
  - the counts of entries and ranges each table states, and what it holds;
  - the human-readable table: each entry's spacing and properties with what its category gives, its stretch axis with
    the list of inline-axis characters, its fence and separator with the two special tables, and nothing missing;
  - the web platform tests' dictionary, entry for entry, its stretch axis included;
  - an entry the human-readable table lists with the default values, with what the fallback to other forms gives it.

What is known to disagree is listed in KNOWN_FALLBACK, KNOWN_WPT and KNOWN_COMBINING, with the reason. A disagreement
that is not listed fails, and so does a listed one that is gone.

With --check nothing is written: the output is compared with the files, and a difference fails with a summary of it. Then
each of PLANTS, a defect put into one of the texts in memory, has to make a comparison fail with the message it names.

Output is a pure function of the data: sorted rows, no timestamps.
"""

import argparse
import difflib
import hashlib
import html
import json
import re
import sys
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
SOURCES = ROOT / "tools" / "math" / "SOURCES"
FETCH = "tools/math/fetch.sh"
TABLE = Path("src/math/dict_table.c")
ENTRIES = Path("tests/data/math/operators.tsv")

FORMS = ("infix", "prefix", "postfix")  # In the order of the text's encoding: 0, 1, 2.
FLAGS = ("stretchy", "symmetric", "largeop", "movablelimits")
CATEGORIES = ("Default", "ForceDefault") + tuple("ABCDEFGHIJKLM")
# The lengths the tables use, in eighteenths of an em.
EMS = {"0": 0, "0.16666666666666666em": 3, "0.2222222222222222em": 4, "0.2777777777777778em": 5}

# Where the text's algorithm keeps the two-character operators.
PAIR_BASE = 0x0320
PAIR_LAST = 0x03FF
OVERLAYS = "\u0338\u20D2"
ARABIC = (0x1EEF0, 0x1EEF1)
FORCED = (0x007C, 0x223C)

# The human-readable table lists `||` as infix with the default spacing. The normative algorithm has no category for it
# and, unlike `|` and U+223C, no ForceDefault, so where the author gave no `form` it goes on to the postfix entry, which
# has no spacing. The normative text decides.
KNOWN_FALLBACK = {("||", "infix"): "E"}
# The web platform tests' entries that are not the text's. They list U+00A0 with no values, once under a form that does
# not exist: no entries. Their spacing of `/` is the one the text had before it was set to 0 (w3c/mathml-core issue 260,
# 2024-11-01); their file is of 2022-03-30.
KNOWN_WPT = {
    ("\u00a0", "infix"): {},
    ("\u00a0", "prefix"): {},
    ("\u00a0", "suffix"): {},
    ("/", "infix"): {"lspace": 4, "rspace": 4},
}
# (style, spacing, combining): the table says "above" of a character that Unicode places below.
KNOWN_COMBINING = {("above", 0x2192, 0x20EF), ("above", 0x27F6, 0x20EF)}


def show(path):
    """`path` relative to the library's root when it is under it, as the messages name it."""
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


class Disagreement(Exception):
    """What stops the generator; main() prints it."""


def fail(message):
    raise Disagreement(message)


def expect(condition, message):
    if not condition:
        fail(message)


def read_sources(data):
    """Every file of SOURCES as text, by name, after its hash is checked; and the commits, by repository."""
    texts, commits = {}, {}
    for line in SOURCES.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        want, name, repo, commit, _ = line.split("\t")
        path = data / name
        if not path.is_file():
            fail("%s is missing: run %s" % (show(path), FETCH))
        raw = path.read_bytes()
        got = hashlib.sha256(raw).hexdigest()
        expect(got == want, "%s: SHA-256 %s, pinned %s: run %s" % (show(path), got, want, FETCH))
        expect(commits.setdefault(repo, commit) == commit, "tools/math/SOURCES: two commits of %s" % repo)
        texts[name] = raw.decode("utf-8")
    return texts, commits


def figure(text, name):
    """The body of the <figure> whose id is `name`."""
    found = re.findall(r'<figure id="%s">(.*?)</figure>' % re.escape(name), text, re.S)
    expect(len(found) == 1, "%d figures named %s" % (len(found), name))
    return found[0]


def rows(body, columns):
    """The cells of each row after the header row, tags kept."""
    out = []
    for row in re.findall(r"<tr\b[^>]*>(.*?)</tr>", body, re.S)[1:]:
        cells = re.findall(r"<td>(.*?)</td>", row, re.S)
        expect(len(cells) == columns, "a row of %d cells, not %d: %s" % (len(cells), columns, row[:120]))
        out.append(cells)
    return out


def strip(cell):
    return re.sub(r"</?code>", "", cell).strip()


def parse_ranges(text, prefix):
    """`[U+0028–U+0029], {U+005B}, U+005D, ` as (first, last) pairs; `prefix` is `U+` or `0x`."""
    item = re.escape(prefix) + r"([0-9A-F]{4,6})"
    out = []
    rest = text
    while rest:
        m = re.match(r"(?:\[%s–%s\]|\{%s\}|%s), ?" % (item, item, item, item), rest)
        expect(m, "not a list of ranges at: %s" % rest[:60])
        a, b, c, d = m.groups()
        first = int(a or c or d, 16)
        last = int(b, 16) if b else first
        expect(first <= last, "a range that ends before it starts: %s" % m.group(0))
        out.append((first, last))
        rest = rest[m.end():]
    return out


def expand(ranges, what):
    out = [c for first, last in ranges for c in range(first, last + 1)]
    expect(len(out) == len(set(out)), "%s: an entry listed twice" % what)
    return out


def length(cell):
    expect(strip(cell) in EMS, "a length this generator does not know: %s" % cell)
    return EMS[strip(cell)]


def properties(cell, known):
    words = [] if strip(cell) == "N/A" else strip(cell).split()
    expect(set(words) <= set(known) and len(set(words)) == len(words), "properties: %s" % cell)
    return frozenset(words)


class Compact:
    """The normative tables, and the text's algorithm over them."""

    def __init__(self, text):
        special = {}
        for name, body in rows(figure(text, "operator-dictionary-compact-special-tables"), 2):
            special[strip(name)] = body
        expect(set(special) == {"Operators_2_ascii_chars", "Operators_fence", "Operators_separator"},
               "special tables: %s" % sorted(special))
        m = re.fullmatch(r"18 entries \(2-characters ASCII strings\): <code>((?:'..', )+)</code>",
                         special["Operators_2_ascii_chars"])
        expect(m, "Operators_2_ascii_chars is not 18 strings")
        self.pairs = re.findall(r"'(..)', ", m.group(1))
        expect(len(self.pairs) == 18 and self.pairs == sorted(set(self.pairs)), "Operators_2_ascii_chars is not sorted")
        self.fence = self.special(special["Operators_fence"])
        self.separator = self.special(special["Operators_separator"])

        self.values = {}
        self.encoding = {}
        for name, form, code, lspace, rspace, flags in rows(figure(text, "operator-dictionary-categories-values"), 6):
            expect(name not in self.values and name in CATEGORIES, "category %s" % name)
            self.values[name] = (length(lspace), length(rspace), properties(flags, FLAGS))
            expect((form == "N/A") == (name in ("Default", "ForceDefault")), "category %s: form %s" % (name, form))
            if code != "N/A":
                value = int(code, 16)
                expect(value < 16 and value not in self.encoding.values() and FORMS[value % 4] == form,
                       "category %s: encoding %s" % (name, code))
                self.encoding[name] = value
        expect(tuple(sorted(self.values, key=CATEGORIES.index)) == CATEGORIES, "categories: %s" % sorted(self.values))
        expect(self.values["Default"] == self.values["ForceDefault"], "Default and ForceDefault differ")

        # The category table: (code point, form) to a letter, the two-character operators in their private range.
        self.categories = {}
        self.ranges = []
        body = figure(text, "operator-dictionary-category-table")
        for cell, name in rows(body, 2):
            m = re.fullmatch(r"(\d+) entries (?:\((\d+) Unicode ranges\) )? ?in <strong>(\w+)</strong> form: "
                             r"<code>(.*)</code>", cell)
            expect(m and m.group(3) in FORMS and name in self.values, "category table: %s" % cell[:80])
            ranges = parse_ranges(m.group(4), "U+")
            entries = expand(ranges, "category %s" % name)
            expect(len(entries) == int(m.group(1)), "category %s: %d entries, stated %s" % (name, len(entries), m.group(1)))
            expect(len(ranges) == int(m.group(2) or m.group(1)), "category %s: %d ranges, stated %s"
                   % (name, len(ranges), m.group(2)))
            for c in entries:
                expect((c, m.group(3)) not in self.categories, "U+%04X %s has two categories" % (c, m.group(3)))
                self.categories[(c, m.group(3))] = name
            self.ranges += [(FORMS.index(m.group(3)), first, last, name) for first, last in ranges]
        self.stated(body, r"Total size: (\d+) entries", len(self.categories))

        # The hexadecimal table: what the algorithm searches.
        self.hexa = {}
        body = figure(text, "operator-dictionary-categories-hexa-table")
        m = re.match(r"(\d+) entries \((\d+) ranges of length at most 16\): <code>(.*?)</code>", body)
        expect(m, "the hexadecimal table does not start as expected")
        ranges = parse_ranges(m.group(3), "0x")
        entries = expand(ranges, "the hexadecimal table")
        expect(len(ranges) == int(m.group(2)) and max(b - a for a, b in ranges) < 16, "%d hexadecimal ranges" % len(ranges))
        expect(len(entries) == int(m.group(1)), "%d hexadecimal entries, stated %s" % (len(entries), m.group(1)))
        for entry in entries:
            expect(entry % 0x4000 not in self.hexa, "key 0x%04X twice" % (entry % 0x4000))
            self.hexa[entry % 0x4000] = entry // 0x1000
        self.stated(body, r"Total size: (\d+) entries", len(self.hexa))

        # The two against each other, both ways.
        seen = set()
        for (c, form), name in sorted(self.categories.items()):
            if name not in self.encoding:
                continue
            key = self.key(c, form)
            expect(key is not None and self.hexa.get(key) == self.encoding[name],
                   "U+%04X %s: category %s in one table, encoding %s in the other" % (c, form, name, self.hexa.get(key)))
            seen.add(key)
        for key in sorted(set(self.hexa) - seen):
            fail("key 0x%04X of the hexadecimal table is in no category" % key)

    def stated(self, body, pattern, count):
        m = re.search(pattern, body)
        expect(m and int(m.group(1)) == count, "a table states %s, and holds %d" % (m and m.group(0), count))

    def special(self, cell):
        m = re.fullmatch(r"(\d+) entries(?: \((\d+) Unicode ranges\))?: <code>(.*)</code>", cell)
        expect(m, "special table: %s" % cell[:80])
        out = expand(parse_ranges(m.group(3), "U+"), "a special table")
        expect(len(out) == int(m.group(1)), "a special table states %s entries, and holds %d" % (m.group(1), len(out)))
        return {self.content(c) for c in out}

    def content(self, c):
        """The text an entry of the tables stands for."""
        return self.pairs[c - PAIR_BASE] if PAIR_BASE <= c <= PAIR_LAST else chr(c)

    @staticmethod
    def key(c, form):
        if c <= 0x03FF:
            key = c
        elif 0x2000 <= c <= 0x2BFF:
            key = c - 0x1C00
        else:
            return None
        return key + 0x1000 * FORMS.index(form)

    def category(self, content, form):
        """The text's "algorithm to determine the category of an operator", step by step."""
        units = len(content.encode("utf-16-le")) // 2
        if units not in (1, 2):
            return "Default"
        if units == 1:
            c = ord(content)
            if PAIR_BASE <= c <= PAIR_LAST:
                return "Default"
        elif len(content) == 1:
            return "I" if ord(content) in ARABIC and form == "postfix" else "Default"
        elif content[1] in OVERLAYS:
            c = ord(content[0])
        elif content in self.pairs:
            c = PAIR_BASE + self.pairs.index(content)
        else:
            return "Default"
        if form == "infix" and c in FORCED:
            return "ForceDefault"
        name = self.categories.get((c, form))
        if name is not None and name not in self.encoding:
            return name
        key = self.key(c, form)
        value = self.hexa.get(key) if key is not None else None
        return next((n for n, v in self.encoding.items() if v == value), "Default")

    def resolve(self, content, form):
        """The category where the author gave no `form` attribute, `form` being what the operator's position gives."""
        for f in (form, "infix", "postfix", "prefix"):
            name = self.category(content, f)
            if name != "Default":
                return name
        return "Default"


def read_axis(text):
    body = figure(text, "inline-stretch-axis")
    m = re.match(r"<code>(.*?)</code>", body, re.S)
    items = [i.strip() for i in m.group(1).split(",") if i.strip()]
    expect(all(re.fullmatch(r"U\+[0-9A-F]{4,5}", i) for i in items), "the inline axis list holds something else")
    out = [int(i[2:], 16) for i in items]
    expect(out == sorted(set(out)), "the inline axis list is not sorted")
    m = re.search(r"Total size: (\d+) entries", body)
    expect(m and int(m.group(1)) == len(out), "the inline axis list states %s, and holds %d" % (m and m.group(0), len(out)))
    return out


def read_human(text):
    """(content, form) to (axis, lspace, rspace, flags, others), in the table's order."""
    body = figure(text, "operator-dictionary-table")
    out = {}
    for content, axis, form, lspace, rspace, flags in rows(body, 6):
        m = re.fullmatch(r"&#x([0-9A-F]+); U\+([0-9A-F]+)", content)
        if m:
            expect(m.group(1).zfill(4) == m.group(2), "two code points in one cell: %s" % content)
            key = chr(int(m.group(2), 16))
        else:
            m = re.fullmatch(r"String (..) U\+([0-9A-F]+) U\+([0-9A-F]+)", content)
            expect(m, "content: %s" % content)
            key = chr(int(m.group(2), 16)) + chr(int(m.group(3), 16))
            expect(key == m.group(1), "a string and its code points differ: %s" % content)
        form = strip(form)
        expect(axis in ("inline", "block") and form in FORMS, "axis %s, form %s" % (axis, form))
        expect((key, form) not in out, "%r %s is listed twice" % (key, form))
        words = properties(flags, FLAGS + ("fence", "separator"))
        out[(key, form)] = (axis, length(lspace), length(rspace), words & set(FLAGS), words - set(FLAGS))
    m = re.search(r"Total size: (\d+) entries", body)
    expect(m and int(m.group(1)) == len(out), "the human-readable table states %s, and holds %d" % (m and m.group(0), len(out)))
    return out


def name_of(content):
    return " ".join("U+%04X" % ord(c) for c in content)


def check_human(compact, axis, human):
    inline = {chr(c) for c in axis}
    fallback = {}
    for (content, form), (row_axis, lspace, rspace, flags, others) in human.items():
        where = "%s %s" % (name_of(content), form)
        name = compact.category(content, form)
        expect(compact.values[name] == (lspace, rspace, flags),
               "%s: the human-readable table has %s, category %s has %s"
               % (where, (lspace, rspace, sorted(flags)), name, compact.values[name]))
        expect((row_axis == "inline") == (content in inline), "%s: the stretch axis differs" % where)
        for word, table in (("fence", compact.fence), ("separator", compact.separator)):
            expect((word in others) == (content in table), "%s: %s differs" % (where, word))
        resolved = compact.resolve(content, form)
        if compact.values[resolved] != compact.values[name]:
            fallback[(content, form)] = resolved
    for c, form in sorted(compact.categories):
        expect((compact.content(c), form) in human, "U+%04X %s is not in the human-readable table" % (c, form))
    for c in ARABIC:
        expect((chr(c), "postfix") in human, "U+%04X is not in the human-readable table" % c)
    for table in (compact.fence, compact.separator):
        for content in table:
            expect(any((content, f) in human for f in FORMS), "%s is special, and in no form" % name_of(content))
    expect(fallback == KNOWN_FALLBACK, "entries that the fallback of forms changes: %s, known %s" % (fallback, KNOWN_FALLBACK))


def check_wpt(text, axis, human):
    inline = {chr(c) for c in axis}
    entries = {}
    for key, value in json.loads(text)["dictionary"].items():
        content, form = key.rsplit(" ", 1)
        entries[(content, form)] = value
    for key, value in KNOWN_WPT.items():
        expect(entries.get(key) == value, "web platform tests: %s %s is no longer %s" % (name_of(key[0]), key[1], value))
        if key in human:
            _, lspace, rspace, flags, _ = human[key]
            expect((lspace, rspace, flags) != (value["lspace"], value["rspace"], frozenset()),
                   "web platform tests: %s %s agrees now" % (name_of(key[0]), key[1]))
    for key in sorted((set(entries) ^ set(human)) - set(KNOWN_WPT)):
        fail("web platform tests: %s %s is only in %s" % (name_of(key[0]), key[1], "theirs" if key in entries else "the text"))
    for (content, form), value in entries.items():
        if (content, form) in KNOWN_WPT:
            continue
        where = "web platform tests: %s %s" % (name_of(content), form)
        expect(set(value) <= {"lspace", "rspace", "horizontal"} | set(FLAGS), "%s: %s" % (where, sorted(value)))
        _, lspace, rspace, flags, _ = human[(content, form)]
        got = (value.get("lspace"), value.get("rspace"), frozenset(f for f in FLAGS if value.get(f)))
        expect(got == (lspace, rspace, flags), "%s: %s, the text %s" % (where, got, (lspace, rspace, sorted(flags))))
        expect(bool(value.get("horizontal")) == (content in inline), "%s: the stretch axis differs" % where)


def read_combining(text):
    """(spacing, style, combining) in the table's order. Unicode's combining class is the check on the style."""
    out = []
    odd = set()
    for style, spacing, spacing_name, combining, combining_name in rows(text, 5):
        row = [int(re.fullmatch(r"U\+([0-9A-F]{4})", c).group(1), 16) for c in (spacing, combining)]
        expect(style in ("above", "below"), "combining: style %s" % style)
        for c, name in zip(row, (spacing_name, combining_name)):
            expect(unicodedata.name(chr(c)).lower() == name, "combining: U+%04X is not %s" % (c, name))
        kind = unicodedata.combining(chr(row[1]))
        expect(kind in (202, 220, 230), "combining: U+%04X has class %d" % (row[1], kind))
        if (kind == 230) != (style == "above"):
            odd.add((style, row[0], row[1]))
        out.append((row[0], style, row[1]))
    expect(odd == KNOWN_COMBINING, "combining: the style contradicts Unicode for %s, known %s" % (sorted(odd), sorted(KNOWN_COMBINING)))
    expect(len(set(out)) == len(out), "combining: a row twice")
    order = sorted(range(len(out)), key=lambda i: (out[i][0], out[i][1] == "below", i))
    return [out[i] for i in order]


LICENSE = """\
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
"""

NOTICE = """\

/*
 * Generated by tools/math/gen_operators.py, do not edit.
 *
 * The operator dictionary of MathML Core (dict_internal.h), from the tables of
 * its Editor's Draft at %(core)s,
 * fetched by tools/math/fetch.sh. This software includes material derived from
 * MathML Core, https://w3c.github.io/mathml-core/. Copyright (C) 2026 World
 * Wide Web Consortium. https://www.w3.org/copyright/software-license-2023/
 * The full notice is in THIRD_PARTY_NOTICES.md.
 */

#include "dict_internal.h"

#include <stddef.h>
#include <stdint.h>

"""


def by_twos(ranges, per_line):
    items = ["{0x%04X, 0x%04X}" % r for r in ranges]
    return "".join("  %s,\n" % ", ".join(items[i:i + per_line]) for i in range(0, len(items), per_line))


def runs(values):
    out = []
    for c in values:
        if out and out[-1][1] == c - 1:
            out[-1][1] = c
        else:
            out.append([c, c])
    return [tuple(r) for r in out]


def enum(name):
    return {"Default": "GLAY_MATH_OPERATOR_DEFAULT", "ForceDefault": "GLAY_MATH_OPERATOR_FORCE_DEFAULT"}.get(
        name, "GLAY_MATH_OPERATOR_%s" % name)


def generate_table(commits, compact, axis, combining):
    out = [LICENSE, NOTICE % {"core": commits["w3c/mathml-core"]}]
    out.append("/* By GLAY_MathOperatorCategory: {category, lspace, rspace, stretchy, symmetric, largeop, movablelimits}. */\n")
    out.append("const GLAY_MathOperatorValues glay__math_operator_values[GLAY_MATH_OPERATOR_CATEGORIES] = {\n")
    for name in CATEGORIES:
        lspace, rspace, flags = compact.values[name]
        out.append("  {%s, %d, %d, %s},\n" % (enum(name), lspace, rspace, ", ".join("true" if f in flags else "false" for f in FLAGS)))
    out.append("};\n\n")

    out.append("/* The two-character operators, sorted. The one at index i is U+0320 + i in the ranges below. */\n")
    out.append("const char glay__math_operator_pairs[GLAY_MATH_OPERATOR_PAIRS][2] = {\n")
    for i, pair in enumerate(compact.pairs):
        out.append("  {'%s', '%s'}, /* 0x%04X */\n" % (pair[0], pair[1], PAIR_BASE + i))
    out.append("};\n\n")

    ranges = compact.ranges + [(FORMS.index("infix"), c, c, "ForceDefault") for c in FORCED]
    ranges.append((FORMS.index("postfix"), ARABIC[0], ARABIC[1], "I"))
    ranges.sort()
    for a, b in zip(ranges, ranges[1:]):
        expect(a[0] != b[0] or a[2] < b[1], "overlapping ranges at U+%04X" % b[1])
    out.append("/* {first, last, form, category}, sorted by form and code point, none overlapping. */\n")
    out.append("const GLAY_MathOperatorRange glay__math_operator_ranges[] = {\n")
    for form, first, last, name in ranges:
        out.append("  {0x%04X, 0x%04X, GLAY_MATH_FORM_%s, %s},\n" % (first, last, FORMS[form].upper(), enum(name)))
    out.append("};\nconst size_t glay__math_operator_range_count =\n"
               "    sizeof(glay__math_operator_ranges) / sizeof(glay__math_operator_ranges[0]);\n\n")

    out.append("/* The characters whose intrinsic stretch axis is inline: {first, last}, sorted. */\n")
    out.append("const GLAY_MathCharRange glay__math_inline_axis[] = {\n%s};\n" % by_twos(runs(axis), 4))
    out.append("const size_t glay__math_inline_axis_count =\n"
               "    sizeof(glay__math_inline_axis) / sizeof(glay__math_inline_axis[0]);\n\n")

    out.append("/* {spacing, combining, style}, sorted by spacing character and style, then in the text's order. */\n")
    out.append("const GLAY_MathCombining glay__math_combining[] = {\n")
    for spacing, style, mark in combining:
        out.append("  {0x%04X, 0x%04X, GLAY_MATH_COMBINING_%s},\n" % (spacing, mark, style.upper()))
    out.append("};\nconst size_t glay__math_combining_count =\n"
               "    sizeof(glay__math_combining) / sizeof(glay__math_combining[0]);\n")
    return "".join(out)


def generate_entries(commits, human):
    out = ["# Generated by tools/math/gen_operators.py, do not edit.\n"
           "#\n"
           "# The human-readable operator dictionary of MathML Core at\n"
           "# %s: %d entries. The license is in\n"
           "# THIRD_PARTY_NOTICES.md. Tab-separated: the content, as code points in\n"
           "# hexadecimal (a string's joined by +, a run of characters as first-last);\n"
           "# the form; the stretch axis; lspace and rspace in eighteenths of an em; the\n"
           "# properties that are true, or -.\n" % (commits["w3c/mathml-core"], len(human))]
    singles, strings = [], []
    for (content, form), (axis, lspace, rspace, flags, _) in human.items():
        rest = "%s\t%s\t%d\t%d\t%s" % (form, axis, lspace, rspace, " ".join(f for f in FLAGS if f in flags) or "-")
        if len(content) == 1:
            singles.append((FORMS.index(form), ord(content), rest))
        else:
            strings.append((FORMS.index(form), "+".join("%04X" % ord(c) for c in content), rest))
    merged = []
    for _, c, rest in sorted(singles):
        if merged and merged[-1][2] == rest and merged[-1][1] == c - 1:
            merged[-1][1] = c
        else:
            merged.append([c, c, rest])
    out += ["%04X%s\t%s\n" % (a, "-%04X" % b if b != a else "", rest) for a, b, rest in merged]
    out += ["%s\t%s\n" % (content, rest) for _, content, rest in sorted(strings)]
    return "".join(out)


def agree(texts):
    """Read every table and hold them to each other."""
    compact = Compact(texts["operator-dictionary-compact.html"])
    axis = read_axis(texts["inline-axis-operators.html"])
    human = read_human(texts["operator-dictionary.html"])
    check_human(compact, axis, human)
    check_wpt(texts["wpt-operator-dictionary.json"], axis, human)
    return compact, axis, human, read_combining(texts["combining-operators.html"])


COMPACT = "operator-dictionary-compact.html"
HUMAN = "operator-dictionary.html"
WPT = "wpt-operator-dictionary.json"
AXIS = "inline-axis-operators.html"
COMBINING = "combining-operators.html"
# (file, what it holds once, what is put in its place, what the failure must say).
PLANTS = (
    # A key of the hexadecimal table moved to another category; one removed, its counts with it; one added.
    (COMPACT, "{0x8025}", "{0x4025}", "U+0025 infix: category C in one table"),
    (COMPACT, "{0x0BB1}, ", "", "235 hexadecimal ranges"),
    (COMPACT, "{0x0BB1}, ", "{0x0BB2}, ", "U+27B1 infix: category A in one table"),
    # An entry of the category table moved to another category, the stated counts still right.
    (COMPACT, "{U+0025}, {U+002A}", "{U+0024}, {U+002A}", "U+0024 infix: category C in one table"),
    # A category's values: a property, a space, an encoding.
    (COMPACT, "<td>stretchy symmetric </td></tr>\n<tr><td>G</td>", "<td>stretchy </td></tr>\n<tr><td>G</td>", "category F has"),
    (COMPACT, "<td>infix</td><td>0x4</td><td><code>0.2222222222222222em</code>",
     "<td>infix</td><td>0x4</td><td><code>0.16666666666666666em</code>", "category B has"),
    (COMPACT, "<td>0xC</td>", "<td>0x4</td>", "encoding 0x4"),
    # The special tables.
    (COMPACT, "{U+0331}, {U+2016}, [U+2018", "{U+0330}, {U+2016}, [U+2018", "fence differs"),
    (COMPACT, "U+002C, U+003B, U+2063, ", "U+002C, U+003A, U+2063, ", "separator differs"),
    (COMPACT, "'&&', '**'", "'&&', '*+'", "U+002A U+002A infix"),
    # The human-readable table: an entry's form, axis, space; an entry gone, its count with it.
    (HUMAN, "<td>&#x25; U+0025</td><td>block</td><td><code>postfix", "<td>&#x25; U+0025</td><td>block</td><td><code>prefix",
     "U+0025 prefix: the human-readable table has"),
    (HUMAN, "<td>&#x2190; U+2190</td><td>inline", "<td>&#x2190; U+2190</td><td>block", "U+2190 infix: the stretch axis"),
    (HUMAN, "<td>&#x2C; U+002C</td><td>block</td><td><code>infix</code></td><td><code>0<",
     "<td>&#x2C; U+002C</td><td>block</td><td><code>infix</code></td><td><code>0.2222222222222222em<", "U+002C infix"),
    (HUMAN, "<td>&#x2C; U+002C</td>", "<td>&#x23; U+0023</td>", "U+0023 infix"),
    # An entry with default values whose other form the fallback finds.
    (HUMAN, "<td>&#x3C; U+003C</td><td>block</td><td><code>infix", "<td>&#x21; U+0021</td><td>block</td><td><code>infix",
     "entries that the fallback of forms changes"),
    # The web platform tests' reading.
    (WPT, '"! postfix": {"lspace": 0', '"! postfix": {"lspace": 1', "web platform tests: U+0021 postfix"),
    (WPT, '"! postfix"', '"!! prefix"', "is only in"),
    (WPT, '"/ infix": {"lspace": 4', '"/ infix": {"lspace": 0', "is no longer"),
    # The stretch axis and the equivalences.
    (AXIS, "U+2190,", "U+2191,", "the stretch axis differs"),
    (COMBINING, "<td>below</td><td>U+002B</td>", "<td>above</td><td>U+002B</td>", "the style contradicts Unicode"),
)


def self_test(texts):
    for name, old, new, message in PLANTS:
        expect(texts[name].count(old) == 1, "self-test: %s holds %r %d times" % (name, old, texts[name].count(old)))
        try:
            agree(dict(texts, **{name: texts[name].replace(old, new)}))
        except Disagreement as e:
            expect(message in str(e), "self-test: %r for %r in %s failed with: %s" % (new, old, name, e))
        else:
            fail("self-test: %r for %r in %s went unseen" % (new, old, name))


def compare(path, text):
    try:
        have = path.read_text(encoding="utf-8")
    except OSError as e:
        fail("%s: %s: run tools/math/gen_operators.py" % (show(path), e.strerror))
    if have != text:
        diff = list(difflib.unified_diff(have.splitlines(), text.splitlines(), show(path), "generated", lineterm=""))
        changed = sum(1 for line in diff[2:] if line[:1] in "+-")
        for line in diff[:40]:
            print(line, file=sys.stderr)
        fail("%s is out of date (%d lines differ): run tools/math/gen_operators.py" % (show(path), changed))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="compare with the files instead of writing them")
    parser.add_argument("--data", type=Path, default=ROOT / "third_party" / "mathml")
    parser.add_argument("--out-dir", type=Path, default=ROOT)
    args = parser.parse_args()

    texts, commits = read_sources(args.data)
    compact, axis, human, combining = agree(texts)
    outputs = {
        TABLE: generate_table(commits, compact, axis, combining),
        ENTRIES: generate_entries(commits, human),
    }
    for path, text in outputs.items():
        if args.check:
            compare(args.out_dir / path, text)
        else:
            (args.out_dir / path).parent.mkdir(parents=True, exist_ok=True)
            (args.out_dir / path).write_bytes(text.encode("ascii"))
    if args.check:
        self_test(texts)
    print("gen_operators: ok: %d entries (%d with a category), %d characters stretch inline, "
          "%d combining equivalences%s" % (len(human), len(compact.categories) + len(ARABIC), len(axis), len(combining),
                                            ", %d planted defects seen" % len(PLANTS) if args.check else ""))


if __name__ == "__main__":
    try:
        main()
    except Disagreement as e:
        print("gen_operators: %s" % e, file=sys.stderr)
        sys.exit(1)
