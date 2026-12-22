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
"""Every refusal the sources name a later slice for, against the list of them.

Usage: check-refusals.py list | check | selftest

tools/ledger/refusals.tsv has one row for each feature a source file refuses with a slice of step 7 or of step 8 as its
owner (design.md section 9): the feature, as the refusal or the error's field names it, and the owner. The properties the
ledger refuses are not in it: their owners are in rules.tsv. `check` fails when a source names an owner for a feature the
list lacks or gives another owner, when a row is in no source, and when a source names step 7 or 8 and no slice of it. `list`
prints the rows the sources give, for the file; `selftest` plants each defect and requires check to name it.
"""

import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCES = os.path.join(HERE, "..", "..", "src")
TABLE = os.path.join(HERE, "refusals.tsv")
OWNER = r"7(?:\.[A-Z]+[0-9]+[a-z]?)?|8(?:\.[0-9]+[a-z]?)?"
STRING = r'"((?:[^"\\]|\\.)*)"'
# A feature and its owner side by side, as every refusal has them; and an owner put into a `step` by itself.
PAIR = re.compile(STRING + r'\s*,\s*"(' + OWNER + r')"')
ALONE = re.compile(r'step\s*=\s*"(' + OWNER + r')"')
ANY = re.compile(r'"(' + OWNER + r')"')


def scan(files):
    """The (feature, owner) pairs of the sources, and what is wrong with them."""
    pairs, wrong = {}, []
    for name, text in files:
        paired = 0
        for m in PAIR.finditer(text):
            paired += 1
            pairs.setdefault((m.group(1), m.group(2)), name)
        for m in ALONE.finditer(text):
            paired += 1
            pairs.setdefault(("-", m.group(1)), name)
        if paired != len(ANY.findall(text)):
            wrong.append("%s: an owner stands beside no feature" % name)
        for m in ANY.finditer(text):
            if "." not in m.group(1):
                wrong.append("%s: a refusal names step %s and no slice of it" % (name, m.group(1)))
    return pairs, wrong


def read_table(text):
    rows = set()
    for number, line in enumerate(text.splitlines(), 1):
        if line and not line.startswith("#"):
            parts = line.split("\t")
            if len(parts) != 2 or tuple(parts) in rows:
                raise SystemExit("refusals.tsv:%d: want a feature and its owner, each pair once: %r" % (number, line))
            rows.add(tuple(parts))
    return rows


def problems(files, table):
    pairs, wrong = scan(files)
    rows = read_table(table)
    wrong += ["%s: refuses `%s` for %s, which refusals.tsv does not list" % (pairs[p], p[0], p[1]) for p in sorted(set(pairs) - rows)]
    wrong += ["refusals.tsv lists `%s` for %s, which no source refuses" % p for p in sorted(rows - set(pairs))]
    return wrong


def sources():
    out = []
    for path in sorted(glob.glob(os.path.join(SOURCES, "**", "*.c"), recursive=True)):
        with open(path, encoding="utf-8") as handle:
            out.append((os.path.relpath(path, os.path.join(SOURCES, "..")), handle.read()))
    return out


def selftest():
    good = [("a.c", 'refuse(c, "display: table", "7.T1", e); out->step = "8.7";')]
    table = "# a comment\ndisplay: table\t7.T1\n-\t8.7\n"
    cases = [
        ("the control", good, table, None),
        ("a feature not listed", good, "-\t8.7\n", "does not list"),
        ("another owner", good, table.replace("7.T1", "7.T2"), "does not list"),
        ("a row no source has", good, table + "float\t7.F2\n", "no source refuses"),
        ("step 7 with no slice", [("a.c", 'refuse(c, "float", "7", e);')], "float\t7\n", "no slice of it"),
        ("step 8 with no slice", [("a.c", 'out->step = "8";')], "-\t8\n", "no slice of it"),
        ("an owner beside no feature", [("a.c", 'refuse(c, name, "7.T1", e);')], "", "beside no feature"),
    ]
    bad = 0
    for name, files, text, want in cases:
        got = problems(files, text)
        if (want is None) != (not got) or (want and not any(want in g for g in got)):
            print("check-refusals: the self-test failed on %s: %s" % (name, got), file=sys.stderr)
            bad = 1
    return bad


def main(argv):
    command = argv[1] if len(argv) == 2 else ""
    if command == "list":
        for feature, owner in sorted(scan(sources())[0]):
            print("%s\t%s" % (feature, owner))
        return 0
    if command == "selftest":
        return selftest()
    if command == "check":
        with open(TABLE, encoding="utf-8") as handle:
            wrong = problems(sources(), handle.read())
        for line in wrong:
            print("check-refusals: %s" % line, file=sys.stderr)
        return 1 if wrong else 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
