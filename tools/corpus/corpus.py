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

A case is tools/corpus/cases/<name>.html. Every element with an `id` is measured: its border box, as x, y, width
and height. tools/corpus/recorded/<engine>.jsonl holds each browser's recording (record.py makes them), in the
browser's own unit as integers: 1/64 px for Chromium, 1/60 px for Firefox. They are never converted. Two values
agree when they are the same length, `c * 60 == f * 64`; layout's unit is 1/64 px, so layout's value L is right
when `L == c` for a value both browsers agree on.

Where the browsers disagree, a ruling decides (rulings.tsv): which browser the pinned specification text supports,
or the length it gives, with the reason. A value the browsers disagree on and no ruling decides is undetermined, and
a case with one stays in the denominator and out of the numerator: the numerator is determined-correct cases, never
browser-identical ones, and a refused or unanswered case counts against it like a wrong one.

The check refuses, each with its own message: a case without its `spec` and `assert` metadata or not using the
pinned Ahem; a recording whose header does not match PINS or was made by another version of the driver or of the images
(images.py); a case one engine has not recorded, or recorded from
another version of the case's file; the two engines measuring different elements or a different viewport; a value
that is not an integer, or a residual above the driver's bound; a ruling that names no disagreement, an unknown
case, element or field, or gives no reason. Then the self-test plants each of those defects, and each scoring
mistake, in a small corpus of its own, and the check fails unless each is caught, by its own message.
"""

import hashlib
import json
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FIELDS = ("x", "y", "width", "height")
ENGINES = {"chromium": (64, 0.0), "firefox": (60, 0.125)}  # unit, largest residual the driver accepts
LAYOUT_UNIT = 64
NAME = re.compile(r"^[a-z0-9][a-z0-9-]*$")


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
            elif parts[0] == "font" and len(parts) in (3, 4):
                pins["font"][parts[1]] = parts[2]
                if len(parts) == 4:
                    pins["family"][parts[1]] = parts[3]
            else:
                raise CorpusError("%s:%d: not a pin line: %r" % (path, number, line))
    for key in ("image", "image_id", "chromium", "firefox"):
        if key not in pins:
            raise CorpusError("%s: no %s pin" % (path, key))
    if not pins["font"]:
        raise CorpusError("%s: no font pin" % path)
    return pins


META = re.compile(r'<meta name="(spec|assert)" content="([^"]+)">')


def read_cases(directory):
    """name -> SHA-256 of the case's file, for every case, after checking its metadata."""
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
        meta = dict(META.findall(text))
        for key in ("spec", "assert"):
            if key not in meta:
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


def read_recording(path, engine, pins, driver, images):
    """name -> {sha256, icb, boxes} for one engine, after checking its header against the pins, the driver and the
    images' script."""
    unit, bound = ENGINES[engine]
    with open(path, encoding="utf-8") as handle:
        lines = [line.rstrip("\n") for line in handle if line.strip()]
    if not lines or not lines[0].startswith("#"):
        raise CorpusError("%s: no header line" % path)
    header = json.loads(lines[0][1:])
    want = {"engine": engine, "browser": pins[engine], "unit": unit, "image": pins["image"],
            "image_id": pins["image_id"], "fonts": pins["font"], "driver": driver, "images": images}
    for key, value in want.items():
        if header.get(key) != value:
            raise CorpusError("%s: the header's %s is %s, where %s is expected (PINS, and the driver's and images.py's SHA-256)" % (path, key, json.dumps(header.get(key)),
                                                                           json.dumps(value)))
    if set(header) != set(want):
        raise CorpusError("%s: the header has fields PINS does not name: %s" % (path, sorted(set(header) - set(want))))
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
        if set(record) != {"case", "sha256", "icb", "boxes", "residual"}:
            raise CorpusError("%s: %s has the fields %s, not case, sha256, icb, boxes and residual" % (where, name, sorted(record)))
        icb = record["icb"]
        if not (isinstance(icb, list) and len(icb) == 2 and all(type(v) is int and v > 0 for v in icb)):
            raise CorpusError("%s: %s: the viewport is not two positive integers" % (where, name))
        residual = record["residual"]
        if not isinstance(residual, (int, float)) or residual < 0 or residual > bound:
            raise CorpusError("%s: %s: residual %s is above the driver's bound of %s unit" % (where, name, residual, bound))
        out[name] = {"sha256": record["sha256"], "icb": icb, "boxes": _boxes("%s: %s" % (where, name), record["boxes"])}
    return out


def read_rulings(path):
    """(case, id, field) -> (verdict, reason). A verdict is 'chromium', 'firefox', or a length in 1/64 px."""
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
            if field not in FIELDS:
                raise CorpusError("%s: %s is not a field (%s)" % (where, field, ", ".join(FIELDS)))
            if verdict not in ENGINES and not re.match(r"^-?[0-9]+$", verdict):
                raise CorpusError("%s: the verdict %s is neither an engine nor a length in 1/64 px" % (where, verdict))
            if not reason.strip():
                raise CorpusError("%s: the ruling gives no reason" % where)
            key = (case, ident, field)
            if key in out:
                raise CorpusError("%s: a second ruling for %s %s %s" % (where, case, ident, field))
            out[key] = (verdict, reason)
    return out


class Corpus:
    """The validated corpus: per case, per element and field, the length layout must give, or None."""

    def __init__(self, cases, chromium, firefox, rulings):
        self.cases = cases
        self.expected = {}
        self.ruled = 0
        self.undetermined = {}
        used = set()
        for name, digest in cases.items():
            for engine, recording in (("chromium", chromium), ("firefox", firefox)):
                if name not in recording:
                    raise CorpusError("%s: %s has not recorded it (run record.py)" % (name, engine))
                if recording[name]["sha256"] != digest:
                    raise CorpusError("%s: %s recorded another version of the case's file (run record.py)" % (name, engine))
            c, f = chromium[name], firefox[name]
            if c["icb"][0] * 60 != f["icb"][0] * 64 or c["icb"][1] * 60 != f["icb"][1] * 64:
                raise CorpusError("%s: the engines' viewports differ (%s/64 against %s/60)" % (name, c["icb"], f["icb"]))
            if [b[0] for b in c["boxes"]] != [b[0] for b in f["boxes"]]:
                raise CorpusError("%s: the engines measured different elements" % name)
            values = {}
            for cb, fb in zip(c["boxes"], f["boxes"]):
                for i, field in enumerate(FIELDS):
                    cv, fv = cb[i + 1], fb[i + 1]
                    key = (name, cb[0], field)
                    if cv * 60 == fv * 64:
                        if key in rulings:
                            raise CorpusError("%s %s %s: a ruling, but the engines agree (%d/64, %d/60): remove it"
                                              % (name, cb[0], field, cv, fv))
                        values[(cb[0], field)] = cv
                        continue
                    if key not in rulings:
                        values[(cb[0], field)] = None
                        self.undetermined.setdefault(name, []).append("%s %s (%d/64, %d/60)" % (cb[0], field, cv, fv))
                        continue
                    used.add(key)
                    verdict = rulings[key][0]
                    if verdict == "chromium":
                        values[(cb[0], field)] = cv
                    elif verdict == "firefox":
                        if (fv * 64) % 60:
                            raise CorpusError("%s %s %s: ruled for Firefox's %d/60, which is no whole 1/64 px: rule a length"
                                              % (name, cb[0], field, fv))
                        values[(cb[0], field)] = fv * 64 // 60
                    else:
                        values[(cb[0], field)] = int(verdict)
                    self.ruled += 1
            self.expected[name] = ([b[0] for b in c["boxes"]], values, c["icb"])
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

    def score(self, answers):
        """{correct, wrong, refused, unanswered, undetermined}, each a sorted list of case names (and why)."""
        out = {"correct": [], "wrong": [], "refused": [], "unanswered": [], "undetermined": []}
        for name in sorted(self.cases):
            ids, values, icb = self.expected[name]
            answer = answers.get(name)
            if answer is None:
                out["unanswered"].append(name)
                continue
            if "refused" in answer:
                out["refused"].append("%s (%s)" % (name, answer["refused"]))
                continue
            got = answer["boxes"]
            if answer["icb"] != icb:
                # Laid out in another viewport: whatever it measured answers another question.
                out["wrong"].append("%s (laid out in a viewport of %s/64, not %s/64)" % (name, answer["icb"], icb))
                continue
            if [b[0] for b in got] != ids:
                out["wrong"].append("%s (measured %s, not %s)" % (name, [b[0] for b in got], ids))
                continue
            bad = []
            undecided = False
            for box in got:
                for i, field in enumerate(FIELDS):
                    want = values[(box[0], field)]
                    if want is None:
                        undecided = True
                    elif box[i + 1] != want:
                        bad.append("%s %s %d/64, not %d/64" % (box[0], field, box[i + 1], want))
            if bad:
                out["wrong"].append("%s (%s)" % (name, "; ".join(bad)))
            elif undecided:
                out["undetermined"].append(name)
            else:
                out["correct"].append(name)
        return out


def read_answers(path):
    """Layout's answers: a `#{"unit": 64}` header, then {case, icb, boxes} or {case, refused} a line."""
    with open(path, encoding="utf-8") as handle:
        lines = [line.rstrip("\n") for line in handle if line.strip()]
    if not lines or not lines[0].startswith("#") or json.loads(lines[0][1:]) != {"unit": LAYOUT_UNIT}:
        raise CorpusError("%s: the first line is not #{\"unit\": 64}" % path)
    out = {}
    for number, line in enumerate(lines[1:], 2):
        where = "%s:%d" % (path, number)
        record = json.loads(line)
        name = record.get("case")
        if name in out:
            raise CorpusError("%s: %s answered twice" % (where, name))
        if set(record) == {"case", "refused"} and isinstance(record["refused"], str) and record["refused"]:
            out[name] = record
        elif set(record) == {"case", "icb", "boxes"}:
            icb = record["icb"]
            if not (isinstance(icb, list) and len(icb) == 2 and all(type(v) is int and v > 0 for v in icb)):
                raise CorpusError("%s: %s: the viewport is not two positive integers" % (where, name))
            out[name] = {"icb": icb, "boxes": _boxes("%s: %s" % (where, name), record["boxes"])}
        else:
            raise CorpusError("%s: an answer is {case, icb, boxes} or {case, refused}" % where)
    return out


def load(root=HERE):
    pins = read_pins(os.path.join(root, "PINS"))
    cases = read_cases(os.path.join(root, "cases"))
    recorded = os.path.join(root, "recorded")
    driver = sha256(os.path.join(root, "geometry_driver.mjs"))
    images = sha256(os.path.join(root, "images.py"))
    chromium = read_recording(os.path.join(recorded, "chromium.jsonl"), "chromium", pins, driver, images)
    firefox = read_recording(os.path.join(recorded, "firefox.jsonl"), "firefox", pins, driver, images)
    rulings = read_rulings(os.path.join(root, "rulings.tsv"))
    return Corpus(cases, chromium, firefox, rulings)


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

CASE = ('<!doctype html>\n<meta name="spec" content="css2 §10.3.3">\n<meta name="assert" content="%s">\n'
        '<link rel="stylesheet" href="/fonts/ahem.css">\n<div id="a">X</div><div id="b"></div>\n')
PINS = ("image\tref@sha256:00\tsha256:11\nchromium\t1.0\nfirefox\t2.0\nfont\tAhem.ttf\taa\n")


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
    texts = {"one": CASE % "first", "two": CASE % "second"}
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
    for engine, (unit, _) in ENGINES.items():
        header = {"engine": engine, "browser": "1.0" if engine == "chromium" else "2.0", "unit": unit,
                  "image": "ref@sha256:00", "image_id": "sha256:11", "fonts": {"Ahem.ttf": "aa"}, "driver": driver,
                  "images": images}
        icb = [1280 * unit, 800 * unit]
        rows = []
        for name in ("one", "two"):
            row = {"case": name, "sha256": digests[name], "icb": list(icb), "boxes": json.loads(json.dumps(boxes[engine][name])),
                   "residual": 0}
            rows.append(row)
        if engine == "firefox":
            if plant == "unrecorded":
                rows = rows[:1]
            if plant == "converted":
                rows[0]["boxes"][0][3] = 19200  # Chromium's integer written as Firefox's: a conversion, not a recording
            if plant == "fraction":
                rows[0]["boxes"][0][3] = 18000.5
            if plant == "residual":
                rows[0]["residual"] = 0.2
            if plant == "other-elements":
                rows[1]["boxes"][1][0] = "c"
            if plant == "viewport":
                rows[0]["icb"] = [1280 * 64, 800 * 64]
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
    with open(os.path.join(root, "rulings.tsv"), "w") as handle:
        handle.write("".join(r + "\n" for r in rulings))


PERFECT = {"one": {"icb": [81920, 51200], "boxes": [["a", 640, 0, 19200, 1280], ["b", 0, 1280, 6400, 0]]},
           "two": {"icb": [81920, 51200], "boxes": [["a", 0, 0, 6419, 1280], ["b", 0, 1280, 6400, 0]]}}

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
    "unit": "the header's unit",
    "unsorted": "out of order",
    "stale-recording": "there is no such case",
    "ruling-on-agreement": "the engines agree",
    "ruling-unknown": "the case does not measure",
    "ruling-no-reason": "gives no reason",
    "ruling-firefox-fraction": "no whole 1/64 px",
}


SCORING_PLANTS = 9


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
            scored = corpus.score(PERFECT)
            if scored["correct"] != ["one", "two"] or corpus.undetermined or corpus.ruled != 1:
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

        # A disagreement no ruling decides keeps its case out of the numerator, even with an answer that matches one engine.
        try:
            scored = load(fixture("no-ruling")).score(PERFECT)
            if scored["correct"] != ["one"] or scored["undetermined"] != ["two"]:
                failures.append("no-ruling: scored %s" % scored)
        except CorpusError as error:
            failures.append("no-ruling: refused: %s" % error)
        # A converted value: Firefox's recording with Chromium's integer is a disagreement, not an agreement.
        try:
            converted = load(fixture("converted"))
            if "one" not in converted.undetermined:
                failures.append("converted: a Chromium integer in Firefox's recording was taken as agreement")
        except CorpusError as error:
            failures.append("converted: refused: %s" % error)

        if corpus is not None:
            def answers_with(change):
                out = json.loads(json.dumps(PERFECT))
                change(out)
                return out

            plants = {
                "one unit off": (lambda a: a["one"]["boxes"][0].__setitem__(3, 19201), "wrong"),
                "a field moved": (lambda a: a["two"]["boxes"][1].__setitem__(2, 1281), "wrong"),
                "an element missing": (lambda a: a["one"]["boxes"].pop(), "wrong"),
                "an element extra": (lambda a: a["one"]["boxes"].append(["c", 0, 0, 0, 0]), "wrong"),
                "Firefox's integer": (lambda a: a["one"]["boxes"][0].__setitem__(3, 18000), "wrong"),
                "a ruled value one unit off": (lambda a: a["two"]["boxes"][0].__setitem__(3, 6419 + 1), "wrong"),
                "refused": (lambda a: a.__setitem__("two", {"refused": "no formatting context"}), "refused"),
                "unanswered": (lambda a: a.pop("two"), "unanswered"),
                "another viewport": (lambda a: a["one"].__setitem__("icb", [1000 * 64, 800 * 64]), "wrong"),
            }
            if len(plants) != SCORING_PLANTS:
                failures.append("the self-test plants %d scoring mistakes, not the %d it reports" % (len(plants), SCORING_PLANTS))
            for label, (change, kind) in plants.items():
                scored = corpus.score(answers_with(change))
                if len(scored["correct"]) != 1 or len(scored[kind]) != 1:
                    failures.append("%s: scored %s" % (label, scored))
    return failures


def main(argv):
    if len(argv) < 2 or argv[1] not in ("check", "score", "selftest"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    command = argv[1]
    try:
        if command in ("check", "selftest"):
            failures = selftest()
            for failure in failures:
                print("corpus self-test: %s" % failure, file=sys.stderr)
            if failures:
                print("corpus self-test: FAILED (%d)" % len(failures), file=sys.stderr)
                return 1
            print("corpus self-test: %d planted defects and %d scoring mistakes caught, control accepted"
                  % (len(REFUSED) + 2, SCORING_PLANTS))
            if command == "selftest":
                return 0
        corpus = load()
        if command == "check":
            print("corpus: %d cases recorded in both engines; %d values ruled; %d cases with an undetermined value"
                  % (len(corpus.cases), corpus.ruled, len(corpus.undetermined)))
            for name, values in sorted(corpus.undetermined.items()):
                print("  undetermined: %s: %s" % (name, "; ".join(values)))
            answers_path = None
            if len(argv) == 4 and argv[2] == "--answers":
                answers_path = argv[3]
            elif len(argv) != 2:
                print("usage: corpus.py check [--answers FILE]", file=sys.stderr)
                return 2
            if answers_path is None:
                report(corpus, corpus.score({}))
                return 0
            scored = corpus.score(read_answers(answers_path))
            report(corpus, scored)
            if scored["wrong"]:
                print("corpus: FAILED: %d wrong answers" % len(scored["wrong"]), file=sys.stderr)
                return 1
            return 0
        if len(argv) != 3:
            print("usage: corpus.py score ANSWERS", file=sys.stderr)
            return 2
        report(corpus, corpus.score(read_answers(argv[2])))
        return 0
    except CorpusError as error:
        print("corpus: %s" % error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
