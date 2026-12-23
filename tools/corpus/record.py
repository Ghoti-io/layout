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
"""Record layout's corpus in the pinned browsers (design.md §11).

Usage:
  record.py --fonts DIR [--engine chromium|firefox]... [--case PATTERN]...

DIR holds the pinned fonts, every file PINS names (third_party/fonts/, where tools/fonts/fetch.sh puts them). Each is
checked against its SHA-256 before anything runs, and the driver serves those files and no other fonts; images.py
writes the corpus's images into a fresh directory, which the driver serves at /images/. The browser image must be the
one PINS names, by image ID. The driver's self-test runs first; then the image is run with no network, with the cases and the fonts mounted read only, and
geometry_driver.mjs measures every case, with the platform's hinting off (PINS, fontconfig). Writes recorded/<engine>.jsonl, cases sorted by name, each with the
SHA-256 of the case file it measured, and the header carries the browser's scrollbar thicknesses as the driver measured
them. A case a browser could not measure fails the recording, and nothing is
written for that engine.

--case records only the cases whose names match a shell pattern (`--case 'float-*'`) and leaves the other lines of the
recording as they are, so cases can be recorded in several places at once. The whole recording must then have been made
with the same pins, driver and images; a changed driver takes a recording of every case.

The container engine is $GHOTI_CONTAINER_ENGINE (default docker). This needs a container engine, so it is run
where one is, not inside the build container; `make test` checks the recordings, it never makes them.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

import corpus
import images as corpus_images

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.environ.get("GHOTI_CONTAINER_ENGINE", "docker")


def image_to_run(pins):
    """The reference to run: the pinned one, or its tag when the engine holds the pinned image ID under it."""
    def image_id(ref):
        done = subprocess.run([ENGINE, "image", "inspect", "--format", "{{.Id}}", ref], capture_output=True, text=True)
        if done.returncode != 0 or not done.stdout.strip():
            return None
        got = done.stdout.strip().splitlines()[0]
        return got if got.startswith("sha256:") else "sha256:" + got

    for ref in (pins["image"], pins["image"].split("@", 1)[0]):
        if image_id(ref) == pins["image_id"]:
            return ref
    raise corpus.CorpusError("%s holds no image with the ID %s (the reference %s): build it from "
                             "tools/corpus/browsers and pin what is built" % (ENGINE, pins["image_id"], pins["image"]))


def driver_selftest(image):
    argv = [ENGINE, "run", "--rm", "--network", "none", "--volume", "%s:/corpus:ro" % HERE,
            image, "node", "/corpus/geometry_driver.mjs", "selftest"]
    done = subprocess.run(argv, capture_output=True, text=True, timeout=300)
    if done.returncode != 0:
        raise corpus.CorpusError("the driver's self-test failed: %s" % done.stderr.strip()[-800:])
    print("record: %s" % done.stdout.strip())


def kept(path, header, cases, names):
    """{case: line} of the recording at `path` for the cases that are not in `names` and still exist, which must be the
    recording of `header`; nothing when every case is recorded."""
    if set(names) == set(cases):
        return {}
    with open(path, encoding="utf-8") as handle:
        first, *lines = handle.read().splitlines()
    if first != header:
        raise corpus.CorpusError("%s was not recorded with these pins, this driver and these images: record every case" % path)
    rows = {json.loads(line)["case"]: line for line in lines}
    return {name: line for name, line in rows.items() if name in cases and name not in names}


def record(engine, image, pins, fonts, pictures, names, every, ratio):
    cases = os.path.join(HERE, "cases")
    argv = [ENGINE, "run", "--rm", "-i", "--network", "none", "--env", "FONTCONFIG_FILE=/corpus/unhinted.conf",
            "--volume", "%s:/corpus:ro" % HERE, "--volume", "%s:/fonts:ro" % fonts, "--volume", "%s:/images:ro" % pictures,
            image, "node", "/corpus/geometry_driver.mjs", "--ratio=%g" % ratio, engine, "/corpus/cases", "/fonts", "/images"]
    # Each pinned file, with the family its faces must have (none for a style sheet).
    argv += ["%s=%s" % (name, pins["family"].get(name, "")) for name in sorted(pins["font"])]
    stdin = "".join(json.dumps(name) + "\n" for name in names)
    done = subprocess.run(argv, input=stdin, capture_output=True, text=True, timeout=1800)
    if done.returncode != 0:
        raise corpus.CorpusError("%s: the driver exited %d: %s" % (engine, done.returncode, done.stderr.strip()[-500:]))
    lines = [line for line in done.stdout.splitlines() if line.strip()]
    if not lines or not lines[0].startswith("#"):
        raise corpus.CorpusError("%s: the driver wrote no header" % engine)
    said = json.loads(lines[0][1:])
    unit = corpus.unit_of(engine, ratio)
    scrollbar = said.pop("scrollbar", None)
    if said != {"engine": engine, "browser": pins[engine], "ratio": ratio, "unit": unit}:
        raise corpus.CorpusError("%s: the driver's header is %s; PINS says %s at 1/%d px" % (engine, said, pins[engine], unit))
    corpus.check_scrollbar("%s: the driver's header" % engine, scrollbar)
    answers = [json.loads(line) for line in lines[1:]]
    if [a.get("case") for a in answers] != names:
        raise corpus.CorpusError("%s: the driver answered %d cases of %d" % (engine, len(answers), len(names)))
    errors = ["%s: %s" % (a["case"], a["error"]) for a in answers if "error" in a]
    if errors:
        raise corpus.CorpusError("%s could not measure:\n  %s" % (engine, "\n  ".join(errors)))
    header = {"engine": engine, "browser": pins[engine], "ratio": ratio, "unit": unit, "image": pins["image"],
              "image_id": pins["image_id"], "fonts": pins["font"],
              "driver": corpus.sha256(os.path.join(HERE, "geometry_driver.mjs")),
              "images": corpus.sha256(os.path.join(HERE, "images.py")), "fontconfig": pins["fontconfig"],
              "scrollbar": scrollbar}
    first = "#" + json.dumps(header, sort_keys=True)
    rows = kept(corpus.recorded(HERE, engine, ratio), first, every, names)
    for answer in answers:
        answer["sha256"] = corpus.sha256(os.path.join(cases, answer["case"] + ".html"))
        rows[answer["case"]] = json.dumps({k: answer[k] for k in corpus.RECORD_FIELDS})
    return "\n".join([first] + [rows[name] for name in sorted(rows)]) + "\n"


def main():
    parser = argparse.ArgumentParser(description="Record layout's corpus in the pinned browsers.")
    parser.add_argument("--fonts", required=True, help="the directory holding every font PINS names (third_party/fonts)")
    parser.add_argument("--engine", action="append", choices=sorted(corpus.ENGINES), help="default: both")
    parser.add_argument("--case", action="append", default=[], help="a case, or a shell pattern of cases; default: every one")
    parser.add_argument("--ratio", type=float, default=1.0, choices=corpus.RATIOS, help="the browsers' device pixel ratio (default: 1)")
    args = parser.parse_args()
    try:
        pins = corpus.read_pins(os.path.join(HERE, "PINS"))
        fonts = os.path.abspath(args.fonts)
        for name, digest in pins["font"].items():
            path = os.path.join(fonts, name)
            if not os.path.isfile(path):
                raise corpus.CorpusError("%s: no such file" % path)
            if corpus.sha256(path) != digest:
                raise corpus.CorpusError("%s: SHA-256 %s, and PINS says %s" % (path, corpus.sha256(path), digest))
        if corpus.sha256(os.path.join(HERE, "unhinted.conf")) != pins["fontconfig"]:
            raise corpus.CorpusError("unhinted.conf is not the file PINS names")
        every = corpus.read_cases(os.path.join(HERE, "cases"))
        names = corpus.select(every, args.case)
        image = image_to_run(pins)
        driver_selftest(image)
        os.makedirs(os.path.join(HERE, "recorded"), exist_ok=True)
        # The images, written afresh by images.py for this recording; the container reads them, so they are made
        # readable to it whatever the umask.
        pictures = tempfile.mkdtemp(prefix="corpus-images.")
        os.chmod(pictures, 0o755)
        corpus_images.write(pictures)
        for name in os.listdir(pictures):
            os.chmod(os.path.join(pictures, name), 0o644)
        try:
            for engine in args.engine or sorted(corpus.ENGINES):
                text = record(engine, image, pins, fonts, pictures, names, every, args.ratio)
                path = corpus.recorded(HERE, engine, args.ratio)
                with open(path + ".new", "w", encoding="utf-8") as handle:
                    handle.write(text)
                os.replace(path + ".new", path)
                print("record: %s: %d cases" % (engine, len(names)))
        finally:
            shutil.rmtree(pictures, ignore_errors=True)
    except corpus.CorpusError as error:
        print("record: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
