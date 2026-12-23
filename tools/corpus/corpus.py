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
"""Layout's corpus: its cases, the browsers' recordings of them, the rulings, and the score (design.md §11).

Usage:
  corpus.py check [--answers FILE]   validate the corpus, run the self-test, and score layout's answers if given;
                                     fails if any answer is wrong (a refused case is counted, not failed)
  corpus.py score ANSWERS            score layout's answers only
  corpus.py selftest                 the self-test only
  corpus.py scrollbars               each engine's scrollbar thicknesses, from its recording, as answers takes them
  corpus.py answer [--ratio=R] PROGRAM FONTS FONTS_DIR IMAGES_DIR OUT [NAME...]
                                     lay the cases out with PROGRAM (answers), several at once, into OUT; fails unless
                                     every case is answered exactly once. NAMEs (shell patterns over case names) limit
                                     the run to those cases
  corpus.py partial ANSWERS          score only the cases ANSWERS holds, saying so; never the check

A case is tools/corpus/cases/<name>.html. Every element with an `id` is measured: its border box, as x, y, width
and height; and each of them that is a scroll container, its scrolling area and scrollport as CSSOM View reports them
(scrollWidth, scrollHeight, clientWidth, clientHeight, clientLeft, clientTop). A case declares other states in `<meta>`
elements (geometry_driver.mjs's header): elements in the top layer (`top-layer`), scroll positions (`scroll`, measured as
scrollLeft and scrollTop, of an element or of `(viewport)`), points to hit (`hit`, measured as the element `(hit X Y)`'s
`hits`, the ids `elementsFromPoint()` answers, topmost first) and a `restyle`, after which everything is measured again,
each element's values then those of `then:ID`; and `resolved` values of an element or pseudo-element, compared as the
text getComputedStyle() gives; and the first and last baselines of an element (`baseline`), as firstBaseline and
lastBaseline, from its border box's block-start edge; and every client rectangle of an element (`fragments`), and its
rectangles on the pages the case is printed on (`page`), with each page's box as the element `(pages)` and what the pages
fill in a color the case names as `(mark NAME)` (`page-mark`). Those two fields, `rects` and `pages`, are lists compared
whole: as many rectangles, each length the same, and on the same page. A ruling gives one as `{X Y W H; ...}` in
1/64 px, for `pages` with the page's number first: `{1: X Y W H; ...}`. So are the initial containing block,
as the element `(icb)` (width and height), and the viewport's scrolling area, as the element `(viewport)`
(scrollWidth and scrollHeight). tools/corpus/recorded/<engine>.jsonl holds each browser's recording (record.py makes
them), in the browser's own unit as integers: 1/64 px for Chromium, 1/60 px for Firefox. They are never converted.
Two values agree when they are the same length, `c * 60 == f * 64`.

Each browser draws its own scrollbars, and each recording's header says how thick (`scrollbar`: auto and thin, in
CSS px). Layout answers each case once in each browser's environment, with that browser's thicknesses, and its value
L for an engine is that engine's value v when `L * unit == v * 64` (a list of ids is the list itself; a ruling gives one
as `[ID ID]`). A value is right when:
- the engines agree, and layout gives it in both environments;
- a ruling decides it (rulings.tsv: which browser the pinned specification text supports, or the length it gives,
  with the reason), and layout gives the ruled engine's value in that engine's environment, or the ruled length in both
  (or, for a ruling of two lengths `C,F`, C in Chromium's environment and F in Firefox's, where the length depends on
  the environment, a scrollbar's thickness say).
  Where the engines agree a ruling is refused, unless its reason begins `follows ID FIELD: ` naming a ruled
  disagreement of the same case it is a consequence of (the ruled html height that makes the viewport scroll, say):
  then the browsers agree on a geometry neither of them has, and the ruling is a length; or unless its reason begins
  `against both: `, where the pinned text gives a geometry both browsers lay out otherwise (a property neither
  implements, or a rule both read alike against the text): then the ruling is a length other than the agreed one;
- the engines differ, no ruling decides it, and layout gives each engine's value in that engine's environment: the
  difference is the environments' (a scrollbar's thickness), which layout reproduces.
Where the engines differ and no ruling decides, an answer that gives one engine's value (in one environment or in
both) is undetermined: no environment explains the difference, so the engines disagree on a rule; an answer that gives
neither is wrong. A case
with an undetermined value stays in the denominator and out of the numerator: the numerator is determined-correct
cases, never browser-identical ones, and a refused or unanswered case counts against it like a wrong one.

The check refuses, each with its own message: a case without its `spec` and `assert` metadata or not using the
pinned Ahem; a recording whose header does not match PINS or was made by another version of the driver or of the images
(images.py); a case one engine has not recorded, or recorded from
another version of the case's file; a header without the browser's scrollbar thicknesses; the two engines measuring
different elements or scroll containers, or in a different viewport; a value that is not an integer, or a residual
above the driver's bound; a ruling that names no disagreement, an unknown case, element or field, or gives no reason;
answers laid out with scrollbars other than the recordings'. Then the self-test plants each of those defects, and each scoring
mistake, in a small corpus of its own, and the check fails unless each is caught, by its own message.
"""

import concurrent.futures
import fnmatch
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FIELDS = ("x", "y", "width", "height")
SCROLL_POSITION_FIELDS = ("scrollLeft", "scrollTop")
HITS = "hits"
SCROLL_FIELDS = ("scrollWidth", "scrollHeight", "clientWidth", "clientHeight", "clientLeft", "clientTop")
ICB, VIEWPORT, PAGES = "(icb)", "(viewport)", "(pages)"
MARK = re.compile(r"^\(mark [a-z0-9-]+\)$")
BASELINE_FIELDS = ("firstBaseline", "lastBaseline")
RECTS, PRINTED = "rects", "pages"
MEASURE_FIELDS = ("icb", "page", "boxes", "scrollers", "scrolls", "hits", "resolved", "baselines", "fragments", "pages")
RECORD_FIELDS = ("case", "sha256", "viewport") + MEASURE_FIELDS + ("then", "residual")
ENGINES = {"chromium": (64, 0.0), "firefox": (60, 0.125)}  # unit, largest residual the driver accepts
LAYOUT_UNIT = 64
RATIOS = (1.0, 1.5)  # the device pixel ratios the corpus is recorded at; at another than 1 it is scored by ratio.py
NAME = re.compile(r"^[a-z0-9][a-z0-9-]*$")
FOLLOWS = re.compile(r"^follows (\S+) (\S+): ")
AGAINST = re.compile(r"^against both: ")
LENGTHS = re.compile(r"^(-?[0-9]+)(?:,(-?[0-9]+))?$")
IDS = re.compile(r"^\[([^\[\]]*)\]$")
RECT_LIST = re.compile(r"^\{([^{}]*)\}$")
RECT = re.compile(r"^(?:([0-9]+): )?(-?[0-9]+) (-?[0-9]+) ([0-9]+) ([0-9]+)$")
THEN = "then:"
# The field of a resolved value is its property behind this, apart from the fields of a box.
RESOLVED = "css:"


class Rects(tuple):
    """The rectangles of one element: (page, x, y, width, height) each, the page None for a client rectangle."""

    def scaled(self, unit):
        return tuple((r[0],) + tuple(v * unit for v in r[1:]) for r in self)

    def shown(self):
        return "{%s}" % "; ".join(("" if r[0] is None else "%d: " % r[0]) + "%d %d %d %d" % r[1:] for r in self)


def same(cv, fv):
    """Whether Chromium's value (1/64 px) and Firefox's (1/60 px) are the same length; for lists of ids, the same list;
    for lists of rectangles, as many, each on the same page and of the same lengths."""
    if isinstance(cv, Rects):
        return cv.scaled(60) == fv.scaled(64)
    return cv == fv if isinstance(cv, (tuple, str)) else cv * 60 == fv * 64


def is_firefox(value, fv):
    """Whether layout's value (1/64 px, or a list of ids) is Firefox's."""
    if isinstance(fv, Rects):
        return value.scaled(60) == fv.scaled(64)
    return value == fv if isinstance(fv, (tuple, str)) else value * 60 == fv * 64


def shown(value, unit):
    if isinstance(value, str):
        return repr(value)
    if isinstance(value, Rects):
        return "%s/%d" % (value.shown(), unit)
    return "[%s]" % " ".join(value) if isinstance(value, tuple) else "%d/%d" % (value, unit)


def verdict_lengths(verdict):
    """A length verdict's value in each environment, (Chromium's, Firefox's), in 1/64 px, or a list of ids in both; None
    for an engine. A resolved value's is `=` and its text, the same in both."""
    if verdict.startswith("="):
        return verdict[1:], verdict[1:]
    if RECT_LIST.match(verdict):
        value = read_rects(verdict)
        return None if value is None else (value, value)
    ids = IDS.match(verdict)
    if ids:
        value = tuple(ids.group(1).split())
        return value, value
    m = LENGTHS.match(verdict)
    if not m:
        return None
    return int(m.group(1)), int(m.group(2) if m.group(2) is not None else m.group(1))


def read_rects(verdict):
    """The rectangles a ruling gives, or None when it is not written as one, `{X Y W H; ...}` or `{PAGE: X Y W H; ...}`."""
    m = RECT_LIST.match(verdict)
    rows = [RECT.match(r.strip()) for r in m.group(1).split(";")] if m and m.group(1).strip() else []
    if not m or None in rows or len({r.group(1) is None for r in rows}) > 1:
        return None
    return Rects(tuple(None if v is None else int(v) for v in r.groups()) for r in rows)


class CorpusError(Exception):
    """One refusal; the message says what and where."""


def sha256(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def read_pins(path):
    pins = {"font": {}, "family": {}}
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if parts[0] == "image" and len(parts) == 3:
                pins["image"] = parts[1]
                pins["image_id"] = parts[2]
            elif parts[0] in ENGINES and len(parts) == 2:
                pins[parts[0]] = parts[1]
            elif parts[0] == "fontconfig" and len(parts) == 2:
                pins["fontconfig"] = parts[1]
            elif parts[0] == "font" and len(parts) in (3, 4):
                pins["font"][parts[1]] = parts[2]
                if len(parts) == 4:
                    pins["family"][parts[1]] = parts[3]
            else:
                raise CorpusError("%s:%d: not a pin line: %r" % (path, number, line))
    for key in ("image", "image_id", "chromium", "firefox", "fontconfig"):
        if key not in pins:
            raise CorpusError("%s: no %s pin" % (path, key))
    if not pins["font"]:
        raise CorpusError("%s: no font pin" % path)
    return pins


META = re.compile(r'<meta name="([a-z-]+)" content="([^"]*)">')
TAG = re.compile(r"<meta\b[^>]*>")
CHARSET = re.compile(r"<meta charset=\"?[A-Za-z0-9_-]+\"?>")
DECLARATIONS = {"top-layer": re.compile(r"^(modal|popover) \S+$"), "scroll": re.compile(r"^(\S+) -?[0-9]+ -?[0-9]+$"),
                "hit": re.compile(r"^([0-9]+) ([0-9]+)$"), "restyle": re.compile(r"^\S+( .*)?$"), "embedded-root": re.compile(r"^\S+$"),
                "resolved": re.compile(r"^[^ :]+(::[a-z-]+)?( -?[a-z][a-z-]*)+$"),
                "baseline": re.compile(r"^\S+$"), "fragments": re.compile(r"^[^ ]+( [^ ]+)*$"),
                "page": re.compile(r"^([^ ]+( [^ ]+)*)?$"), "page-mark": re.compile(r"^[a-z0-9-]+( [0-9]{1,3}){3}$")}


def read_declarations(where, text):
    """{name: [content, ...]} for a case's <meta> elements, each a declaration the corpus knows."""
    out = {}
    for tag in TAG.findall(text):
        if CHARSET.fullmatch(tag):
            continue
        m = META.fullmatch(tag)
        name = m.group(1) if m else None
        if not m or not (name in ("spec", "assert") or (name in DECLARATIONS and DECLARATIONS[name].match(m.group(2)))):
            raise CorpusError("%s: %s is not a declaration (`<meta name=\"...\" content=\"...\">` with a name and a content"
                              " geometry_driver.mjs and answers.c read)" % (where, tag))
        out.setdefault(name, []).append(m.group(2))
    return out


def read_cases(directory, declarations=None):
    """name -> SHA-256 of the case's file, for every case, after checking its metadata. `declarations`, when given, is
    filled with each case's (read_declarations())."""
    cases = {}
    for entry in sorted(os.listdir(directory)):
        if not entry.endswith(".html"):
            raise CorpusError("cases/%s: not a case (only <name>.html is)" % entry)
        name = entry[:-5]
        if not NAME.match(name):
            raise CorpusError("cases/%s: the name is not lowercase letters, digits and hyphens" % entry)
        path = os.path.join(directory, entry)
        with open(path, encoding="utf-8") as handle:
            text = handle.read()
        meta = read_declarations("cases/%s" % entry, text)
        if declarations is not None:
            declarations[name] = meta
        for key in ("spec", "assert"):
            if not any(meta.get(key, [])):
                raise CorpusError("cases/%s: no <meta name=\"%s\">: every case names the section it is written from"
                                  " and what it asserts" % (entry, key))
        if '<link rel="stylesheet" href="/fonts/ahem.css">' not in text:
            raise CorpusError("cases/%s: does not link /fonts/ahem.css: every case is laid out in the pinned Ahem" % entry)
        cases[name] = sha256(path)
    if not cases:
        raise CorpusError("cases/: no case")
    return cases


def _box(where, row, unit_bound=None):
    if not (isinstance(row, list) and len(row) == 5 and isinstance(row[0], str) and row[0]):
        raise CorpusError("%s: a box is [id, x, y, width, height]: %r" % (where, row))
    for i, value in enumerate(row[1:]):
        if type(value) is not int:
            raise CorpusError("%s: %s %s of %s is not an integer" % (where, FIELDS[i], json.dumps(value), row[0]))
        if i >= 2 and value < 0:
            raise CorpusError("%s: %s of %s is negative" % (where, FIELDS[i], row[0]))
    return row


def _boxes(where, rows):
    if not isinstance(rows, list) or not rows:
        raise CorpusError("%s: no boxes" % where)
    seen = set()
    out = []
    for row in rows:
        _box(where, row)
        if row[0] in seen:
            raise CorpusError("%s: the id %s is measured twice" % (where, row[0]))
        seen.add(row[0])
        out.append(row)
    return out


def _pair(where, what, value):
    if not (isinstance(value, list) and len(value) == 2 and all(type(v) is int and v > 0 for v in value)):
        raise CorpusError("%s: %s is not two positive integers" % (where, what))
    return value


def _scrollers(where, rows, ids):
    """[id, scrollWidth, scrollHeight, clientWidth, clientHeight, clientLeft, clientTop] for each scroll container."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the scroll containers are not a list" % where)
    seen = set()
    for row in rows:
        if not (isinstance(row, list) and len(row) == 7 and row[0] in ids):
            raise CorpusError("%s: a scroll container is [id, %s] of a measured element: %r"
                              % (where, ", ".join(SCROLL_FIELDS), row))
        if row[0] in seen:
            raise CorpusError("%s: the scroll container %s is measured twice" % (where, row[0]))
        seen.add(row[0])
        for i, value in enumerate(row[1:]):
            if type(value) is not int or value < 0:
                raise CorpusError("%s: %s %s of %s is not an integer at least 0" % (where, SCROLL_FIELDS[i], json.dumps(value), row[0]))
    return rows


def _scrolls(where, rows, scrollers):
    """[id, scrollLeft, scrollTop] for each declared scroll position."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the scroll positions are not a list" % where)
    seen = set()
    for row in rows:
        if not (isinstance(row, list) and len(row) == 3 and (row[0] == VIEWPORT or row[0] in scrollers)
                and row[0] not in seen and all(type(v) is int for v in row[1:])):
            raise CorpusError("%s: a scroll position is [id, scrollLeft, scrollTop] of a measured scroll container or of %s,"
                              " once: %r" % (where, VIEWPORT, row))
        seen.add(row[0])
    return rows


def _hits(where, rows, ids):
    """[x, y, [id, ...]] for each declared hit point."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the hit points are not a list" % where)
    for row in rows:
        if not (isinstance(row, list) and len(row) == 3 and type(row[0]) is int and type(row[1]) is int
                and isinstance(row[2], list) and all(i in ids for i in row[2])):
            raise CorpusError("%s: a hit answer is [x, y, [ids of measured elements]]: %r" % (where, row))
    return rows


def _resolved(where, rows):
    """[target, property, value] for each declared resolved value, a target an id with any pseudo-element behind it."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the resolved values are not a list" % where)
    seen = set()
    for row in rows:
        if not (isinstance(row, list) and len(row) == 3 and all(isinstance(v, str) for v in row) and row[0] and row[1]
                and (row[0], row[1]) not in seen):
            raise CorpusError("%s: a resolved value is [target, property, value], once: %r" % (where, row))
        seen.add((row[0], row[1]))
    return rows


def _baselines(where, rows, ids):
    """[id, first, last] for each declared baseline, offsets that may be negative."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the baselines are not a list" % where)
    seen = set()
    for row in rows:
        if not (isinstance(row, list) and len(row) == 3 and row[0] in ids and row[0] not in seen
                and all(type(v) is int for v in row[1:])):
            raise CorpusError("%s: a baseline answer is [id, first, last] of a measured element, once: %r" % (where, row))
        seen.add(row[0])
    return rows


def _rects(where, what, rows, ids, paged):
    """[id, [[x, y, width, height], ...]] for each declared element, once; `paged`, each rectangle with its page first, a page
    from 1 on, the rows then beginning with `(pages)`, one rectangle a page."""
    if not isinstance(rows, list):
        raise CorpusError("%s: the %s are not a list" % (where, what))
    out = {}
    for row in rows:
        if not (isinstance(row, list) and len(row) == 2 and isinstance(row[1], list) and row[0] not in out and
                (row[0] in ids or paged and (row[0] == PAGES or MARK.match(str(row[0]))))):
            raise CorpusError("%s: the %s are [id, [rectangle, ...]] of a measured element, once: %r" % (where, what, row))
        for rect in row[1]:
            lengths = rect[1:] if paged and isinstance(rect, list) else rect
            if not (isinstance(lengths, list) and len(lengths) == 4 and all(type(v) is int for v in rect)
                    and lengths[2] >= 0 and lengths[3] >= 0 and (not paged or rect[0] >= 1)):
                raise CorpusError("%s: the %s of %s: %r is not a rectangle in integers" % (where, what, row[0], rect))
        out[row[0]] = Rects(tuple(r) if paged else (None,) + tuple(r) for r in row[1])
    if paged and out:
        sizes = out.get(PAGES, ())
        if [r[0] for r in sizes] != list(range(1, len(sizes) + 1)) or not sizes:
            raise CorpusError("%s: the pages are not numbered from 1 on" % where)
        if any(r[0] > len(sizes) for rects in out.values() for r in rects):
            raise CorpusError("%s: a rectangle on a page there is not" % where)
    return out


def _one(where, record, prefix, values):
    """Adds one measurement's values to `values`, each element's id behind `prefix`; returns (ids, scroll containers)."""
    boxes = _boxes(where, record["boxes"])
    ids = [b[0] for b in boxes]
    scrollers = _scrollers(where, record["scrollers"], set(ids))
    containers = [r[0] for r in scrollers]
    values[(prefix + ICB, "width")], values[(prefix + ICB, "height")] = _pair(where, "the initial containing block",
                                                                             record["icb"])
    page = _pair(where, "the viewport's scrolling area", record["page"])
    values[(prefix + VIEWPORT, "scrollWidth")], values[(prefix + VIEWPORT, "scrollHeight")] = page
    for box in boxes:
        for i, field in enumerate(FIELDS):
            values[(prefix + box[0], field)] = box[i + 1]
    for row in scrollers:
        for i, field in enumerate(SCROLL_FIELDS):
            values[(prefix + row[0], field)] = row[i + 1]
    for row in _scrolls(where, record["scrolls"], set(containers)):
        for i, field in enumerate(SCROLL_POSITION_FIELDS):
            values[(prefix + row[0], field)] = row[i + 1]
    for x, y, hit in _hits(where, record["hits"], set(ids)):
        values[("%s(hit %d %d)" % (prefix, x, y), HITS)] = tuple(hit)
    for target, prop, value in _resolved(where, record["resolved"]):
        values[(prefix + target, RESOLVED + prop)] = value
    for row in _baselines(where, record["baselines"], set(ids)):
        for i, field in enumerate(BASELINE_FIELDS):
            values[(prefix + row[0], field)] = row[i + 1]
    for ident, rects in _rects(where, "fragments", record["fragments"], set(ids), False).items():
        values[(prefix + ident, RECTS)] = rects
    for ident, rects in _rects(where, "printed rectangles", record["pages"], set(ids), True).items():
        values[(prefix + ident, PRINTED)] = rects
    return ids, containers


def _measured(where, record):
    """The values of one measurement (a recording's or an answer's), {(id, field): value}, the elements' ids and the
    scroll containers'; a second measurement's (`then`) behind `then:`."""
    values = {}
    ids, scrollers = _one(where, record, "", values)
    if record["then"] is not None:
        if not (isinstance(record["then"], dict) and set(record["then"]) == set(MEASURE_FIELDS)):
            raise CorpusError("%s: then is {%s}" % (where, ", ".join(MEASURE_FIELDS)))
        again, containers = _one("%s: then" % where, record["then"], THEN, values)
        ids = ids + [THEN + i for i in again]
        scrollers = scrollers + [THEN + i for i in containers]
    return {"viewport": _pair(where, "the viewport", record["viewport"]), "ids": ids, "scrollers": scrollers,
            "values": values}


def _declared(name, engine, declarations, measured):
    """Refuses a recording that does not answer what the case declares."""
    where = "%s: %s's recording" % (name, engine)
    values = measured["values"]
    again = any(i.startswith(THEN) for i in measured["ids"])
    if again != bool(declarations.get("restyle")):
        raise CorpusError("%s has a second measurement only when the case declares a restyle" % where)
    for prefix in ("", THEN) if again else ("",):
        scrolled = sorted(i for i, field in values if field == "scrollLeft" and i.startswith(THEN) == (prefix == THEN))
        want = sorted(prefix + c.split(" ", 1)[0] for c in declarations.get("scroll", []))
        if scrolled != want:
            raise CorpusError("%s: the scroll positions of %s, where the case declares the scrolls %s" % (where, scrolled, want))
        hit = sorted(i for i, field in values if field == HITS and i.startswith(THEN) == (prefix == THEN))
        want = sorted("%s(hit %s)" % (prefix, c) for c in declarations.get("hit", []))
        if hit != want:
            raise CorpusError("%s: the hit answers of %s, where the case declares %s" % (where, hit, want))
        read = sorted((i, field) for i, field in values if field.startswith(RESOLVED) and i.startswith(THEN) == (prefix == THEN))
        want = sorted((prefix + c.split()[0], RESOLVED + p) for c in declarations.get("resolved", []) for p in c.split()[1:])
        if read != want:
            raise CorpusError("%s: the resolved values of %s, where the case declares %s" % (where, read, want))
        based = sorted(i for i, field in values if field == BASELINE_FIELDS[0] and i.startswith(THEN) == (prefix == THEN))
        want = sorted(prefix + c for c in declarations.get("baseline", []))
        if based != want:
            raise CorpusError("%s: the baselines of %s, where the case declares %s" % (where, based, want))
        wants = {RECTS: [i for c in declarations.get("fragments", []) for i in c.split()],
                 PRINTED: [i for c in declarations.get("page", []) for i in [PAGES] + c.split()] +
                          ["(mark %s)" % c.split()[0] for c in declarations.get("page-mark", [])]}
        for name, want in wants.items():
            got = sorted(i for i, field in values if field == name and i.startswith(THEN) == (prefix == THEN))
            want = sorted({prefix + i for i in want})
            if got != want:
                raise CorpusError("%s: the %s of %s, where the case declares %s" % (where, name, got, want))


def unit_of(engine, ratio):
    """An engine's unit at a device pixel ratio, as parts of a CSS px: Chromium lays out in 1/64 device px, Firefox in 1/60 CSS px."""
    return int(ENGINES[engine][0] * ratio) if engine == "chromium" else ENGINES[engine][0]


def recorded(root, engine, ratio=1):
    """The path of a recording."""
    return os.path.join(root, "recorded", "%s%s.jsonl" % (engine, "" if ratio == 1 else "-%g" % ratio))


def check_scrollbar(where, value):
    """A browser's scrollbar thicknesses: [auto, thin], whole CSS px, 0 < thin <= auto."""
    if not (isinstance(value, list) and len(value) == 2 and all(type(v) is int for v in value) and 0 < value[1] <= value[0]):
        raise CorpusError("%s: the scrollbar thicknesses %s are not [auto, thin] in whole px with 0 < thin <= auto"
                          % (where, json.dumps(value)))
    return value


def read_recording(path, engine, pins, driver, images, ratio=1):
    """(name -> {sha256, viewport, ids, scrollers, values}, [auto, thin] scrollbar px) for one engine, after checking its
    header against the pins, the driver and the images' script."""
    unit, bound = unit_of(engine, ratio), ENGINES[engine][1] if ratio == 1 else 0.125
    with open(path, encoding="utf-8") as handle:
        lines = [line.rstrip("\n") for line in handle if line.strip()]
    if not lines or not lines[0].startswith("#"):
        raise CorpusError("%s: no header line" % path)
    header = json.loads(lines[0][1:])
    want = {"engine": engine, "browser": pins[engine], "ratio": ratio, "unit": unit, "image": pins["image"],
            "image_id": pins["image_id"], "fonts": pins["font"], "driver": driver, "images": images,
            "fontconfig": pins["fontconfig"]}
    for key, value in want.items():
        if header.get(key) != value:
            raise CorpusError("%s: the header's %s is %s, where %s is expected (PINS, and the driver's and images.py's SHA-256)" % (path, key, json.dumps(header.get(key)),
                                                                           json.dumps(value)))
    scrollbar = check_scrollbar("%s: the header" % path, header.get("scrollbar"))
    if set(header) != set(want) | {"scrollbar"}:
        raise CorpusError("%s: the header has fields PINS does not name: %s" % (path, sorted(set(header) - set(want) - {"scrollbar"})))
    out = {}
    previous = ""
    for number, line in enumerate(lines[1:], 2):
        where = "%s:%d" % (path, number)
        record = json.loads(line)
        name = record.get("case")
        if not isinstance(name, str) or not NAME.match(name):
            raise CorpusError("%s: no case name" % where)
        if name <= previous:
            raise CorpusError("%s: %s is out of order or repeated (cases are sorted by name)" % (where, name))
        previous = name
        if set(record) != set(RECORD_FIELDS):
            raise CorpusError("%s: %s has the fields %s, not %s" % (where, name, sorted(record), ", ".join(RECORD_FIELDS)))
        residual = record["residual"]
        if not isinstance(residual, (int, float)) or residual < 0 or residual > bound:
            raise CorpusError("%s: %s: residual %s is above the driver's bound of %s unit" % (where, name, residual, bound))
        out[name] = dict(_measured("%s: %s" % (where, name), record), sha256=record["sha256"])
    return out, scrollbar


def read_rulings(path):
    """(case, id, field) -> (verdict, reason). A verdict is 'chromium', 'firefox', a length in 1/64 px, or two (`C,F`:
    the length in Chromium's environment and in Firefox's)."""
    out = {}
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            where = "%s:%d" % (os.path.basename(path), number)
            parts = line.split("\t")
            if len(parts) != 5:
                raise CorpusError("%s: a ruling is case, id, field, verdict, reason: %r" % (where, line))
            case, ident, field, verdict, reason = parts
            fields = FIELDS + SCROLL_FIELDS + SCROLL_POSITION_FIELDS + BASELINE_FIELDS + (HITS, RECTS, PRINTED)
            resolved = field.startswith(RESOLVED)
            if field not in fields and not resolved:
                raise CorpusError("%s: %s is not a field (%s, or %sPROPERTY)" % (where, field, ", ".join(fields), RESOLVED))
            if field in (RECTS, PRINTED):
                rects = read_rects(verdict)
                written = rects is not None and all((r[0] is None) == (field == RECTS) for r in rects)
            else:
                written = verdict.startswith("=") if resolved else (IDS if field == HITS else LENGTHS).match(verdict)
            if verdict not in ENGINES and not written:
                raise CorpusError("%s: the verdict %s is neither an engine nor a length in 1/64 px (or two, C,F)%s"
                                  % (where, verdict, ", nor the rectangles of %s" % field if field in (RECTS, PRINTED) else ""))
            if not reason.strip():
                raise CorpusError("%s: the ruling gives no reason" % where)
            key = (case, ident, field)
            if key in out:
                raise CorpusError("%s: a second ruling for %s %s %s" % (where, case, ident, field))
            out[key] = (verdict, reason)
    return out


class Corpus:
    """The validated corpus: per case, per element and field, each engine's value and the ruling that decides it."""

    def __init__(self, cases, chromium, firefox, rulings, scrollbars=None, declarations=None):
        self.cases = cases
        self.scrollbars = scrollbars
        self.expected = {}
        self.ruled = 0
        self.differ = {}
        used = set()
        follows = []
        for name, digest in cases.items():
            for engine, recording in (("chromium", chromium), ("firefox", firefox)):
                if name not in recording:
                    raise CorpusError("%s: %s has not recorded it (run record.py)" % (name, engine))
                if recording[name]["sha256"] != digest:
                    raise CorpusError("%s: %s recorded another version of the case's file (run record.py)" % (name, engine))
            c, f = chromium[name], firefox[name]
            if any(cv * 60 != fv * 64 for cv, fv in zip(c["viewport"], f["viewport"])):
                raise CorpusError("%s: the engines' viewports differ (%s/64 against %s/60)" % (name, c["viewport"], f["viewport"]))
            if c["ids"] != f["ids"]:
                raise CorpusError("%s: the engines measured different elements" % name)
            if c["scrollers"] != f["scrollers"]:
                raise CorpusError("%s: the engines measured different scroll containers (%s against %s)"
                                  % (name, c["scrollers"], f["scrollers"]))
            if declarations is not None:
                _declared(name, "chromium", declarations[name], c)
                _declared(name, "firefox", declarations[name], f)
            values = {}
            for key, cv in c["values"].items():
                fv = f["values"][key]
                rkey = (name,) + key
                if same(cv, fv):
                    if rkey in rulings and AGAINST.match(rulings[rkey][1]):
                        # The pinned text against both browsers: a length, and not the one they agree on.
                        lengths = verdict_lengths(rulings[rkey][0])
                        if lengths is None:
                            raise CorpusError("%s %s %s: a ruling against both engines gives a length, not an engine"
                                              % (name, key[0], key[1]))
                        if lengths[0] == cv and is_firefox(lengths[1], fv):
                            raise CorpusError("%s %s %s: a ruling against both engines gives the value they agree on (%s)"
                                              % (name, key[0], key[1], shown(cv, 64)))
                        used.add(rkey)
                        values[key] = (cv, fv, rulings[rkey][0])
                        self.ruled += 1
                        continue
                    if rkey in rulings:
                        source = FOLLOWS.match(rulings[rkey][1])
                        if not source:
                            raise CorpusError("%s %s %s: a ruling, but the engines agree (%s, %s): remove it, or say"
                                              " which ruled value of the case it follows from (`follows ID FIELD: ...`)"
                                              % (name, key[0], key[1], shown(cv, 64), shown(fv, 60)))
                        follows.append((rkey, (name, source.group(1), source.group(2))))
                        used.add(rkey)
                        values[key] = (cv, fv, rulings[rkey][0])
                        self.ruled += 1
                        continue
                    values[key] = (cv, fv, None)
                    continue
                if rkey not in rulings:
                    values[key] = (cv, fv, None)
                    self.differ.setdefault(name, []).append("%s %s (%s, %s)" % (key[0], key[1], shown(cv, 64), shown(fv, 60)))
                    continue
                used.add(rkey)
                verdict = rulings[rkey][0]
                if AGAINST.match(rulings[rkey][1]):
                    raise CorpusError("%s %s %s: a ruling against both engines, but the engines differ (%s, %s): rule"
                                      " the one the text supports, or the length"
                                      % (name, key[0], key[1], shown(cv, 64), shown(fv, 60)))
                lengths = [v for r in fv for v in r[1:]] if isinstance(fv, Rects) else [] if isinstance(fv, (tuple, str)) else [fv]
                if verdict == "firefox" and any((v * 64) % 60 for v in lengths):
                    raise CorpusError("%s %s %s: ruled for Firefox's %s, which is no whole 1/64 px: rule a length"
                                      % (name, key[0], key[1], shown(fv, 60)))
                values[key] = (cv, fv, verdict)
                self.ruled += 1
            self.expected[name] = {"viewport": c["viewport"], "ids": c["ids"], "scrollers": c["scrollers"], "values": values}
        # A ruling where the engines agree is one consequence of another ruling of the case, where they disagree: the
        # geometry the text gives there is one neither browser has, so their agreement is not evidence here.
        for rkey, source in follows:
            if source not in rulings or source in [k for k, _ in follows]:
                raise CorpusError("%s %s %s: follows %s %s, which is no ruled disagreement of the case"
                                  % (rkey + source[1:]))
            if rulings[rkey][0] in ENGINES:
                raise CorpusError("%s %s %s: a ruling where the engines agree gives a length, not an engine" % rkey)
        for key in rulings:
            if key not in used:
                case, ident, field = key
                if case not in cases:
                    raise CorpusError("a ruling for %s, which is not a case" % case)
                raise CorpusError("a ruling for %s %s %s, which the case does not measure" % key)
        for engine, recording in (("chromium", chromium), ("firefox", firefox)):
            for name in recording:
                if name not in cases:
                    raise CorpusError("%s: %s has a recording of it, and there is no such case" % (name, engine))

    def score(self, answers, scrollbars=None):
        """{correct, wrong, refused, unanswered, undetermined}, each a sorted list of case names (and why). `scrollbars`,
        when given, is what the answers say they were laid out with, which must be the recordings'."""
        if scrollbars is not None and scrollbars != self.scrollbars:
            raise CorpusError("the answers were laid out with the scrollbars %s, and the recordings' are %s"
                              % (json.dumps(scrollbars, sort_keys=True), json.dumps(self.scrollbars, sort_keys=True)))
        out = {"correct": [], "wrong": [], "refused": [], "unanswered": [], "undetermined": []}
        for name in sorted(self.cases):
            want = self.expected[name]
            answer = answers.get(name)
            if answer is None:
                out["unanswered"].append(name)
                continue
            if "refused" in answer:
                out["refused"].append("%s (%s)" % (name, answer["refused"]))
                continue
            problem = None
            for engine in ENGINES:
                got = answer[engine]
                if got["viewport"] != want["viewport"]:
                    # Laid out in another viewport: whatever it measured answers another question.
                    problem = "laid out for %s in a viewport of %s/64, not %s/64" % (engine, got["viewport"], want["viewport"])
                elif got["ids"] != want["ids"]:
                    problem = "measured %s, not %s" % (got["ids"], want["ids"])
                elif got["scrollers"] != want["scrollers"]:
                    problem = "for %s, the scroll containers %s, not %s" % (engine, got["scrollers"], want["scrollers"])
                elif set(got["values"]) != set(want["values"]):
                    problem = "for %s, the values %s, not %s" % (engine, sorted(set(got["values"]) - set(want["values"])),
                                                                 sorted(set(want["values"]) - set(got["values"])))
                if problem:
                    break
            if problem:
                out["wrong"].append("%s (%s)" % (name, problem))
                continue
            bad = []
            undecided = False
            for key, (cv, fv, verdict) in want["values"].items():
                lc, lf = answer["chromium"]["values"][key], answer["firefox"]["values"][key]
                mc, mf = lc == cv, is_firefox(lf, fv)
                what = "%s %s %s and %s, for %s and %s" % (key[0], key[1], shown(lc, 64), shown(lf, 64), shown(cv, 64), shown(fv, 60))
                if verdict in ENGINES:
                    ok = mc if verdict == "chromium" else mf
                elif verdict is not None:
                    vc, vf = verdict_lengths(verdict)
                    ok = lc == vc and lf == vf
                    what = "%s %s %s and %s, ruled %s" % (key[0], key[1], shown(lc, 64), shown(lf, 64), verdict)
                elif same(cv, fv) or (mc and mf):
                    ok = mc and mf
                elif mc or mf:
                    undecided = True
                    continue
                else:
                    ok = False
                if not ok:
                    bad.append(what)
            if bad:
                out["wrong"].append("%s (%s)" % (name, "; ".join(sorted(bad))))
            elif undecided:
                out["undetermined"].append(name)
            else:
                out["correct"].append(name)
        return out


ANSWER_FIELDS = ("viewport",) + MEASURE_FIELDS + ("then",)


def read_answers(path, ratio=1):
    """Layout's answers and the scrollbars they were laid out with: a `#{"unit": 64, "scrollbar": {ENGINE: [AUTO,
    THIN], ...}}` header, then {case, refused} or {case, chromium: ANSWER, firefox: ANSWER} a line, each ANSWER the
    case laid out in that engine's environment: {viewport, icb, page, boxes, scrollers, scrolls, hits, resolved, baselines, fragments, pages, then}, in 1/64 px."""
    with open(path, encoding="utf-8") as handle:
        lines = [line.rstrip("\n") for line in handle if line.strip()]
    header = json.loads(lines[0][1:]) if lines and lines[0].startswith("#") else None
    if not isinstance(header, dict) or set(header) != {"unit", "scrollbar"} or header["unit"] != LAYOUT_UNIT * ratio or \
            not isinstance(header["scrollbar"], dict) or set(header["scrollbar"]) != set(ENGINES):
        raise CorpusError("%s: the first line is not #{\"unit\": %g, \"scrollbar\": {each engine: [auto, thin]}}" % (path, LAYOUT_UNIT * ratio))
    for engine, value in header["scrollbar"].items():
        check_scrollbar("%s: the header's %s" % (path, engine), value)
    out = {}
    for number, line in enumerate(lines[1:], 2):
        where = "%s:%d" % (path, number)
        record = json.loads(line)
        name = record.get("case")
        if name in out:
            raise CorpusError("%s: %s answered twice" % (where, name))
        if set(record) == {"case", "refused"} and isinstance(record["refused"], str) and record["refused"]:
            out[name] = record
        elif set(record) == {"case"} | set(ENGINES) and all(isinstance(record[e], dict) and set(record[e]) == set(ANSWER_FIELDS)
                                                          for e in ENGINES):
            out[name] = {e: _measured("%s: %s for %s" % (where, name, e), record[e]) for e in ENGINES}
        else:
            raise CorpusError("%s: an answer is {case, refused} or {case, %s}, each engine's {%s}"
                              % (where, ", ".join(ENGINES), ", ".join(ANSWER_FIELDS)))
    return header["scrollbar"], out


def measured(answers):
    """Answers written as answers.c writes them, measured as read_answers() measures them (for the self-test)."""
    out = {}
    for name, answer in answers.items():
        out[name] = answer if "refused" in answer else {e: _measured(name, answer[e]) for e in ENGINES}
    return out


def load(root=HERE):
    pins = read_pins(os.path.join(root, "PINS"))
    declarations = {}
    cases = read_cases(os.path.join(root, "cases"), declarations)
    recorded = os.path.join(root, "recorded")
    driver = sha256(os.path.join(root, "geometry_driver.mjs"))
    images = sha256(os.path.join(root, "images.py"))
    chromium, cbar = read_recording(os.path.join(recorded, "chromium.jsonl"), "chromium", pins, driver, images)
    firefox, fbar = read_recording(os.path.join(recorded, "firefox.jsonl"), "firefox", pins, driver, images)
    rulings = read_rulings(os.path.join(root, "rulings.tsv"))
    return Corpus(cases, chromium, firefox, rulings, {"chromium": cbar, "firefox": fbar}, declarations)


def scrollbars(root=HERE):
    """Each engine's scrollbar thicknesses, from its recording's header: what answers.c is to lay out with."""
    out = {}
    for engine in ENGINES:
        path = os.path.join(root, "recorded", engine + ".jsonl")
        with open(path, encoding="utf-8") as handle:
            first = handle.readline()
        if not first.startswith("#"):
            raise CorpusError("%s: no header line" % path)
        out[engine] = check_scrollbar("%s: the header" % path, json.loads(first[1:]).get("scrollbar"))
    return out


def select(cases, patterns):
    """The case names matching any of `patterns` (all of them when there are none); a pattern matching none is refused."""
    if not patterns:
        return sorted(cases)
    chosen = set()
    for pattern in patterns:
        matched = fnmatch.filter(cases, pattern)
        if not matched:
            raise CorpusError("no case is named %s" % pattern)
        chosen.update(matched)
    return sorted(chosen)


def merge(outputs, names):
    """The answers of several runs as one file's lines: one header, then each of `names` answered exactly once. A case a
    run lost would only be counted as unanswered by the score, so it is refused here."""
    header, lines = None, {}
    for output in outputs:
        first, *rest = output.splitlines() or [""]
        if not first.startswith("#") or header not in (None, first):
            raise CorpusError("the runs' headers are missing or differ: %r" % first[:80])
        header = first
        for line in rest:
            name = json.loads(line).get("case")
            if name in lines:
                raise CorpusError("%s: answered twice" % name)
            lines[name] = line
    missing, extra = sorted(set(names) - set(lines)), sorted(set(lines) - set(names))
    if missing or extra:
        raise CorpusError("not every case was answered exactly once: missing %s, not asked for %s" % (missing[:5], extra[:5]))
    return "".join(line + "\n" for line in [header] + [lines[name] for name in names])


def answer(program, fonts, fonts_dir, images, out, patterns, root=HERE, folder="cases", engine=None, ratio=1):
    """Runs `program` over the chosen cases of `folder`, for `engine` or for both, in as many processes as there are processors, each over a directory of links
    to its share of them."""
    cases = os.path.join(root, folder)
    names = select([f[:-5] for f in os.listdir(cases) if f.endswith(".html")], patterns)
    if not names:
        raise CorpusError("no case")
    bars = ["%s=%d,%d" % (e, v[0], v[1]) for e, v in sorted(scrollbars(root).items()) if engine in (None, e)]
    jobs = min(os.cpu_count() or 4, len(names))
    with tempfile.TemporaryDirectory(prefix="corpus-shards.") as work:
        def run(n):
            share = os.path.join(work, str(n))
            os.mkdir(share)
            for name in names[n::jobs]:
                os.symlink(os.path.abspath(os.path.join(cases, name + ".html")), os.path.join(share, name + ".html"))
            done = subprocess.run([program, "--ratio", "%g" % ratio, fonts, fonts_dir, share, images] + bars, capture_output=True, text=True)
            if done.returncode != 0:
                raise CorpusError("%s exited %d: %s" % (program, done.returncode, done.stderr.strip()[-2000:]))
            sys.stderr.write(done.stderr)
            return done.stdout

        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            merged = merge(list(pool.map(run, range(jobs))), names)
    with open(out, "w", encoding="utf-8") as handle:
        handle.write(merged)


def report(corpus, scored):
    total = len(corpus.cases)
    print("corpus: %d of %d cases determined-correct (%d wrong, %d refused, %d unanswered, %d undetermined)"
          % (len(scored["correct"]), total, len(scored["wrong"]), len(scored["refused"]), len(scored["unanswered"]),
             len(scored["undetermined"])))
    for kind in ("wrong", "refused", "undetermined"):
        for entry in scored[kind]:
            print("  %s: %s" % (kind, entry))


# ---------------------------------------------------------------------------------------------------------------
# The self-test: a corpus of two cases, built here, that the check must accept (the control) and then each planted
# defect, which it must refuse with its own message, or score as the defect it is.

CASE = ('<!doctype html>\n<meta name="spec" content="css2 §10.3.3">\n<meta name="assert" content="%s">\n%s'
        '<link rel="stylesheet" href="/fonts/ahem.css">\n<div id="a">X</div><div id="b"></div>\n')
PINS = ("image\tref@sha256:00\tsha256:11\nchromium\t1.0\nfirefox\t2.0\nfontconfig\tbb\nfont\tAhem.ttf\taa\n")


def _write_fixture(root, plant=None):
    os.makedirs(os.path.join(root, "cases"))
    os.makedirs(os.path.join(root, "recorded"))
    with open(os.path.join(root, "PINS"), "w") as handle:
        handle.write(PINS)
    with open(os.path.join(root, "geometry_driver.mjs"), "w") as handle:
        handle.write("// the driver\n")
    driver = hashlib.sha256(b"// the driver\n").hexdigest()
    if plant == "driver-edited":
        with open(os.path.join(root, "geometry_driver.mjs"), "a") as handle:
            handle.write("// edited after recording\n")
    with open(os.path.join(root, "images.py"), "w") as handle:
        handle.write("# the images\n")
    images = hashlib.sha256(b"# the images\n").hexdigest()
    if plant == "images-edited":
        with open(os.path.join(root, "images.py"), "a") as handle:
            handle.write("# edited after recording\n")
    # Case one also reads a's client rectangles, two of them, and is printed: a is on both of its two pages, and a mark on one.
    # Case one scrolls a, its scroll container, and reads a resolved value of it; case two is hit at a point and measured again after a restyle.
    texts = {"one": CASE % ("first", '<meta name="scroll" content="a 0 5">\n<meta name="resolved" content="a width">\n'
                                  '<meta name="baseline" content="a">\n<meta name="fragments" content="a">\n'
                                  '<meta name="page" content="a">\n<meta name="page-mark" content="m 1 2 3">\n'),
             "two": CASE % ("second", '<meta name="hit" content="1 1">\n<meta name="restyle" content="a width: 2px">\n')}
    if plant == "unknown-declaration":
        texts["two"] = texts["two"].replace('name="hit"', 'name="hits"')
    if plant == "no-spec":
        texts["two"] = texts["two"].replace('<meta name="spec" content="css2 §10.3.3">\n', "")
    if plant == "no-ahem":
        texts["two"] = texts["two"].replace('<link rel="stylesheet" href="/fonts/ahem.css">\n', "")
    digests = {}
    for name, text in texts.items():
        with open(os.path.join(root, "cases", name + ".html"), "w") as handle:
            handle.write(text)
        digests[name] = hashlib.sha256(text.encode()).hexdigest()
    if plant == "empty":
        for name in texts:
            os.remove(os.path.join(root, "cases", name + ".html"))
    if plant == "edited":
        with open(os.path.join(root, "cases", "two.html"), "a") as handle:
            handle.write("<!-- edited after recording -->\n")
    # Case one: the engines agree everywhere (a 300 px box at 10 px; 100 by 20 px). Case two: they disagree on a's
    # width (100.3 px: Chromium truncates to 6419/64, Firefox rounds to 6018/60), which a ruling decides.
    boxes = {
        "chromium": {"one": [["a", 640, 0, 19200, 1280], ["b", 0, 1280, 6400, 0]],
                     "two": [["a", 0, 0, 6419, 1280], ["b", 0, 1280, 6400, 0]]},
        "firefox": {"one": [["a", 600, 0, 18000, 1200], ["b", 0, 1200, 6000, 0]],
                    "two": [["a", 0, 0, 6018, 1200], ["b", 0, 1200, 6000, 0]]},
    }
    # Case one's a is a scroll container with a scrollbar beside it: its scrollport is 300 px less the engine's own
    # scrollbar (15 px in Chromium, 12 in Firefox), which no ruling decides.
    for engine, (unit, _) in ENGINES.items():
        header = {"engine": engine, "browser": "1.0" if engine == "chromium" else "2.0", "ratio": 1, "unit": unit,
                  "image": "ref@sha256:00", "image_id": "sha256:11", "fonts": {"Ahem.ttf": "aa"}, "driver": driver,
                  "images": images, "fontconfig": "bb", "scrollbar": list(SCROLLBARS[engine])}
        if plant == "scrollbar-header" and engine == "firefox":
            header["scrollbar"] = [6, 12]
        icb = [1280 * unit, 800 * unit]
        port = (300 - SCROLLBARS[engine][0]) * unit
        rows = []
        for name in ("one", "two"):
            row = {"case": name, "sha256": digests[name], "viewport": list(icb), "icb": list(icb), "page": list(icb),
                   "boxes": json.loads(json.dumps(boxes[engine][name])),
                   "scrollers": [["a", port, 20 * unit, port, 20 * unit, 0, 0]] if name == "one" else [],
                   "scrolls": [["a", 0, 5 * unit]] if name == "one" else [],
                   "hits": [[1, 1, ["a", "b"]]] if name == "two" else [], "then": None, "residual": 0,
                   "resolved": [["a", "width", "300px"]] if name == "one" else [],
                   "baselines": [["a", 16 * unit, 18 * unit]] if name == "one" else [],
                   "fragments": _fragments(unit) if name == "one" else [], "pages": _pages(unit) if name == "one" else []}
            if name == "two":
                row["then"] = {"icb": list(icb), "page": list(icb), "scrollers": [], "scrolls": [], "hits": [[1, 1, ["a"]]],
                               "resolved": [], "baselines": [], "fragments": [], "pages": [],
                               "boxes": [["a", 0, 0, 2 * unit, 20 * unit], ["b", 0, 20 * unit, 100 * unit, 0]]}
            rows.append(row)
        # What a driver that ignored a declaration would record: the same in both engines.
        if plant == "scroll-unrecorded":
            rows[0]["scrolls"] = []
        if plant == "restyle-unrecorded":
            rows[1]["then"] = None
        if plant == "hit-unrecorded":
            rows[1]["hits"] = []
        if plant == "resolved-unrecorded":
            rows[0]["resolved"] = []
        if plant == "baseline-unrecorded":
            rows[0]["baselines"] = []
        if plant == "fragments-unrecorded":
            rows[0]["fragments"] = []
        if plant == "pages-unrecorded":
            rows[0]["pages"] = []
        if plant == "mark-unrecorded":
            rows[0]["pages"].pop()
        if plant == "page-missing":
            rows[0]["pages"][0][1].pop()
        if plant == "fragment-fraction":
            rows[0]["fragments"][0][1][1][2] += 0.5
        if engine == "firefox":
            if plant == "unrecorded":
                rows = rows[:1]
            if plant == "fragments-differ":
                rows[0]["fragments"][0][1].pop()
            if plant == "fragments-fraction-firefox":
                rows[0]["fragments"][0][1][1][3] += 1
            if plant == "converted":
                rows[0]["boxes"][0][3] = 19200  # Chromium's integer written as Firefox's: a conversion, not a recording
            if plant == "fraction":
                rows[0]["boxes"][0][3] = 18000.5
            if plant == "residual":
                rows[0]["residual"] = 0.2
            if plant == "other-elements":
                rows[1]["boxes"][1][0] = "c"
                rows[1]["hits"] = [[1, 1, ["a", "c"]]]
                rows[1]["then"]["boxes"][1][0] = "c"
            if plant == "viewport":
                rows[0]["viewport"] = [1265 * 60, 800 * 60]
            if plant == "scrollers-differ":
                rows[0]["scrollers"] = []
                rows[0]["scrolls"] = []
            if plant == "ratio":
                header["ratio"] = 1.5
            if plant == "unit":
                header["unit"] = 64
            if plant == "unsorted":
                rows.reverse()
        if engine == "chromium" and plant == "stale-recording":
            rows.append(dict(rows[0], case="zzz"))
        with open(os.path.join(root, "recorded", engine + ".jsonl"), "w") as handle:
            handle.write("#" + json.dumps(header) + "\n")
            for row in rows:
                handle.write(json.dumps(row) + "\n")
    rulings = ["two\ta\twidth\tchromium\tcss2 §10.3.3: the specified width, truncated to the unit as AL rule 1 says"]
    if plant == "no-ruling":
        rulings = []
    if plant == "ruling-on-agreement":
        rulings.append("one\ta\tx\tfirefox\tthe engines agree here")
    if plant == "ruling-unknown":
        rulings.append("two\tzz\twidth\tchromium\tno such element")
    if plant == "ruling-no-reason":
        rulings = ["two\ta\twidth\tchromium\t "]
    if plant == "ruling-firefox-fraction":
        rulings = ["two\ta\twidth\tfirefox\tFirefox's 6018/60 is no whole 1/64"]
    if plant == "ruling-follows-agreement":
        rulings.append("one\ta\tx\t640\tfollows a y: no ruled disagreement")
    if plant == "ruling-follows-engine":
        rulings.append("two\tb\ty\tchromium\tfollows a width: an engine, not a length")
    if plant == "ruling-follows":
        rulings.append("two\tb\ty\t1281\tfollows a width: a ruled height of a that moves b")
    if plant in ("ruling-against", "ruling-against-engine", "ruling-against-same", "ruling-against-differ"):
        verdict = {"ruling-against": "6464", "ruling-against-engine": "firefox", "ruling-against-same": "6400"}.get(plant)
        if plant == "ruling-against-differ":
            rulings = ["two\ta\twidth\t6400\tagainst both: the engines differ here"]
        else:
            rulings.append("one\tb\twidth\t%s\tagainst both: a ruled width neither engine gives" % verdict)
    if plant == "ruling-pair":
        # The scrollport's width depends on the environment's scrollbar: one length for each, a px narrower than both.
        rulings.append("one\ta\tclientWidth\t%d,%d\ta ruled scrollport a px narrower in each environment"
                       % ((300 - SCROLLBARS["chromium"][0] - 1) * 64, (300 - SCROLLBARS["firefox"][0] - 1) * 64))
    if plant == "ruling-rects-unpaged":
        rulings.append("one\ta\tpages\t{0 0 64 64}\trectangles that name no page")
    if plant == "ruling-rects":
        rulings.append("one\ta\trects\t{0 0 64 64; 64 0 64 32}\tagainst both: ruled rectangles neither engine gives")
    if plant == "fragments-fraction-firefox":
        rulings.append("one\ta\trects\tfirefox\tone of its lengths is no whole 1/64")
    if plant == "ruling-no-field":
        rulings.append("one\ta\tscrollMax\tchromium\tnot a field")
    with open(os.path.join(root, "rulings.tsv"), "w") as handle:
        handle.write("".join(r + "\n" for r in rulings))


SCROLLBARS = {"chromium": (15, 10), "firefox": (12, 6)}


def _fragments(unit):
    return [["a", [[10 * unit, 0, 100 * unit, 20 * unit], [120 * unit, 0, 100 * unit, 10 * unit]]]]


def _pages(unit):
    return [["(pages)", [[1, 0, 0, 480 * unit, 288 * unit], [2, 0, 0, 480 * unit, 288 * unit]]],
            ["a", [[1, 48 * unit, 48 * unit, 100 * unit, 192 * unit], [2, 48 * unit, 48 * unit, 100 * unit, 8 * unit]]],
            ["(mark m)", [[2, 0, 0, 480 * unit, 48 * unit]]]]


def _perfect(engine):
    port = (300 - SCROLLBARS[engine][0]) * 64
    size = {"icb": [81920, 51200], "page": [81920, 51200]}
    whole = dict(size, viewport=[81920, 51200], scrollers=[], scrolls=[], hits=[], resolved=[], baselines=[], fragments=[], pages=[], then=None)
    return {"one": dict(whole, resolved=[["a", "width", "300px"]], fragments=_fragments(64), pages=_pages(64), baselines=[["a", 1024, 1152]], boxes=[["a", 640, 0, 19200, 1280], ["b", 0, 1280, 6400, 0]],
                        scrollers=[["a", port, 1280, port, 1280, 0, 0]], scrolls=[["a", 0, 320]]),
            "two": dict(whole, boxes=[["a", 0, 0, 6419, 1280], ["b", 0, 1280, 6400, 0]], hits=[[1, 1, ["a", "b"]]],
                        then=dict(size, scrollers=[], scrolls=[], resolved=[], baselines=[], fragments=[], pages=[], hits=[[1, 1, ["a"]]],
                                  boxes=[["a", 0, 0, 128, 1280], ["b", 0, 1280, 6400, 0]]))}


# Layout's answers as answers.c writes them: each case in each engine's environment.
PERFECT = {name: {engine: _perfect(engine)[name] for engine in ENGINES} for name in ("one", "two")}

# Each planted defect of the corpus, and a word its refusal must contain.
REFUSED = {
    "empty": "cases/: no case",
    "no-spec": 'no <meta name="spec">',
    "no-ahem": "does not link /fonts/ahem.css",
    "edited": "recorded another version",
    "driver-edited": "the header's driver",
    "images-edited": "the header's images",
    "unrecorded": "firefox has not recorded it",
    "fraction": "is not an integer",
    "residual": "above the driver's bound",
    "other-elements": "measured different elements",
    "viewport": "viewports differ",
    "scrollers-differ": "different scroll containers",
    "scrollbar-header": "scrollbar thicknesses",
    "ruling-no-field": "is not a field",
    "ruling-follows-agreement": "which is no ruled disagreement",
    "ruling-follows-engine": "gives a length, not an engine",
    "ratio": "the header's ratio",
    "unit": "the header's unit",
    "unsorted": "out of order",
    "stale-recording": "there is no such case",
    "unknown-declaration": "is not a declaration",
    "scroll-unrecorded": "declares the scrolls",
    "restyle-unrecorded": "declares a restyle",
    "hit-unrecorded": "where the case declares",
    "resolved-unrecorded": "the resolved values",
    "baseline-unrecorded": "the baselines of",
    "fragments-unrecorded": "the rects of",
    "pages-unrecorded": "the pages of",
    "mark-unrecorded": "the pages of",
    "page-missing": "a page there is not",
    "fragment-fraction": "is not a rectangle in integers",
    "fragments-fraction-firefox": "no whole 1/64 px",
    "ruling-rects-unpaged": "nor the rectangles of pages",
    "ruling-on-agreement": "the engines agree",
    "ruling-unknown": "the case does not measure",
    "ruling-no-reason": "gives no reason",
    "ruling-firefox-fraction": "no whole 1/64 px",
    "ruling-against-engine": "gives a length, not an engine",
    "ruling-against-same": "the value they agree on",
    "ruling-against-differ": "but the engines differ",
}


SCORING_PLANTS = 25


def merge_selftest():
    """What the runner of several processes must refuse, and the control it must accept."""
    head = "#{}\n"
    a, b = '{"case": "a"}', '{"case": "b"}'
    failures = []
    try:
        if merge([head + b + "\n", head + a + "\n"], ["a", "b"]) != head + a + "\n" + b + "\n":
            failures.append("merge: the control came out wrong")
    except CorpusError as error:
        failures.append("merge: the control was refused: %s" % error)
    plants = {"a lost case": [head + a], "a case answered twice": [head + a, head + a + "\n" + b],
              "a case not asked for": [head + a + "\n" + b + '\n{"case": "c"}'], "a run with no header": [head + a, b],
              "headers that differ": [head + a, "#{1}\n" + b]}
    for what, outputs in sorted(plants.items()):
        try:
            merge(outputs, ["a", "b"])
            failures.append("merge: accepted %s" % what)
        except CorpusError:
            pass
    return failures


def selftest():
    failures = []
    with tempfile.TemporaryDirectory(prefix="corpus-selftest.") as work:
        def fixture(plant):
            root = os.path.join(work, plant or "control")
            _write_fixture(root, plant)
            return root

        # The control: the fixture is accepted, perfect answers score every case, and nothing is undetermined.
        try:
            corpus = load(fixture(None))
            scored = corpus.score(measured(PERFECT), {e: list(v) for e, v in SCROLLBARS.items()})
            if scored["correct"] != ["one", "two"] or list(corpus.differ) != ["one"] or corpus.ruled != 1:
                failures.append("control: perfect answers scored %s" % scored)
        except CorpusError as error:
            failures.append("control: refused: %s" % error)
            corpus = None

        for plant, needle in REFUSED.items():
            try:
                load(fixture(plant))
                failures.append("%s: accepted" % plant)
            except CorpusError as error:
                if needle not in str(error):
                    failures.append("%s: refused for another reason: %s" % (plant, error))

        # A ruling that follows another holds where the engines agree: the agreed value is then wrong.
        try:
            scored = load(fixture("ruling-follows")).score(measured(PERFECT))
            if scored["correct"] != ["one"] or len(scored["wrong"]) != 1 or "b y" not in scored["wrong"][0]:
                failures.append("ruling-follows: scored %s" % scored)
        except CorpusError as error:
            failures.append("ruling-follows: refused: %s" % error)
        # A ruling against both engines holds where they agree: their agreed value is then wrong, the ruled one right;
        # and a ruling of two lengths holds each in its own environment.
        for plant, element, field, value in (("ruling-against", "b", "width", (6464, 6464)),
                                             ("ruling-pair", "a", "clientWidth",
                                              tuple((300 - SCROLLBARS[e][0] - 1) * 64 for e in ENGINES))):
            try:
                ruled = load(fixture(plant))
                scored = ruled.score(measured(PERFECT))
                fixed = json.loads(json.dumps(PERFECT))
                for engine, v in zip(ENGINES, value):
                    if field == "width":
                        fixed["one"][engine]["boxes"][1][3] = v
                    else:
                        fixed["one"][engine]["scrollers"][0][3] = v
                rescored = ruled.score(measured(fixed))
                if (scored["correct"] != ["two"] or len(scored["wrong"]) != 1 or "%s %s" % (element, field) not in scored["wrong"][0]
                        or rescored["correct"] != ["one", "two"]):
                    failures.append("%s: scored %s, and with the ruled value %s" % (plant, scored, rescored))
            except CorpusError as error:
                failures.append("%s: refused: %s" % (plant, error))
        # A ruling of rectangles: the ones the engines agree on are then wrong, and the ruled ones right.
        try:
            ruled = load(fixture("ruling-rects"))
            fixed = json.loads(json.dumps(PERFECT))
            for engine in ENGINES:
                fixed["one"][engine]["fragments"][0][1] = [[0, 0, 64, 64], [64, 0, 64, 32]]
            scored, rescored = ruled.score(measured(PERFECT)), ruled.score(measured(fixed))
            if scored["correct"] != ["two"] or rescored["correct"] != ["one", "two"]:
                failures.append("ruling-rects: scored %s, and with the ruled value %s" % (scored, rescored))
        except CorpusError as error:
            failures.append("ruling-rects: refused: %s" % error)
        # A box broken into two fragments by one engine and one by the other is a disagreement of that field.
        try:
            if not any(v.startswith("a rects") for v in load(fixture("fragments-differ")).differ.get("one", [])):
                failures.append("fragments-differ: another number of fragments was taken as agreement")
        except CorpusError as error:
            failures.append("fragments-differ: refused: %s" % error)
        # A disagreement no ruling decides keeps its case out of the numerator, even with an answer that matches one engine.
        try:
            scored = load(fixture("no-ruling")).score(measured(PERFECT))
            if scored["correct"] != ["one"] or scored["undetermined"] != ["two"]:
                failures.append("no-ruling: scored %s" % scored)
        except CorpusError as error:
            failures.append("no-ruling: refused: %s" % error)
        # A converted value: Firefox's recording with Chromium's integer is a disagreement, not an agreement.
        try:
            converted = load(fixture("converted"))
            if not any(v.startswith("a width") for v in converted.differ.get("one", [])):
                failures.append("converted: a Chromium integer in Firefox's recording was taken as agreement")
        except CorpusError as error:
            failures.append("converted: refused: %s" % error)

        if corpus is not None:
            # The answers laid out with scrollbars other than the recordings' are refused.
            try:
                corpus.score(measured(PERFECT), {"chromium": [15, 10], "firefox": [15, 10]})
                failures.append("another scrollbar: accepted")
            except CorpusError as error:
                if "laid out with the scrollbars" not in str(error):
                    failures.append("another scrollbar: refused for another reason: %s" % error)

            def answers_with(change):
                out = json.loads(json.dumps(PERFECT))
                change(out)
                return measured(out)

            C, F = "chromium", "firefox"
            port = {e: (300 - SCROLLBARS[e][0]) * 64 for e in ENGINES}
            plants = {
                "one unit off": (lambda a: a["one"][C]["boxes"][0].__setitem__(3, 19201), "wrong"),
                "a field moved": (lambda a: a["two"][F]["boxes"][1].__setitem__(2, 1281), "wrong"),
                "an element missing": (lambda a: [a["one"][e]["boxes"].pop() for e in ENGINES], "wrong"),
                "an element extra": (lambda a: [a["one"][e]["boxes"].append(["c", 0, 0, 0, 0]) for e in ENGINES], "wrong"),
                "Firefox's integer": (lambda a: a["one"][F]["boxes"][0].__setitem__(3, 18000), "wrong"),
                "a ruled value one unit off": (lambda a: a["two"][C]["boxes"][0].__setitem__(3, 6419 + 1), "wrong"),
                "a scroll position one unit off": (lambda a: a["one"][C]["scrolls"][0].__setitem__(2, 321), "wrong"),
                "a scroll position unanswered": (lambda a: a["one"][F]["scrolls"].pop(), "wrong"),
                "a hit list reordered": (lambda a: a["two"][F]["hits"][0][2].reverse(), "wrong"),
                "a baseline one unit off": (lambda a: a["one"][C]["baselines"][0].__setitem__(2, 1153), "wrong"),
                "a fragment one unit off": (lambda a: a["one"][F]["fragments"][0][1][1].__setitem__(3, 641), "wrong"),
                "a fragment missing": (lambda a: a["one"][C]["fragments"][0][1].pop(), "wrong"),
                "a printed box one unit off": (lambda a: a["one"][C]["pages"][1][1][1].__setitem__(4, 8 * 64 - 1), "wrong"),
                "a printed box on another page": (lambda a: a["one"][F]["pages"][1][1][1].__setitem__(0, 1), "wrong"),
                "a page too many": (lambda a: a["one"][C]["pages"][0][1].append([3, 0, 0, 480 * 64, 288 * 64]), "wrong"),
                "a resolved value": (lambda a: a["one"][C]["resolved"][0].__setitem__(2, "301px"), "wrong"),
                "a box off after the restyle": (lambda a: a["two"][C]["then"]["boxes"][0].__setitem__(3, 129), "wrong"),
                "refused": (lambda a: a.__setitem__("two", {"refused": "no formatting context"}), "refused"),
                "unanswered": (lambda a: a.pop("two"), "unanswered"),
                "another viewport": (lambda a: a["one"][F].__setitem__("viewport", [1000 * 64, 800 * 64]), "wrong"),
                "a scroll container missing": (lambda a: (a["one"][C]["scrollers"].pop(), a["one"][C]["scrolls"].pop()), "wrong"),
                "an ICB one unit narrower": (lambda a: a["one"][F]["icb"].__setitem__(0, 81920 - 1), "wrong"),
                "the environments swapped": (lambda a: [a["one"][e]["scrollers"][0].__setitem__(3, port[C if e == F else F])
                                                        for e in ENGINES], "wrong"),
                "one engine's scrollbar in both": (lambda a: a["one"][F]["scrollers"][0].__setitem__(3, port[C]), "undetermined"),
                "no scrollbar in either": (lambda a: [a["one"][e]["scrollers"][0].__setitem__(3, 300 * 64) for e in ENGINES],
                                           "wrong"),
            }
            if len(plants) != SCORING_PLANTS:
                failures.append("the self-test plants %d scoring mistakes, not the %d it reports" % (len(plants), SCORING_PLANTS))
            for label, (change, kind) in plants.items():
                scored = corpus.score(answers_with(change))
                if len(scored["correct"]) != 1 or len(scored[kind]) != 1:
                    failures.append("%s: scored %s" % (label, scored))
    return failures


def main(argv):
    if len(argv) == 2 and argv[1] == "scrollbars":
        try:
            print(" ".join("%s=%d,%d" % (e, v[0], v[1]) for e, v in sorted(scrollbars().items())))
            return 0
        except CorpusError as error:
            print("corpus: %s" % error, file=sys.stderr)
            return 1
    if len(argv) >= 7 and argv[1] == "answer":
        try:
            ratio = float(argv.pop(2)[8:]) if argv[2].startswith("--ratio=") else 1
            answer(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7:], ratio=ratio)
            return 0
        except CorpusError as error:
            print("corpus: %s" % error, file=sys.stderr)
            return 1
    if len(argv) == 3 and argv[1] == "partial":
        try:
            corpus = load()
            bars, answers = read_answers(argv[2])
            total = len(corpus.cases)
            corpus.cases = {name: digest for name, digest in corpus.cases.items() if name in answers}
            if not corpus.cases:
                raise CorpusError("%s answers no case" % argv[2])
            print("corpus: PARTIAL, %d of %d cases: this is not the check" % (len(corpus.cases), total))
            scored = corpus.score(answers, bars)
            report(corpus, scored)
            return 1 if scored["wrong"] else 0
        except CorpusError as error:
            print("corpus: %s" % error, file=sys.stderr)
            return 1
    if len(argv) < 2 or argv[1] not in ("check", "score", "selftest"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    command = argv[1]
    try:
        if command in ("check", "selftest"):
            failures = selftest() + merge_selftest()
            for failure in failures:
                print("corpus self-test: %s" % failure, file=sys.stderr)
            if failures:
                print("corpus self-test: FAILED (%d)" % len(failures), file=sys.stderr)
                return 1
            print("corpus self-test: %d planted defects and %d scoring mistakes caught, control accepted"
                  % (len(REFUSED) + 8, SCORING_PLANTS))
            print("corpus self-test: 5 planted faults of the parallel run caught, control accepted")
            if command == "selftest":
                return 0
        corpus = load()
        if command == "check":
            print("corpus: %d cases recorded in both engines; %d values ruled; %d cases with a value the engines differ on"
                  " that no ruling decides (each engine's environment, or undetermined)" % (len(corpus.cases), corpus.ruled,
                                                                                             len(corpus.differ)))
            for name, values in sorted(corpus.differ.items()):
                print("  differ: %s: %s" % (name, "; ".join(values)))
            answers_path = None
            if len(argv) == 4 and argv[2] == "--answers":
                answers_path = argv[3]
            elif len(argv) != 2:
                print("usage: corpus.py check [--answers FILE]", file=sys.stderr)
                return 2
            if answers_path is None:
                report(corpus, corpus.score({}))
                return 0
            bars, answers = read_answers(answers_path)
            scored = corpus.score(answers, bars)
            report(corpus, scored)
            if scored["wrong"]:
                print("corpus: FAILED: %d wrong answers" % len(scored["wrong"]), file=sys.stderr)
                return 1
            return 0
        if len(argv) != 3:
            print("usage: corpus.py score ANSWERS", file=sys.stderr)
            return 2
        bars, answers = read_answers(argv[2])
        report(corpus, corpus.score(answers, bars))
        return 0
    except CorpusError as error:
        print("corpus: %s" % error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
