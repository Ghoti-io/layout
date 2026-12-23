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
"""Layout's corpus at a device pixel ratio of 1.5 (design.md §11).

  ratio.py check ANSWERS    a self-test, then ANSWERS (answers.c with --ratio 1.5) against both browsers' recordings at 1.5
  ratio.py selftest         the self-test only

The recordings are tools/corpus/recorded/<engine>-1.5.jsonl (record.py --ratio 1.5). Everything here is in CSS px.

At a ratio of 1 every value is held to the 1/64 px. Here that is not asked for: a browser rounds on the way to device px
in places that show nothing at 1 (Chromium takes many widths of text up by 1/64 device px), and a value 1/64 off is drawn on
the same pixel. What this check is for is a length that missed the ratio or was rounded in the wrong unit, which is wrong
by a third of a px or more. So two values are the same when they are within GRAIN of each other. The scroll and client sizes
are whole CSS px in the CSSOM View, and layout's are rounded to that first.

Which browser a value follows was decided at 1 and is not decided again:
- where rulings.tsv names a browser, that one's value is the one asked for;
- where it gives a length, neither browser has layout's value at 1, and there is none to ask for here: not compared;
- where it has no row, either browser's: where they are the same that is both, and where they part only at this
  ratio the case is counted by the browser layout is with;
- a row of ratio-rulings.tsv (case, id, field, a shell pattern in either of these two, and the reason) says why a value is
  neither, or not the one named. A row that excuses nothing is an error.
"""

import fnmatch
import os
import sys
from fractions import Fraction

import corpus

RATIO = 1.5
GRAIN = Fraction(1, 16)
UNIT = int(64 * RATIO)
ROWS = "ratio-rulings.tsv"


def near(a, unit_a, b, unit_b):
    """Whether two values are the same: lengths, lists of ids, texts, or lists of rectangles."""
    if isinstance(a, corpus.Rects):
        return isinstance(b, corpus.Rects) and len(a) == len(b) and all(
            x[0] == y[0] and all(near(v, unit_a, w, unit_b) for v, w in zip(x[1:], y[1:])) for x, y in zip(a, b))
    if isinstance(a, (tuple, str)):
        return a == b
    return abs(Fraction(a, unit_a) - Fraction(b, unit_b)) <= GRAIN


def ours(ident, field, value):
    """Layout's value as the CSSOM View gives it: the initial containing block's is the root element's client size."""
    if field in corpus.SCROLL_FIELDS or ident.endswith(corpus.ICB):
        return ((2 * value + UNIT) // (2 * UNIT)) * UNIT
    return value


def read_rows(path):
    rows = []
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if line and not line.startswith("#"):
                parts = line.split("\t")
                if len(parts) != 4 or not all(p.strip() for p in parts):
                    raise corpus.CorpusError("%s:%d: a row is case, id, field, reason" % (ROWS, number))
                rows.append(parts)
    return rows


def score(recorded, answers, rulings, rows):
    """{compared, both, chromium, firefox, uncompared, refused, wrong: [text], excused: {row: count}}"""
    out = {"compared": 0, "both": 0, "chromium": {}, "firefox": {}, "uncompared": 0, "refused": [], "wrong": [], "excused": {}}
    units = {e: corpus.unit_of(e, RATIO) for e in corpus.ENGINES}
    for name in sorted(recorded["chromium"]):
        got = answers.get(name)
        if got is None:
            out["wrong"].append("%s: not answered" % name)
            continue
        if "refused" in got:
            out["refused"].append(name)
            continue
        shape = [e for e in corpus.ENGINES for k in ("ids", "scrollers") if got[e][k] != recorded[e][name][k]]
        shape += [e for e in corpus.ENGINES if set(got[e]["values"]) != set(recorded[e][name]["values"])]
        if shape:
            out["wrong"].append("%s: measured other elements or values than %s" % (name, shape[0]))
            continue
        for key in recorded["chromium"][name]["values"]:
            verdict = rulings.get((name,) + key, (None,))[0]
            if verdict is not None and verdict not in corpus.ENGINES:
                out["uncompared"] += 1
                continue
            out["compared"] += 1
            same = {e: near(ours(key[0], key[1], got[e]["values"][key]), UNIT, recorded[e][name]["values"][key], units[e])
                    for e in corpus.ENGINES}
            if same[verdict] if verdict else any(same.values()):
                if all(same.values()):
                    out["both"] += 1
                else:
                    side = out["chromium" if same["chromium"] else "firefox"]
                    side[name] = side.get(name, 0) + 1
                continue
            row = next((tuple(r) for r in rows if r[0] == name and fnmatch.fnmatchcase(key[0], r[1]) and
                        fnmatch.fnmatchcase(key[1], r[2])), None)
            if row:
                out["excused"][row] = out["excused"].get(row, 0) + 1
                continue
            out["wrong"].append("%s %s %s: %s, for %s in Chromium and %s in Firefox%s" % (
                name, key[0], key[1], corpus.shown(got["chromium"]["values"][key], UNIT),
                corpus.shown(recorded["chromium"][name]["values"][key], units["chromium"]),
                corpus.shown(recorded["firefox"][name]["values"][key], units["firefox"]),
                ", ruled %s" % verdict if verdict else ""))
    for r in rows:
        if tuple(r) not in out["excused"]:
            out["wrong"].append("%s: the row %s %s %s excuses nothing" % (ROWS, r[0], r[1], r[2]))
    return out


def selftest():
    """Plants each kind of mistake in one case of one value, and the values that are right; returns what was not told apart."""
    def record(value, field="width"):
        return {"ids": ["a"], "scrollers": [], "values": {("a", field): value}}

    def judge(layout, chromium, firefox, verdict=None, rows=(), field="width"):
        done = score({"chromium": {"one": record(chromium, field)}, "firefox": {"one": record(firefox, field)}},
                     {"one": {e: record(layout, field) for e in corpus.ENGINES}},
                     {("one", "a", field): (verdict, "why")} if verdict else {}, [list(r) for r in rows])
        return not done["wrong"]

    row = ("one", "a", "*", "why")
    trials = [  # what, right?, layout in 1/96, Chromium in 1/96, Firefox in 1/60, ...
        ("the same length", True, judge(960, 960, 600)),
        ("a unit more", True, judge(961, 960, 600)),
        ("a length that missed the ratio", False, judge(640, 960, 600)),
        ("a border not on device px", False, judge(96, 64, 40)),
        ("with one of two that part", True, judge(960, 960, 640)),
        ("with neither of two that part", False, judge(992, 960, 640)),
        ("the browser ruled", True, judge(960, 960, 640, "chromium")),
        ("the browser not ruled", False, judge(960, 960, 640, "firefox")),
        ("a length ruled", True, judge(500, 960, 640, "500")),
        ("a row's exception", True, judge(500, 960, 600, None, (row,))),
        ("a row that excuses nothing", False, judge(960, 960, 600, None, (row,))),
        ("a scroll size, rounded", True, judge(64, 96, 60, None, (), "clientLeft")),
        ("a scroll size, a px off", False, judge(192, 96, 60, None, (), "clientLeft")),
        ("a box, not rounded as a scroll size is", False, judge(64, 96, 60, None, (), "x")),
    ]
    return ["%s was %s" % (what, "refused" if want else "accepted") for what, want, got in trials if got != want], len(trials)


def main(argv):
    if len(argv) not in (2, 3) or argv[1:2] != (["selftest"] if len(argv) == 2 else ["check"]):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    failed, trials = selftest()
    if failed:
        print("ratio self-test: FAILED: %s" % "; ".join(failed), file=sys.stderr)
        return 1
    print("ratio self-test: %d trials told apart" % trials)
    if argv[1] == "selftest":
        return 0
    try:
        root = corpus.HERE
        pins = corpus.read_pins(os.path.join(root, "PINS"))
        cases = corpus.read_cases(os.path.join(root, "cases"))
        driver, images = (corpus.sha256(os.path.join(root, f)) for f in ("geometry_driver.mjs", "images.py"))
        recorded, bars = {}, {}
        for engine in corpus.ENGINES:
            recorded[engine], bars[engine] = corpus.read_recording(corpus.recorded(root, engine, RATIO), engine, pins, driver,
                                                                   images, RATIO)
            if {n: r["sha256"] for n, r in recorded[engine].items()} != cases:
                raise corpus.CorpusError("%s's recording at %g is not of these cases (record.py --ratio %g)" % (engine, RATIO, RATIO))
        used, answers = corpus.read_answers(argv[2], RATIO)
        if used != bars:
            raise corpus.CorpusError("the answers were laid out with other scrollbars than the recordings'")
        done = score(recorded, answers, corpus.read_rulings(os.path.join(root, "rulings.tsv")), read_rows(os.path.join(root, ROWS)))
    except corpus.CorpusError as error:
        print("ratio: %s" % error, file=sys.stderr)
        return 1
    print("ratio: at %g, %d cases, %d refused; %d values compared: %d with both browsers, %d with Chromium alone (%d cases), "
          "%d with Firefox alone (%d cases), %d excused by %d rows; %d of a length ruled at 1, not compared"
          % (RATIO, len(cases), len(done["refused"]), done["compared"], done["both"], sum(done["chromium"].values()),
             len(done["chromium"]), sum(done["firefox"].values()), len(done["firefox"]), sum(done["excused"].values()),
             len(done["excused"]), done["uncompared"]))
    for text in done["wrong"]:
        print("  wrong: %s" % text)
    if done["wrong"]:
        print("ratio: FAILED: %d wrong" % len(done["wrong"]), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
