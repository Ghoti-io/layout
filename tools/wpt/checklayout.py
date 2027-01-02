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
"""Score layout on the web-platform-tests pages that carry their own expectations (check-layout-th.js).

Such a page calls checkLayout(SELECTOR) and states what each element's CSSOM View values are in `data-expected-*` and
`data-offset-*` attributes, so no browser is needed. Each page is laid out by the corpus's answers program (its
--check-layout mode) in an 800 by 600 px viewport with Chromium's scrollbars, and its assertions are judged as
resources/check-layout-th.js judges them: a length within 1 of the expected value, the display, padding and margin
texts exactly. It reports a score and sets no threshold. A page that cannot be run here stays in the denominator,
under its cause.

    checklayout.py score --answers PROGRAM --fonts DIR [--root third_party/wpt] [--out FILE] [--jobs N] [PATH...]
    checklayout.py selftest --answers PROGRAM --fonts DIR

The causes: `pass`; `fail` (an assertion is not met); `script` (the page's JavaScript does
more than call checkLayout); `refused-layout` (layout refuses a feature, by name); `error` (the program failed);
`no-data` (no element the calls read has a `data-` attribute). A page that fails an assertion may be ruled in
tools/wpt/triage.tsv (page, cause, why), which gives it that cause instead of `fail`; an entry whose page does not fail
is stale and fails the run. The rulings so far: `caller-replaced` (the page's element is a replaced one the caller
must measure, and this program measures an `img` of its own images only).
"""
import argparse
import collections
import concurrent.futures
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT_DIR = os.path.dirname(os.path.dirname(HERE))
PAGES = (".html", ".htm", ".xht", ".xhtml")
SCRIPT = re.compile(r"<(?:\w+:)?script\b([^>]*)>(.*?)</(?:\w+:)?script\s*>", re.I | re.S)
HANDLER = re.compile(r"""<\w[^>]*?\son([a-z]+)\s*=\s*(?:"([^"]*)"|'([^']*)')""", re.I)
SRC = re.compile(r"""\bsrc\s*=\s*["']?([^"'\s>]+)""", re.I)
HARNESS = ("testharness.js", "testharnessreport.js", "check-layout-th.js")
CALL = re.compile(r"""checkLayout\s*\(\s*("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')\s*(?:,\s*(?:true|false)\s*)?\)\s*;?""")
# What a page may do around its checkLayout() calls without changing what they read: wait for the page or its fonts.
WRAPPERS = (r"window\s*\.\s*(?:onload\s*=|addEventListener\s*\(\s*[\"']load[\"']\s*,)", r"document\s*\.\s*fonts\s*\.\s*ready\s*\.\s*then\s*\(",
            r"\(\s*\)\s*=>", r"function\s*\w*\s*\(\s*\)", r"setup\s*\(\s*\{\s*explicit_done\s*:\s*true\s*\}\s*\)")
UNBUILT = "The document uses a feature that is not supported yet"
COMMENT = re.compile(r"/\*.*?\*/|(?<![:\\])//[^\n]*", re.S)
ASSERTIONS = {
    "data-expected-width": "offsetWidth", "data-expected-height": "offsetHeight",
    "data-offset-x": "offsetLeft", "data-offset-y": "offsetTop",
    "data-expected-client-width": "clientWidth", "data-expected-client-height": "clientHeight",
    "data-expected-scroll-width": "scrollWidth", "data-expected-scroll-height": "scrollHeight",
    "data-expected-bounding-client-rect-width": "boundingWidth",
    "data-expected-bounding-client-rect-height": "boundingHeight",
    "data-total-x": "totalX", "data-total-y": "totalY",
}
TEXTS = {"data-expected-display": "display"}
TEXTS.update({"data-expected-%s-%s" % (box, side): "%s-%s" % (box, side)
              for box in ("padding", "margin") for side in ("top", "bottom", "left", "right")})


class Unrunnable(Exception):
    pass


def read(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def selectors(text):
    """The selectors the page's checkLayout() calls name, when its JavaScript does nothing else; else Unrunnable."""
    text = re.sub(r"<!--.*?-->", "", text, flags=re.S)
    code = []
    for attrs, body in SCRIPT.findall(text):
        src = SRC.search(attrs)
        if src:
            if os.path.basename(src.group(1).split("?")[0]) not in HARNESS:
                raise Unrunnable("script")
        else:
            code.append(body)
    for event, double, single in HANDLER.findall(SCRIPT.sub("", text)):
        if event.lower() != "load":
            raise Unrunnable("script")
        code.append(double or single)
    out = []
    for body in code:
        body = COMMENT.sub("", body)
        out += [c[1:-1].replace("\\'", "'").replace('\\"', '"') for c in CALL.findall(body)]
        rest = CALL.sub("", body)
        for wrapper in WRAPPERS:
            rest = re.sub(wrapper, "", rest)
        if rest.strip(" \t\r\n(){};,"):
            raise Unrunnable("script")
    if not out:
        raise Unrunnable("script")
    return list(dict.fromkeys(out))


def round_px(raw):
    """1/64 px to the whole px CSSOM View reports, halves up."""
    return (raw + 32) // 64


def value_of(values, name):
    """The CSSOM View value `name` of an element whose values, in 1/64 px, the program wrote. A size is rounded by itself,
    wherever its box starts, as Chromium and Firefox have it."""
    if name == "offsetLeft":
        return round_px(values["offsetLeft"])
    if name == "offsetTop":
        return round_px(values["offsetTop"])
    if name == "offsetWidth":
        return round_px(values["offsetWidth"])
    if name == "offsetHeight":
        return round_px(values["offsetHeight"])
    if name == "clientWidth":
        return round_px(values["clientWidth"])
    if name == "clientHeight":
        return round_px(values["clientHeight"])
    if name == "scrollWidth":
        return round_px(values["scrollWidth"])
    if name == "scrollHeight":
        return round_px(values["scrollHeight"])
    if name in ("boundingWidth", "boundingHeight"):
        return values[name] / 64.0
    if name == "totalX":
        return round_px(values["clientLeft"]) + round_px(values["offsetLeft"])
    if name == "totalY":
        return round_px(values["clientTop"]) + round_px(values["offsetTop"])
    raise KeyError(name)


def judge(elements):
    """(number of assertions, [what is not met]) as check-layout-th.js would judge them."""
    count, failed = 0, []
    for element in elements:
        for name, expected in element["data"].items():
            if not expected:
                continue
            if name in ASSERTIONS:
                count += 1
                try:
                    want = float(expected)
                except ValueError:
                    want = float("nan")
                got = value_of(element["values"], ASSERTIONS[name])
                if not abs(got - want) < 1:
                    failed.append("element %d %s: %s is %s, not %s" % (element["n"], name, ASSERTIONS[name], got, expected))
            elif name in TEXTS:
                count += 1
                got = element["computed"][TEXTS[name]]
                if name != "data-expected-display":
                    got = got[:-2]
                if got != expected:
                    failed.append("element %d %s: %s is %r, not %r" % (element["n"], name, TEXTS[name], got, expected))
            elif not name.startswith("data-test") and name != "data-anchor-polyfill":
                count += 1
                failed.append("element %d %s: not an attribute check-layout-th.js knows" % (element["n"], name))
    return count, failed


LOADED = re.compile(r"""(?:\bsrc\s*=\s*|<link\b[^>]*?\bhref\s*=\s*|\burl\(\s*)["']?([^"'\s>)]+)""", re.I)


def missing_files(root, pages):
    """The files the pages name that the commit has and the checkout does not, so that a page is never judged on an image or
    a sheet that fetch.sh did not bring: {file: a page that names it}."""
    listed = subprocess.run(["git", "-c", "safe.directory=*", "-C", root, "ls-tree", "-r", "--name-only", "-z", "HEAD"],
                            capture_output=True, text=True)
    if listed.returncode:
        return {}
    held, missing = set(listed.stdout.split("\0")), {}
    for page in pages:
        for url in LOADED.findall(read(os.path.join(root, page))):
            url = url.split("#")[0].split("?")[0]
            if not url or ":" in url:
                continue
            name = os.path.normpath(url.lstrip("/") if url.startswith("/") else os.path.join(os.path.dirname(page), url))
            if name in held and not os.path.exists(os.path.join(root, name)):
                missing.setdefault(name, page)
    return missing


def run_page(args, path):
    """(path, cause, detail)."""
    full = os.path.join(args.root, path)
    text = read(full)
    try:
        names = selectors(text)
    except Unrunnable as why:
        return path, str(why), ""
    command = [args.answers, "--check-layout", args.root, os.path.join(ROOT_DIR, "tools", "fonts", "FONTS"), args.fonts, full]
    for name in names:
        command += ["--select", name]
    command.append("chromium=15,10")
    try:
        done = subprocess.run(command, capture_output=True, timeout=60)
    except subprocess.TimeoutExpired:
        return path, "error", "timeout"
    errors = done.stderr.decode("utf-8", "replace").strip().splitlines()
    if done.returncode != 0:
        # A feature a later step builds that the layout cannot go on without (a measure has no way to report a refusal and
        # lay out) fails by name: the page is refused for it, not broken.
        if errors and UNBUILT in errors[-1]:
            return path, "refused-layout", errors[-1].split(UNBUILT, 1)[1].strip(" ()")
        return path, "error", errors[-1][-200:] if errors else "exit %d" % done.returncode
    lines = [x for x in done.stdout.decode("utf-8", "replace").splitlines() if x.startswith('{"case"')]
    if len(lines) != 1:
        return path, "error", "no answer"
    answer = json.loads(lines[0])
    if "refused" in answer:
        return path, "refused-layout", answer["refused"]
    count, failed = judge(answer["chromium"]["elements"])
    if not count:
        return path, "no-data", ""
    if failed:
        return path, "fail", "%d of %d assertions: %s" % (len(failed), count, failed[0])
    return path, "pass", "%d assertions" % count


def discover(root, paths):
    """The pages under `paths` that load check-layout-th.js."""
    for top in paths:
        full = os.path.join(root, top)
        if os.path.isfile(full):
            yield top
            continue
        for base, dirs, files in os.walk(full):
            dirs[:] = sorted(d for d in dirs if d not in ("reference", "support", "resources", "tools"))
            for name in sorted(files):
                if name.endswith(PAGES) and "check-layout-th.js" in read(os.path.join(base, name)):
                    yield os.path.relpath(os.path.join(base, name), root)


def read_triage(path):
    """{page: (cause, why)} from the rulings file (tab-separated; `#` lines are comments)."""
    table = {}
    for line in read(path).splitlines():
        if line.strip() and not line.startswith("#"):
            page, cause, why = (line.split("\t") + ["", ""])[:3]
            table[page] = (cause, why)
    return table


def apply_triage(results, table, scope):
    """(results with each ruled failing page under its ruled cause, [entries that rule a page that does not fail]).

    An entry is judged only when its page was run: an entry under none of `scope` (the paths given, if any) is left."""
    out, stale, seen = [], [], set()
    for path, cause, detail in results:
        seen.add(path)
        if path in table and cause == "fail":
            out.append((path, table[path][0], "%s (%s)" % (table[path][1], detail)))
        else:
            out.append((path, cause, detail))
    for page, (ruled, why) in sorted(table.items()):
        got = next((c for p, c, _ in results if p == page), None)
        if got is not None and got != "fail":
            stale.append("%s is ruled %s and is %s" % (page, ruled, got))
        elif page not in seen and any(t in (".", "") or page == t or page.startswith(t.rstrip("/") + "/") for t in scope):
            stale.append("%s is ruled %s and was not found" % (page, ruled))
    return out, stale


def score(args):
    want = read(os.path.join(HERE, "COMMIT")).strip()
    done = subprocess.run(["git", "-c", "safe.directory=*", "-C", args.root, "rev-parse", "HEAD"], capture_output=True, text=True)
    if done.stdout.strip() != want:
        sys.exit("checklayout: %s is not a checkout of %s: run tools/wpt/fetch.sh" % (args.root, want))
    pages = list(discover(args.root, args.paths or read(os.path.join(HERE, "DIRS")).split()))
    if not pages:
        sys.exit("checklayout: no checkLayout page under %s" % " ".join(args.paths))
    for name, page in sorted(missing_files(args.root, pages).items()):
        sys.exit("checklayout: %s, which %s names, is not checked out: run tools/wpt/fetch.sh" % (name, page))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda p: run_page(args, p), pages))
    results, stale = apply_triage(results, read_triage(os.path.join(HERE, "triage.tsv")),
                                  args.paths or read(os.path.join(HERE, "DIRS")).split())
    for why in stale:
        print("checklayout: stale triage: %s" % why, file=sys.stderr)
    causes = collections.Counter(cause for _, cause, _ in results)
    print("checklayout: %d of %d pages pass" % (causes["pass"], len(results)))
    for cause, n in causes.most_common():
        print("  %5d %s" % (n, cause))
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            for path, cause, detail in results:
                handle.write("%s\t%s\t%s\n" % (path, cause, detail.replace("\t", " ").replace("\n", " ")))
    if args.paths:
        print("checklayout: PARTIAL run, only %s: not the score of the directories" % " ".join(args.paths))
    return 1 if stale else 0


# ---------------------------------------------------------------------------------------------------------------
# The self-test: pages of block layout, which layout builds, laid out by the program itself: one whose expectations are
# right, then each planted wrong value, which must fail and name it.

HEAD = """<!doctype html>
<link rel="stylesheet" href="/support/a.css">
<style>body { margin: 8px; font: 10px/1 Ahem } </style>
<script src="/resources/testharness.js"></script>
<script src="/resources/testharnessreport.js"></script>
<script src="/resources/check-layout-th.js"></script>
"""
GOOD = HEAD + """<body onload="checkLayout('.c')">
<div class="c rel" data-expected-width="304" data-expected-height="66" data-offset-x="8" data-offset-y="8"
     data-expected-client-width="300" data-total-x="10" data-expected-display="block" data-expected-padding-left="5">
  <div class="a" data-offset-x="5" data-offset-y="0" data-expected-width="100" data-expected-height="20"
       data-expected-margin-top="0" data-expected-bounding-client-rect-width="100"></div>
  <div class="s" data-offset-x="5" data-offset-y="20" data-expected-height="40" data-expected-client-width="35"
       data-expected-scroll-height="90" data-expected-scroll-width="35"><div style="height: 90px"></div></div>
</div>
<div id="t" style="transform: translate(100px, 0); width: 50px"><div class="c" data-offset-x="0" data-expected-width="50"
     data-offset-y="0"></div></div>
<div class="c" style="position: relative; top: 0.75px; height: 7.5px; width: 9.25px" data-expected-height="8" data-expected-width="9"
     data-expected-client-height="8" data-expected-scroll-height="8"></div>
<div class="c"><img style="width: 30px; height: 20px" data-expected-width="30" data-expected-height="20">
     <img alt="" style="width: 30px" data-expected-width="30" data-expected-height="0"></div>
<div class="c"><iframe style="display: block; border: 0" data-expected-width="300" data-expected-height="150"></iframe>
     <embed style="display: block" width="20" height="20" data-expected-width="20" data-expected-height="20">
     <svg style="display: block; width: 100px" viewBox="0 0 100 50" data-expected-bounding-client-rect-height="50"></svg></div>
"""
SHEET = (".rel { position: relative; border: 2px solid; padding-left: 5px; width: 295px; height: 62px }\n"
         ".a { width: 100px; height: 20px }\n.s { overflow: scroll; width: 50px; height: 40px }\n")
# name -> (the page, the sheet, the cause, a word of the detail)
def _plants():
    def wrong(old, new):
        assert GOOD.count(old) >= 1, old
        return GOOD.replace(old, new, 1)

    return {
        "control": (GOOD, "pass", ""),
        "a width one off": (wrong('data-expected-width="100"', 'data-expected-width="101"'), "fail", "data-expected-width"),
        "an offset one off": (wrong('data-offset-y="20"', 'data-offset-y="19"'), "fail", "data-offset-y"),
        "a parent's assertion": (wrong('data-offset-x="8"', 'data-offset-x="9"'), "fail", "data-offset-x"),
        "a client width one off": (wrong('data-expected-client-width="35"', 'data-expected-client-width="36"'), "fail",
                                   "data-expected-client-width"),
        "a scroll height one off": (wrong('data-expected-scroll-height="90"', 'data-expected-scroll-height="89"'), "fail",
                                    "data-expected-scroll-height"),
        "a height rounded by where the box ends": (wrong('data-expected-height="8"', 'data-expected-height="7"'), "fail",
                                                   "data-expected-height"),
        "another display": (wrong('data-expected-display="block"', 'data-expected-display="flex"'), "fail", "display"),
        "a padding text": (wrong('data-expected-padding-left="5"', 'data-expected-padding-left="5.0"'), "fail", "padding-left"),
        "a misspelled attribute": (wrong("data-total-x", "data-total-z"), "fail", "not an attribute"),
        "no data": (HEAD + '<body onload="checkLayout(\'.c\')"><div class="c"></div>', "no-data", ""),
        "a script that changes the tree": (GOOD + "<script>document.body.appendChild(document.createElement('div'));</script>",
                                           "script", ""),
        "a script file of its own": (GOOD + '<script src="support/x.js"></script>', "script", ""),
        "no call": (HEAD + "<body></body>", "script", ""),
        "a refused feature": (GOOD + '<div style="display: layout(x)">x</div>', "refused-layout", "layout()"),
    }


def selftest(args):
    failures = []
    plants = _plants()
    with tempfile.TemporaryDirectory(prefix="checklayout-selftest.") as root:
        os.makedirs(os.path.join(root, "support"))
        os.makedirs(os.path.join(root, "css", "t"))
        with open(os.path.join(root, "support", "a.css"), "w") as handle:
            handle.write(SHEET)
        args.root = root
        for number, (label, (page, cause, needle)) in enumerate(plants.items()):
            path = "css/t/%02d.html" % number
            with open(os.path.join(root, path), "w") as handle:
                handle.write(page)
            _, got, detail = run_page(args, path)
            if got != cause or needle not in detail:
                failures.append("%s: %s (%s), not %s (%s)" % (label, got, detail, cause, needle))
    # A file of the commit that the checkout does not hold is named; one that it holds, or the commit lacks, is not.
    with tempfile.TemporaryDirectory(prefix="checklayout-files.") as root:
        os.makedirs(os.path.join(root, "css", "support"))
        for name in ("css/support/here.png", "css/support/gone.png"):
            open(os.path.join(root, name), "w").close()
        with open(os.path.join(root, "css", "p.html"), "w") as handle:
            handle.write('<img src="support/gone.png"><img src="/css/support/here.png"><div style="background: url(support/never.png)">')
        for command in (["init", "-q"], ["add", "."], ["-c", "user.name=t", "-c", "user.email=t@invalid", "commit", "-q", "-m", "t"]):
            subprocess.run(["git", "-C", root] + command, check=True)
        os.remove(os.path.join(root, "css", "support", "gone.png"))
        got = missing_files(root, ["css/p.html"])
        if got != {"css/support/gone.png": "css/p.html"}:
            failures.append("missing files: %r" % (got,))
    # The rulings: a failing page takes its ruled cause; one that passes (or is gone) makes its entry stale; one that
    # is not ruled stays `fail`.
    table = {"a.html": ("caller-replaced", "why"), "b.html": ("caller-replaced", "why"), "gone.html": ("x", "y")}
    ran = [("a.html", "fail", "d"), ("b.html", "pass", ""), ("c.html", "fail", "d")]
    ruled, stale = apply_triage(ran, table, ["."])
    if ruled[0][1] != "caller-replaced" or ruled[2][1] != "fail" or ruled[1][1] != "pass":
        failures.append("triage: %r" % (ruled,))
    if len(stale) != 2 or "b.html" not in stale[0] or "gone.html" not in stale[1]:
        failures.append("triage staleness: %r" % (stale,))
    for failure in failures:
        print("checklayout self-test: %s" % failure, file=sys.stderr)
    if failures:
        return 1
    print("checklayout self-test: %d planted pages judged, control accepted" % (len(plants) - 1))
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("command", choices=("score", "selftest"))
    parser.add_argument("--answers", required=True)
    parser.add_argument("--fonts", required=True)
    parser.add_argument("--root", default="third_party/wpt")
    parser.add_argument("--out")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args()
    args.root = os.path.abspath(args.root)
    args.fonts = os.path.abspath(args.fonts)
    return selftest(args) if args.command == "selftest" else score(args)


if __name__ == "__main__":
    sys.exit(main())
