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
"""Turn web-platform-tests pages that measure boxes by script into documents without scripts, with the rectangles both
pinned browsers give them, so that layout can be held to those pages without running a script.

Usage:
  capture.py record --wpt DIR [--out DIR] [--under DIR]... [PAGE...]
                             capture the pages (default: every testharness page under mathml/), in both browsers
  capture.py verify --wpt DIR [--out DIR]
                             measure the captured documents again, in both browsers: fails on any value that differs
  capture.py check [--out DIR]
                             the self-test, and whether the files under --out agree with each other. No browser
  capture.py score [--out DIR] [--update] ANSWERS FONTS FONTS_DIR IMAGES
                             lay every captured document out with the program ANSWERS (answers.c) and compare it with
                             both browsers: fails unless each stands as expected.tsv says
  capture.py selftest        the self-test only

DIR of --wpt is a checkout of web-platform-tests at the commit in tools/wpt/COMMIT. The browser image must be the one PINS
names, by image ID. The container engine is $GHOTI_CONTAINER_ENGINE (default docker), run with no network; inside the
browser image itself, set it to `none` and the driver is run directly.

A page is run in each browser until its harness is done, whatever its tests say. The document it leaves is saved without
scripts, with an `id` on every element of the body, and the border box of each is read (capture_driver.mjs). Then the saved
document is loaded alone and measured again. It is kept only if

  - the page's script read a box, and the page needs no input from outside (testdriver.js),
  - both browsers left the same document, of at most MAX_ELEMENTS elements,
  - every font it loaded is pinned by hash in tools/math-fonts/FONTS or tools/fonts/FONTS,
  - every value is a whole number of the browser's units, and
  - the document alone is laid out, in each browser, exactly as the page was.

Every other page is dropped, and index.tsv gives its reason, so that none is lost in silence. --out (default
tools/corpus/captured) then holds <name>.html for each kept page, index.tsv, and <engine>.jsonl: a header, and for each
document its SHA-256 and its rectangles as integers, in 1/64 px for Chromium and 1/60 px for Firefox.

expected.tsv says how layout stands to each document: its name, a state, and why. The states are `equal` (to both
browsers), `chromium` or `firefox` (to that one alone), `neither`, and `refused` (its reason is the refusal, word for
word). All but `equal` need a reason. --update writes the states found, keeps the reason of a document whose state is what it
was, and leaves `?` for the others, which fails until someone writes why. A browser is compared at each element's
border box, in its own units.
"""

import argparse
import html
import json
import os
import re
import subprocess
import sys
import tempfile

import corpus

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CONTAINER = os.environ.get("GHOTI_CONTAINER_ENGINE", "docker")
MAX_ELEMENTS = 600
# What each browser of the image sets text in when it has no font of the name, which most of these pages leave it to.
UNNAMED = {"chromium": "LiberationSerif-Regular.ttf", "firefox": "LiberationMono-Regular.ttf"}
FAR = 1 << 14  # px; beyond it Firefox's float32 values no longer tell its units apart
NOTICE = "<!-- Captured by tools/corpus/capture.py from web-platform-tests/wpt, %s: 3-Clause BSD (wpt LICENSE.md). -->"


class CaptureError(Exception):
    pass


def whole(value, engine):
    """`value` px as an integer of the engine's units, or None when it is not one."""
    unit, slack = corpus.ENGINES[engine]
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not abs(value) <= FAR:
        return None
    n = round(value * unit)
    # Chromium's units are exact in binary. Sums of them come through float32, as Firefox's values do.
    return n if abs(value * unit - n) <= max(slack, 1 / 1024) else None


def rectangles(boxes, engine):
    """[[id, x, y, width, height]] in the engine's units; CaptureError naming the first value that is not whole."""
    out = []
    for name, *values in boxes:
        row = [whole(v, engine) for v in values]
        if None in row:
            raise CaptureError("%s: %s of #%s is not a whole number of units: %r"
                               % (engine, corpus.FIELDS[row.index(None)], name, values[row.index(None)]))
        out.append([name] + row)
    return out


def difference(a, b):
    """The first difference of two lists of rectangles, in words, or None."""
    if [r[0] for r in a] != [r[0] for r in b]:
        return "the elements differ"
    for x, y in zip(a, b):
        for field, v, w in zip(corpus.FIELDS, x[1:], y[1:]):
            if v != w:
                return "%s of #%s is %d and then %d units" % (field, x[0], v, w)
    return None


def name_of(page):
    return re.sub(r"[^a-z0-9]+", "-", re.sub(r"^mathml/(presentation-markup/|relations/)?|\.html$", "", page).lower()).strip("-")


def document(page, answer):
    """The document saved for a page: its serialization, with the metadata a corpus case has."""
    text = answer["html"]
    spec = "; ".join("%s #%s" % (m.group(1), m.group(2)) for m in
                     (re.search(r"([a-z0-9.-]+)/?#(.+)$", h or "") for h in answer["help"]) if m) or "mathml-core"
    spec = spec.replace("w3c.github.io/", "")
    head = '<meta name="spec" content="%s">\n' % html.escape(spec)
    if not re.search(r'<meta\s[^>]*name="assert"', text):
        head += '<meta name="assert" content="%s">\n' % html.escape(answer["title"] or page)
    head += '<link rel="stylesheet" href="/fonts/ahem.css">\n'
    if text.count("<head>") != 1:
        raise CaptureError("its head cannot be found")
    text = "\n".join(line.rstrip() for line in text.replace("<head>", "<head>\n" + head).splitlines())
    return "<!DOCTYPE html>\n%s\n%s\n" % (NOTICE % page, text)


def pinned_fonts():
    """The path in web-platform-tests -> SHA-256, for every font from there that is pinned."""
    out = {}
    for path in ("tools/math-fonts/FONTS", "tools/fonts/FONTS"):
        with open(os.path.join(ROOT, path), encoding="utf-8") as handle:
            for line in handle:
                fields = line.rstrip("\n").split("\t")
                if line.startswith("#") or len(fields) < 4:
                    continue
                source = next(f for f in fields if re.match(r"(wpt|repo|https|tar):", f))
                if source.startswith("wpt:"):
                    out["/" + source[4:]] = next(f for f in fields if re.fullmatch(r"[0-9a-f]{64}", f))
    return out


def judge(page, answers, pins, hashes):
    """(document, {engine: rectangles}) of a page from both browsers' answers; CaptureError with the reason to drop it."""
    engines = sorted(corpus.ENGINES)
    for engine in engines:
        if "drop" in answers[engine]:
            raise CaptureError(answers[engine]["drop"] if answers[engine]["drop"].startswith(("measures", "in quirks", "has "))
                               else "%s: %s" % (engine, answers[engine]["drop"]))
    documents = [document(page, answers[engine]) for engine in engines]
    if documents[0] != documents[1]:
        at = next((i for i, (a, b) in enumerate(zip(*documents)) if a != b), min(map(len, documents)))
        raise CaptureError("the browsers leave different documents: %s" % ", ".join(
            "%s %r" % (engine, d[max(at - 30, 0):at + 30]) for engine, d in zip(engines, documents)))
    if len(answers[engines[0]]["boxes"]) > MAX_ELEMENTS:
        raise CaptureError("more than %d elements" % MAX_ELEMENTS)
    for engine in engines:
        if answers[engine]["failed"]:
            raise CaptureError("%s: the font %s does not load" % (engine, answers[engine]["failed"][0]))
        for font in answers[engine]["fonts"]:
            if font not in pins:
                raise CaptureError("the font %s is not pinned" % font)
            if hashes(font) != pins[font]:
                raise CaptureError("the font %s is not the pinned one" % font)
    return documents[0], {engine: rectangles(answers[engine]["boxes"], engine) for engine in engines}


def drive(engine, mode, wpt, names, pins, docs=None):
    """The driver's answers, by name, after checking which browser gave them."""
    driver = ["node", os.path.join(HERE, "capture_driver.mjs"), engine, mode, wpt] + ([docs] if docs else [])
    if CONTAINER != "none":
        import record
        argv = [CONTAINER, "run", "--rm", "-i", "--network", "none", "--volume", "%s:/corpus:ro" % HERE, "--volume", "%s:/wpt:ro" % wpt]
        argv += ["--volume", "%s:/docs:ro" % docs] if docs else []
        driver = argv + [record.image_to_run(pins), "node", "/corpus/capture_driver.mjs", engine, mode, "/wpt"] + (["/docs"] if docs else [])
    done = subprocess.run(driver, input="".join(json.dumps(n) + "\n" for n in names), capture_output=True, text=True, timeout=7200)
    lines = done.stdout.splitlines()
    if done.returncode != 0 or not lines:
        raise CaptureError("%s: the driver exited %d: %s" % (engine, done.returncode, done.stderr.strip()[-500:]))
    if json.loads(lines[0][1:]) != {"engine": engine, "browser": pins[engine]}:
        raise CaptureError("%s: the driver ran %s, and PINS says %s" % (engine, lines[0][1:], pins[engine]))
    answers = {a["name"]: a for a in map(json.loads, lines[1:])}
    if sorted(answers) != sorted(names):
        raise CaptureError("%s: the driver answered %d of %d" % (engine, len(answers), len(names)))
    return answers


def remeasured(name, engine, answer, want):
    """Hold a second measurement to the first; CaptureError with the difference."""
    if "drop" in answer:
        raise CaptureError("%s: %s" % (engine, answer["drop"]))
    why = difference(want, rectangles(answer["boxes"], engine))
    if why:
        raise CaptureError("%s: alone, the document is laid out otherwise: %s" % (engine, why))


def find_pages(wpt, under):
    pages, driven = [], []
    for top in under:
        for directory, _, files in os.walk(os.path.join(wpt, top)):
            for entry in files:
                path = os.path.join(directory, entry)
                if not entry.endswith((".html", ".xhtml")):
                    continue
                with open(path, encoding="utf-8") as handle:
                    text = handle.read()
                if "/resources/testharness.js" in text:
                    (driven if "/resources/testdriver.js" in text else pages).append(os.path.relpath(path, wpt))
    return sorted(pages), sorted(driven)


def wpt_commit():
    with open(os.path.join(ROOT, "tools", "wpt", "COMMIT"), encoding="utf-8") as handle:
        return handle.read().strip()


def check_checkout(wpt):
    marker = os.path.join(wpt, "COMMIT")  # of a copy without its history
    got = "no commit"
    if os.path.exists(os.path.join(wpt, ".git")):
        got = subprocess.run(["git", "-C", wpt, "rev-parse", "HEAD"], capture_output=True, text=True, check=False).stdout.strip()
    elif os.path.isfile(marker):
        with open(marker, encoding="utf-8") as handle:
            got = handle.read().strip()
    if got != wpt_commit():
        raise CaptureError("%s is at %s, and tools/wpt/COMMIT is %s" % (wpt, got or "no commit", wpt_commit()))


def header(engine, pins):
    return {"engine": engine, "browser": pins[engine], "unit": corpus.ENGINES[engine][0], "image_id": pins["image_id"], "wpt": wpt_commit(),
            "driver": corpus.sha256(os.path.join(HERE, "capture_driver.mjs"))}


def record_pages(wpt, out, pages, driven, pins):
    engines = sorted(corpus.ENGINES)
    names = {}
    for page in pages:
        if names.setdefault(name_of(page), page) != page:
            raise CaptureError("%s and %s have one name" % (page, names[name_of(page)]))
    rows = [(p, "-", "dropped", "needs testdriver.js") for p in driven]
    answers = {engine: drive(engine, "capture", wpt, pages, pins) for engine in engines}
    fonts = pinned_fonts()
    kept = {}
    for page in pages:
        try:
            kept[page] = judge(page, {e: answers[e][page] for e in engines}, fonts, lambda f: corpus.sha256(os.path.join(wpt, f[1:])))
        except CaptureError as why:
            rows.append((page, "-", "dropped", str(why)))
    with tempfile.TemporaryDirectory(prefix="captured.") as docs:
        os.chmod(docs, 0o755)
        for page, (text, _) in kept.items():
            with open(os.path.join(docs, name_of(page) + ".html"), "w", encoding="utf-8") as handle:
                handle.write(text)
        again = {engine: drive(engine, "measure", wpt, [name_of(p) for p in kept], pins, docs) for engine in engines}
    for page in list(kept):
        try:
            for engine in engines:
                remeasured(name_of(page), engine, again[engine][name_of(page)], kept[page][1][engine])
        except CaptureError as why:
            del kept[page]
            rows.append((page, "-", "dropped", str(why)))
            continue
        passed = " ".join("%s %d/%d" % (e, *answers[e][page]["results"]) for e in engines)
        rows.append((page, name_of(page), "kept", passed))
    os.makedirs(out, exist_ok=True)
    for entry in os.listdir(out):
        if entry.endswith(".html"):
            os.unlink(os.path.join(out, entry))
    for page, (text, _) in kept.items():
        with open(os.path.join(out, name_of(page) + ".html"), "w", encoding="utf-8") as handle:
            handle.write(text)
    for engine in engines:
        with open(os.path.join(out, engine + ".jsonl"), "w", encoding="utf-8") as handle:
            handle.write("#" + json.dumps(header(engine, pins), sort_keys=True) + "\n")
            for page in sorted(kept, key=name_of):
                handle.write(json.dumps({"case": name_of(page), "sha256": corpus.sha256(os.path.join(out, name_of(page) + ".html")),
                                         "boxes": kept[page][1][engine]}, separators=(",", ":")) + "\n")
    with open(os.path.join(out, "index.tsv"), "w", encoding="utf-8") as handle:
        handle.write("# Every testharness page capture.py was given: the page, its document here, kept or dropped, and the reason\n"
                     "# it was dropped or how many of its own tests each browser passes.\n")
        for row in sorted(rows):
            handle.write("\t".join(field.replace("\t", " ").replace("\n", " ") for field in row) + "\n")
    print("capture: %d pages, %d kept, %d dropped" % (len(rows), len(kept), len(rows) - len(kept)))


def read_captured(out, pins):
    """{engine: {name: rectangles}}, after checking that the files agree with each other."""
    with open(os.path.join(out, "index.tsv"), encoding="utf-8") as handle:
        rows = [line.rstrip("\n").split("\t") for line in handle if not line.startswith("#")]
    for row in rows:
        if len(row) != 4 or row[2] not in ("kept", "dropped") or not row[3]:
            raise CaptureError("index.tsv: not a page, a name, kept or dropped, and a reason: %r" % row)
    names = sorted(r[1] for r in rows if r[2] == "kept")
    files = sorted(e[:-5] for e in os.listdir(out) if e.endswith(".html"))
    if names != files:
        raise CaptureError("index.tsv keeps %d documents and there are %d: %s"
                           % (len(names), len(files), " ".join(sorted(set(names) ^ set(files))[:5])))
    found = {}
    for engine in sorted(corpus.ENGINES):
        with open(os.path.join(out, engine + ".jsonl"), encoding="utf-8") as handle:
            first, *lines = handle.read().splitlines()
        if json.loads(first[1:]) != header(engine, pins):
            raise CaptureError("%s.jsonl: recorded by other browsers, another driver or another commit: record it again" % engine)
        found[engine] = {}
        for line in lines:
            row = json.loads(line)
            if corpus.sha256(os.path.join(out, row["case"] + ".html")) != row["sha256"]:
                raise CaptureError("%s.jsonl: %s was recorded from another version of its file" % (engine, row["case"]))
            if any(type(v) is not int for box in row["boxes"] for v in box[1:]):
                raise CaptureError("%s.jsonl: %s has a value that is not an integer" % (engine, row["case"]))
            found[engine][row["case"]] = row["boxes"]
        if sorted(found[engine]) != names:
            raise CaptureError("%s.jsonl: not the documents index.tsv keeps" % engine)
    ids = [{n: [b[0] for b in boxes] for n, boxes in found[e].items()} for e in found]
    if ids[0] != ids[1]:
        raise CaptureError("the two browsers' elements differ")
    for name in names:
        with open(os.path.join(out, name + ".html"), encoding="utf-8") as handle:
            if re.search(r"<script|\son[a-z]+=", handle.read(), re.I):
                raise CaptureError("%s.html runs a script" % name)
    return found


def verify(wpt, out, pins):
    wrong = []
    for engine, cases in read_captured(out, pins).items():
        for name, answer in drive(engine, "measure", wpt, sorted(cases), pins, out).items():
            try:
                remeasured(name, engine, answer, cases[name])
            except CaptureError as why:
                wrong.append("%s: %s" % (name, why))
        print("capture: %s: %d documents measured again" % (engine, len(cases)))
    if wrong:
        raise CaptureError("%d documents are not laid out as recorded:\n  %s" % (len(wrong), "\n  ".join(wrong[:20])))


SVG = "<svg"


def stand(answer, found, name):
    """(state, reason or None) of one document's answer against both browsers' rectangles of it."""
    if "refused" in answer:
        return "refused", answer["refused"]
    equal = {}
    for engine in corpus.ENGINES:
        got = [list(b) for b in answer[engine]["boxes"]]
        want = found[engine][name]
        if [b[0] for b in got] != [b[0] for b in want]:
            raise CaptureError("%s: layout answered other elements than the browsers" % name)
        match = (lambda a, b: a == b) if engine == "chromium" else corpus.is_firefox
        equal[engine] = all(match(v, w) for g, b in zip(got, want) for v, w in zip(g[1:], b[1:]))
    if all(equal.values()):
        return "equal", None
    return next((e for e in sorted(equal) if equal[e]), "neither"), None


def read_expected(path):
    """{name: (state, reason)} of expected.tsv."""
    out = {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            if line.startswith("#"):
                continue
            row = line.rstrip("\n").split("\t")
            if len(row) != 3 or row[1] not in ("equal", "chromium", "firefox", "neither", "refused") or row[0] in out:
                raise CaptureError("expected.tsv: not a name, a state and a reason, once each: %r" % row)
            if (row[1] == "equal") != (row[2] == "-") or row[2] == "?":
                raise CaptureError("expected.tsv: %s is `%s` and gives %s" % (row[0], row[1], "no reason" if row[2] in "-?" else "a reason"))
            out[row[0]] = (row[1], row[2])
    return out


def compare_states(stands, expected):
    """What differs between the states found and those expected, in words."""
    out = ["%s: expected.tsv does not have it" % n for n in sorted(set(stands) - set(expected))]
    out += ["%s: expected.tsv has it, and no such document is captured" % n for n in sorted(set(expected) - set(stands))]
    for name in sorted(set(stands) & set(expected)):
        state, reason = stands[name]
        if state != expected[name][0] or (state == "refused" and reason != expected[name][1]):
            out.append("%s: is %s%s, where expected.tsv says %s%s" % (name, state, " (%s)" % reason if reason else "", expected[name][0],
                                                                    " (%s)" % expected[name][1] if expected[name][0] == "refused" else ""))
    return out


def score(out, pins, program, fonts, fonts_dir, images, update):
    found = read_captured(out, pins)
    path = os.path.join(out, "expected.tsv")
    rows = {}
    with tempfile.TemporaryDirectory(prefix="capture-score.") as work:
        for engine in sorted(corpus.ENGINES):
            answers, table = os.path.join(work, "answers.jsonl"), os.path.join(work, "FONTS")
            with open(fonts, encoding="utf-8") as given, open(table, "w", encoding="utf-8") as handle:
                handle.write(given.read() + "math/%s\t*\t-\n" % UNNAMED[engine])
            corpus.answer(os.path.abspath(program), table, fonts_dir, images, answers, [], root=HERE, folder=os.path.abspath(out), engine=engine)
            with open(answers, encoding="utf-8") as handle:
                for row in (json.loads(line) for line in handle if not line.startswith("#")):
                    rows.setdefault(row["case"], {}).update(row)
    for name, row in rows.items():
        with open(os.path.join(out, name + ".html"), encoding="utf-8") as handle:
            if SVG in handle.read():
                # answers.c draws no picture, so that it lays one out as if it were text: a painter's to size.
                row["refused"] = row.get("refused") or "an inline svg, whose content is laid out by who draws it (-)"
    stands = {name: stand(row, found, name) for name, row in rows.items()}
    if sorted(stands) != sorted(found["chromium"]):
        raise CaptureError("layout did not answer every document once")
    if update:
        old = {}
        if os.path.exists(path):
            with open(path, encoding="utf-8") as handle:
                old = {r[0]: r[1:] for r in (line.rstrip("\n").split("\t") for line in handle if not line.startswith("#"))}
        with open(path, "w", encoding="utf-8") as handle:
            handle.write("# How layout stands to each captured document (capture.py score): name, state, why.\n")
            for name in sorted(stands):
                state, reason = stands[name]
                kept = old.get(name, ["", "?"])
                handle.write("%s\t%s\t%s\n" % (name, state, "-" if state == "equal" else reason or (kept[1] if kept[0] == state else "?")))
    wrong = compare_states(stands, read_expected(path))
    if wrong:
        raise CaptureError("%d documents do not stand as expected.tsv says:\n  %s" % (len(wrong), "\n  ".join(wrong)))
    tally = {s: sum(1 for v in stands.values() if v[0] == s) for s in ("equal", "chromium", "firefox", "neither", "refused")}
    print("capture: %d documents laid out: %s" % (len(stands), ", ".join("%d %s" % (n, s) for s, n in tally.items())))


def selftest():
    """Plant each defect in a sound answer, and expect its own message."""
    def answer(**changes):
        a = {"html": "<html><head><title>t</title></head><body id=\"c1\"><math id=\"c2\"></math></body></html>", "title": "t",
             "help": ["https://w3c.github.io/mathml-core/#fractions-mfrac"], "boxes": [["c1", 8, 8, 100, 20.5], ["c2", 8, 8, 0, 0]],
             "fonts": ["/fonts/math/a.woff"], "failed": [], "results": [1, 1]}
        a.update(changes)
        return a

    def judged(chromium=None, firefox=None, pins=None, digest="aa"):
        both = {"chromium": chromium or answer(), "firefox": firefox or answer()}
        return judge("mathml/x.html", both, {"/fonts/math/a.woff": "aa"} if pins is None else pins, lambda f: digest)

    text, found = judged()
    if found["chromium"][0] != ["c1", 512, 512, 6400, 1312] or found["firefox"][0] != ["c1", 480, 480, 6000, 1230]:
        raise CaptureError("self-test: the units are wrong: %r" % found)
    for part in ('content="mathml-core #fractions-mfrac"', 'name="assert" content="t"', "/fonts/ahem.css", "3-Clause BSD"):
        if part not in text:
            raise CaptureError("self-test: the document lacks %s" % part)
    moved = [["c1", 8, 8, 100, 20.5], ["c2", 8, 8 + 1 / 64, 0, 0]]
    want = found["chromium"]
    far = answer(boxes=[["c1", 8, 8, 100, 20.5], ["c2", 8, 1e6, 0, 0]])
    plants = {
        "measures no box": lambda: judged(chromium={"drop": "measures no box"}),
        "chromium: the harness did not complete": lambda: judged(chromium={"drop": "the harness did not complete"}),
        "leave different documents": lambda: judged(firefox=answer(html=answer()["html"].replace("c2\"></math>", "c2\">x</math>"))),
        "more than": lambda: judged(*[answer(boxes=[["c%d" % i, 0, 0, 0, 0] for i in range(MAX_ELEMENTS + 1)])] * 2),
        "does not load": lambda: judged(firefox=answer(failed=["f"])),
        "is not pinned": lambda: judged(pins={}),
        "is not the pinned one": lambda: judged(digest="bb"),
        "chromium: x of #c1 is not a whole": lambda: judged(chromium=answer(boxes=[["c1", 8.004, 8, 100, 20.5]])),
        "firefox: y of #c2 is not a whole": lambda: judged(firefox=far),
        "its head cannot be found": lambda: judged(*[answer(html="<html><body></body></html>")] * 2),
        "y of #c2 is 512 and then 513": lambda: remeasured("x", "chromium", answer(boxes=moved), want),
        "the elements differ": lambda: remeasured("x", "chromium", answer(boxes=moved[:1]), want),
        "the browser failed": lambda: remeasured("x", "chromium", {"drop": "the browser failed"}, want),
    }
    remeasured("x", "chromium", answer(), want)
    with tempfile.TemporaryDirectory(prefix="capture-selftest.") as out:
        pins = {"chromium": "1.0", "firefox": "2.0", "image_id": "sha256:11"}

        def files(**plant):
            with open(os.path.join(out, "x.html"), "w", encoding="utf-8") as handle:
                handle.write(plant.get("text", text))
            digest = plant.get("digest", corpus.sha256(os.path.join(out, "x.html")))
            with open(os.path.join(out, "index.tsv"), "w", encoding="utf-8") as handle:
                handle.write("mathml/x.html\tx\t%s\n" % plant.get("row", "kept\tchromium 1/1 firefox 1/1"))
            for engine in corpus.ENGINES:
                boxes = plant.get(engine, found[engine])
                with open(os.path.join(out, engine + ".jsonl"), "w", encoding="utf-8") as handle:
                    head = dict(header(engine, pins), **plant.get("header", {}))
                    handle.write("#" + json.dumps(head) + "\n" + json.dumps({"case": "x", "sha256": digest, "boxes": boxes}) + "\n")
            read_captured(out, pins)

        files()
        plants.update({
            "runs a script": lambda: files(text=text.replace("</body>", "<script>1</script></body>")),
            "another version of its file": lambda: files(digest="00"),
            "index.tsv keeps 0 documents": lambda: files(row="dropped\tno reason"),
            "index.tsv: not a page": lambda: files(row="kept"),
            "recorded by other browsers": lambda: files(header={"browser": "0"}),
            "is not an integer": lambda: files(chromium=[["c1", 1.5, 0, 0, 0]]),
            "browsers' elements differ": lambda: files(firefox=found["firefox"][:1]),
        })
        boxes = {e: {"x": [["a", 64, 0, 64, 0] if e == "chromium" else ["a", 60, 0, 60, 0]]} for e in corpus.ENGINES}
        layout = lambda c, f: {"chromium": {"boxes": [["a", c, 0, 64, 0]]}, "firefox": {"boxes": [["a", f, 0, 64, 0]]}}
        for state, given in (("equal", layout(64, 64)), ("chromium", layout(64, 65)), ("firefox", layout(65, 64)), ("neither", layout(65, 65)),
                            ("refused", {"refused": "a table (7.B7)"})):
            if stand(given, boxes, "x")[0] != state:
                raise CaptureError("self-test: a document that is %s was found to be %s" % (state, stand(given, boxes, "x")[0]))

        def states(line, now=("equal", None)):
            with open(os.path.join(out, "expected.tsv"), "w", encoding="utf-8") as handle:
                handle.write(line)
            wrong = compare_states({"x": now}, read_expected(os.path.join(out, "expected.tsv")))
            if wrong:
                raise CaptureError(wrong[0])

        states("x\tequal\t-\n")
        states("x\trefused\ta table (7.B7)\n", ("refused", "a table (7.B7)"))
        plants.update({
            "layout answered other elements": lambda: stand({e: {"boxes": []} for e in corpus.ENGINES}, boxes, "x"),
            "gives no reason": lambda: states("x\tneither\t?\n", ("neither", None)),
            "not a name, a state": lambda: states("x\tgood\t-\n"),
            "is neither, where expected.tsv says equal": lambda: states("x\tequal\t-\n", ("neither", None)),
            "says refused (a table (7.B7))": lambda: states("x\trefused\ta table (7.B7)\n", ("refused", "a page (7.P1)")),
            "does not have it": lambda: states(""),
            "no such document": lambda: states("x\tequal\t-\ny\tequal\t-\n"),
        })
        for message, plant in plants.items():
            try:
                plant()
            except CaptureError as error:
                if message not in str(error):
                    raise CaptureError("self-test: planted %r and got: %s" % (message, error))
            else:
                raise CaptureError("self-test: planted %r and nothing failed" % message)
    print("capture: self-test: %d planted defects, each caught by its own message" % len(plants))


def main():
    parser = argparse.ArgumentParser(description="Capture web-platform-tests pages as documents without scripts.")
    parser.add_argument("command", choices=("record", "verify", "check", "score", "selftest"))
    parser.add_argument("--wpt", help="a checkout of web-platform-tests at tools/wpt/COMMIT")
    parser.add_argument("--out", default=os.path.join(HERE, "captured"))
    parser.add_argument("--under", action="append", help="a directory of the checkout (default: mathml)")
    parser.add_argument("--update", action="store_true", help="write the states `score` finds")
    parser.add_argument("pages", nargs="*")
    args = parser.parse_args()
    if args.command in ("record", "verify") and not args.wpt:
        parser.error("%s needs --wpt" % args.command)
    try:
        out = os.path.abspath(args.out)
        if args.command in ("check", "selftest"):
            selftest()
        if args.command == "selftest":
            return 0
        pins = corpus.read_pins(os.path.join(HERE, "PINS"))
        if args.command == "check":
            found = read_captured(out, pins)
            print("capture: %d documents, %d rectangles a browser" % (len(found["chromium"]), sum(map(len, found["chromium"].values()))))
            return 0
        if args.command == "score":
            if len(args.pages) != 4:
                parser.error("score needs ANSWERS FONTS FONTS_DIR IMAGES")
            score(out, pins, *args.pages, args.update)
            return 0
        wpt = os.path.abspath(args.wpt)
        check_checkout(wpt)
        if args.command == "verify":
            verify(wpt, out, pins)
        else:
            pages, driven = (sorted(args.pages), []) if args.pages else find_pages(wpt, args.under or ["mathml"])
            record_pages(wpt, out, pages, driven, pins)
    except (CaptureError, corpus.CorpusError, OSError) as error:
        print("capture: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
