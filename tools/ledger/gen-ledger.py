#!/usr/bin/env python3
"""Generate layout's property ledger from markup's pin and the hand-kept rules (design.md §9).

Usage:
  gen-ledger.py --pin PIN --rules RULES --implemented IMPL --inc OUT.inc --md OUT.md [--check]

PIN is what tools/ledger/pin-dump prints (markup's installed property list). RULES is tools/ledger/rules.tsv,
IMPL is tools/ledger/implemented.tsv. With --check nothing is written: the outputs are compared with the files
already there, and a difference fails, naming the command that regenerates them.

The generator refuses, each with its own message and exit status 1:
  - a malformed row (wrong column count, unknown kind, class, step, saturation or rounding class);
  - a pin module with no `module` row (the module check): every specification of the pin, those that define no
    property included, and every property's source;
  - a property whose source is not a specification of the pin (other than markup's own supplements);
  - a rule naming a module, group or property the pin does not have (a stale rule);
  - two rules of the same kind for the same name;
  - a layout or inline rule with no step, a paint or none rule with one, a none or unscheduled rule with no note;
  - a paint rule with no painting step, a none rule with one, an unknown or repeated painting step;
  - an implemented entry that is not a layout or inline longhand, or lacks its saturation or rounding class.

Output is a pure function of the inputs: rows sorted by property name (bytes), no timestamps.
"""

import argparse
import re
import sys

CLASSES = ("layout", "inline", "paint", "none")
# Step 7 is owned by its slices, one letter for each group (design.md section 9): a bare `7` names nobody. Step 8 is
# owned by 8.7 to 8.20, numbered through.
SLICES = {"F": 8, "T": 9, "PT": 4, "B": 8, "M": 5, "P": 8, "R": 1, "Z": 8}
STEPS = ("1b", "3", "4", "5", "6") + tuple("7.%s%d" % (g, i + 1) for g, n in SLICES.items() if g != "PT" for i in range(n)) + tuple("8.%d" % i for i in range(7, 21)) + ("7.P3b", "7.P3c", "9")
PAINT_STEPS = ("5", "5b", "6") + tuple("7.PT%d" % (i + 1) for i in range(SLICES["PT"])) + ("7.Z8", "9")
SATURATION = ("not-a-length", "saturate")
ROUNDING = ("not-a-length", "zero", "up", "down", "nearest")
LENGTH_TYPES = ("length", "percentage", "length-percentage")


class Refusal(Exception):
    pass


def read_rows(path, columns, what, optional=0):
    """Rows of a tab-separated file, without comments and blank lines, each with `columns` fields, of which the
    last `optional` may be left off (and read as empty)."""
    rows = []
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split("\t")
            if len(fields) < columns - optional or len(fields) > columns:
                raise Refusal("%s:%d: %s row has %d fields, wants %d" % (path, number, what, len(fields), columns))
            while len(fields) < columns:
                fields.append("")
            rows.append((number, fields))
    return rows


def read_pin(path):
    props, types, sources = {}, {}, {}
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            fields = line.rstrip("\n").split("\t")
            if fields[0] == "P" and len(fields) == 7:
                _, name, source, group, kind, target, grammar = fields
                if kind not in ("longhand", "shorthand", "alias"):
                    raise Refusal("%s:%d: unknown property kind %r" % (path, number, kind))
                props[name] = {
                    "source": source, "group": None if group == "-" else group, "kind": kind,
                    "target": None if target == "-" else target, "grammar": None if grammar == "-" else grammar,
                }
            elif fields[0] == "T" and len(fields) == 4:
                _, name, scope, grammar = fields
                types[(name, None if scope == "-" else scope)] = None if grammar == "-" else grammar
            elif fields[0] == "S" and len(fields) == 4 and fields[2].isdigit():
                _, name, count, title = fields
                if name in sources:
                    raise Refusal("%s:%d: specification %s listed twice" % (path, number, name))
                sources[name] = {"properties": int(count), "title": "" if title == "-" else title}
            else:
                raise Refusal("%s:%d: not a pin record" % (path, number))
    if not props:
        raise Refusal("%s: the pin lists no property" % path)
    if not sources:
        raise Refusal("%s: the pin lists no specification" % path)
    return props, types, sources


def reads_length(name, props, types):
    """Whether the property's grammar reaches <length>, <percentage> or <length-percentage> anywhere, inside a
    function (a gradient's stop) included, following its type and property references (scoped types first).
    So `opacity` (a percentage) and `mask-image` (an image function) count: the flag over-includes by design,
    since a missed length is the costly mistake for the computed-length audit it feeds."""
    seen = set()

    def walk(grammar, scope):
        for m in re.finditer(r"<\s*('?)([a-zA-Z0-9_-]+(?:\(\))?)\1[^>]*>", grammar or ""):
            quoted, ref = m.group(1), m.group(2)
            if quoted:
                key = ("prop", ref)
                if key in seen or ref not in props:
                    continue
                seen.add(key)
                if walk(grammar_of(ref), ref):
                    return True
                continue
            if ref in LENGTH_TYPES:
                return True
            for key in ((ref, scope), (ref, None)):
                if key in types and ("type",) + key not in seen:
                    seen.add(("type",) + key)
                    if walk(types[key], scope):
                        return True
                    break
        return False

    def grammar_of(prop):
        p = props[prop]
        return props[p["target"]]["grammar"] if p["kind"] == "alias" and p["target"] in props else p["grammar"]

    return walk(grammar_of(name), name)


def parse_steps(text, cls, where, note):
    if cls in ("paint", "none"):
        if text != "-":
            raise Refusal("%s: a %s rule takes no step (`-`), not %r" % (where, cls, text))
        if cls == "none" and not note:
            raise Refusal("%s: a none rule needs a note saying whose the property is" % where)
        return "-"
    if text in ("?", "out"):
        if not note:
            raise Refusal("%s: %s rule (`%s`) needs a note" % (where, "an unscheduled" if text == "?" else "an out-of-scope", text))
        return text
    parts = text.split(",")
    if not text or any(p not in STEPS for p in parts) or len(set(parts)) != len(parts):
        raise Refusal("%s: steps %r: want a comma-separated list of %s, or `?` or `out`" % (where, text, ", ".join(STEPS)))
    return ",".join(sorted(parts, key=STEPS.index))


def parse_paint(text, cls, where, note):
    """The steps at which layout-paint draws the property: required for paint, optional for layout and inline (a
    drawing half), none for none."""
    if text == "-":
        if cls == "paint":
            raise Refusal("%s: a paint rule needs the steps that draw it, not `-`" % where)
        return "-"
    if cls == "none":
        raise Refusal("%s: a none rule takes no painting step (`-`), not %r" % (where, text))
    if text in ("?", "out"):
        if not note:
            raise Refusal("%s: %s painting rule (`%s`) needs a note" % (where, "an unscheduled" if text == "?" else "an out-of-scope", text))
        return text
    parts = text.split(",")
    if not text or any(p not in PAINT_STEPS for p in parts) or len(set(parts)) != len(parts):
        raise Refusal("%s: painting steps %r: want a comma-separated list of %s, or `?`, `out` or `-`" % (where, text, ", ".join(PAINT_STEPS)))
    return ",".join(sorted(parts, key=PAINT_STEPS.index))


def build(pin_path, rules_path, impl_path):
    props, types, sources = read_pin(pin_path)
    property_sources = {p["source"] for p in props.values()}
    # markup marks what it adds to the pin itself (`css-variables-1 (supplement)`); that is no specification.
    strays = sorted(m for m in property_sources if m not in sources and not m.endswith(" (supplement)"))
    if strays:
        raise Refusal("a property's source is not a specification of the pin: %s" % ", ".join(strays))
    modules_in_pin = set(sources) | property_sources
    groups_in_pin = {p["group"] for p in props.values() if p["group"]}

    rules = {"module": {}, "group": {}, "property": {}}
    for number, (kind, name, cls, steps, paint, note) in read_rows(rules_path, 6, "rule", optional=1):
        where = "%s:%d" % (rules_path, number)
        if kind not in rules:
            raise Refusal("%s: unknown kind %r (module, group or property)" % (where, kind))
        if cls not in CLASSES:
            raise Refusal("%s: unknown class %r (%s)" % (where, cls, ", ".join(CLASSES)))
        if name in rules[kind]:
            raise Refusal("%s: a second %s rule for %s" % (where, kind, name))
        known = {"module": modules_in_pin, "group": groups_in_pin, "property": props}[kind]
        if name not in known:
            raise Refusal("%s: %s %s is not in the pin (a stale rule)" % (where, kind, name))
        if kind == "property" and props[name]["kind"] != "longhand":
            raise Refusal("%s: %s is a %s; its classification is derived" % (where, name, props[name]["kind"]))
        rules[kind][name] = (cls, parse_steps(steps, cls, where, note), parse_paint(paint, cls, where, note), note, kind)

    missing = sorted(modules_in_pin - set(rules["module"]))
    if missing:
        raise Refusal("module check: %d pin module(s) named by no `module` rule: %s" % (len(missing), ", ".join(missing)))

    implemented = {}
    for number, (name, saturation, rounding) in read_rows(impl_path, 3, "implemented"):
        where = "%s:%d" % (impl_path, number)
        if name in implemented:
            raise Refusal("%s: %s listed twice" % (where, name))
        if name not in props:
            raise Refusal("%s: %s is not in the pin" % (where, name))
        if saturation not in SATURATION:
            raise Refusal("%s: %s has no saturation class (%s)" % (where, name, ", ".join(SATURATION)))
        if rounding not in ROUNDING:
            raise Refusal("%s: %s has no rounding class (%s)" % (where, name, ", ".join(ROUNDING)))
        implemented[name] = (saturation, rounding)

    def classify(name):
        # Every pin module has a rule (the module check above), so the module rule is the last resort.
        p = props[name]
        for kind, key in (("property", name), ("group", p["group"])):
            if key and key in rules[kind]:
                return rules[kind][key]
        return rules["module"][p["source"]]

    entries = []
    for name in sorted(props, key=lambda n: n.encode()):
        p = props[name]
        e = {"name": name, "module": p["source"], "alias_of": None, "implemented": False,
             "saturation": None, "rounding": None, "length": reads_length(name, props, types)}
        if p["kind"] == "shorthand":
            e.update(role="shorthand", steps="-", paint="-", note="expanded by markup; its longhands are classified", rule="-")
        else:
            target = name
            if p["kind"] == "alias":
                target = p["target"]
                if target not in props or props[target]["kind"] == "alias":
                    raise Refusal("alias %s names %r, which is not a longhand or shorthand of the pin" % (name, target))
                e["alias_of"] = target
            if props[target]["kind"] == "shorthand":
                e.update(role="shorthand", steps="-", paint="-", note="an alias of a shorthand markup expands", rule="-")
            else:
                cls, steps, paint, note, rule = classify(target)
                e.update(role=cls, steps=steps, paint=paint, note=note, rule=rule)
        if name in implemented:
            if p["kind"] != "longhand" or e["role"] not in ("layout", "inline"):
                raise Refusal("%s is listed as implemented but is a %s %s entry" % (name, e["role"], p["kind"]))
            if e["steps"] in ("?", "out"):
                raise Refusal("%s is listed as implemented but is %s" % (name, "unscheduled" if e["steps"] == "?" else "out of scope"))
            e["implemented"] = True
            e["saturation"], e["rounding"] = implemented[name]
        entries.append(e)
    # A specification no property of the ledger comes from (it defines none, or its properties are listed under a
    # later level) is classified by its module rule alone: what layout does with what it defines.
    modules = []
    for name in sorted(set(sources) - property_sources, key=lambda n: n.encode()):
        cls, steps, paint, note, _ = rules["module"][name]
        modules.append({"module": name, "title": sources[name]["title"], "role": cls, "steps": steps, "paint": paint, "note": note,
                        "listed": sources[name]["properties"]})
    return entries, modules, len(sources)


def c_string(s):
    if s is None:
        return "NULL"
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


ROLE = {"layout": "GLAY_PROPERTY_LAYOUT", "inline": "GLAY_PROPERTY_INLINE", "paint": "GLAY_PROPERTY_PAINT",
        "none": "GLAY_PROPERTY_NONE", "shorthand": "GLAY_PROPERTY_SHORTHAND"}


def render_inc(entries):
    out = ["/*", " * SPDX-License-Identifier: LGPL-3.0-only", " *", " * Copyright (C) 2026 Corey Pennycuff", " *", " * This file is part of Ghoti.io Layout.", " *", " * Ghoti.io Layout is free software: you can redistribute it and/or modify it", " * under the terms of the GNU Lesser General Public License version 3 as", " * published by the Free Software Foundation.", " *", " * Ghoti.io Layout is distributed in the hope that it will be useful, but", " * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY", " * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public", " * License for more details.", " *", " * You should have received a copy of the GNU Lesser General Public License", " * along with this program.  If not, see <https://www.gnu.org/licenses/>.", " */"] + [
           "",
           "/* Generated by tools/ledger/gen-ledger.py from markup's pin and tools/ledger/rules.tsv. Do not edit;",
           " * run `make ledger`. design.md §9. */", ""]
    for e in entries:
        sat = "GLAY_SATURATION_" + (e["saturation"] or "unset").upper().replace("-", "_")
        rnd = "GLAY_ROUNDING_" + (e["rounding"] or "unset").upper().replace("-", "_")
        out.append("{%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s}," % (
            c_string(e["name"]), c_string(e["module"]), ROLE[e["role"]], c_string(e["steps"]), c_string(e["paint"]),
            c_string(e["alias_of"]), "true" if e["implemented"] else "false", "true" if e["length"] else "false",
            sat, rnd, c_string(e["note"] or None)))
    return "\n".join(out) + "\n"


def render_md(entries, modules, spec_count):
    count = lambda pred: sum(1 for e in entries if pred(e))
    lines = [
        "# Property ledger",
        "",
        "Generated by `tools/ledger/gen-ledger.py` from markup's pinned property list and `tools/ledger/rules.tsv`.",
        "Do not edit; run `make ledger`. What the columns mean is in `design.md` §9.",
        "",
        "| | Properties |",
        "| --- | --- |",
        "| In the pin | %d |" % len(entries),
        "| layout | %d |" % count(lambda e: e["role"] == "layout"),
        "| inline (layout-inline's) | %d |" % count(lambda e: e["role"] == "inline"),
        "| paint (layout-paint's) | %d |" % count(lambda e: e["role"] == "paint"),
        "| none | %d |" % count(lambda e: e["role"] == "none"),
        "| shorthand (expanded by markup) | %d |" % count(lambda e: e["role"] == "shorthand"),
        "| implemented | %d |" % count(lambda e: e["implemented"]),
        "| unscheduled (`?`, needs a ruling) | %d |" % count(lambda e: e["steps"] == "?"),
        "| drawn by layout-paint (a painting step, or `?`) | %d |" % count(lambda e: e["paint"] != "-"),
        "| of those, painting unscheduled (`?`, needs a ruling) | %d |" % count(lambda e: e["paint"] == "?"),
        "| out of scope (`out`, refused by name for good) | %d |" % count(lambda e: e["steps"] == "out"),
        "| layout or inline, and its grammar reaches a length or percentage | %d |" % count(lambda e: e["role"] in ("layout", "inline") and e["length"]),
        "",
        "| | Specifications |",
        "| --- | --- |",
        "| In the pin | %d |" % spec_count,
        "| no property of the ledger comes from it (classified below) | %d |" % len(modules),
        "| of those, unscheduled (`?`, needs a ruling) | %d |" % sum(1 for m in modules if m["steps"] == "?"),
        "",
        "Until a property is implemented, a style that gives it a value other than its initial one is refused by",
        "name (`GLAY_ERR_UNSUPPORTED`). An alias is never asked about: markup sets the property it names.",
        "",
        "| Property | Module | Class | Steps | Paint | State | Length | Note |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for e in entries:
        # A computed style never holds an alias: markup sets the property it names, whose row says what becomes of it.
        state = "as `%s`" % e["alias_of"] if e["alias_of"] and e["role"] in ("layout", "inline") else "implemented (%s, %s)" % (e["saturation"], e["rounding"]) if e["implemented"] else (
            "unscheduled" if e["steps"] == "?" else "out of scope" if e["steps"] == "out" else (
                "refused" if e["role"] in ("layout", "inline") else ""))
        note = e["note"] or ""
        if e["alias_of"]:
            note = ("alias of `%s`. " % e["alias_of"]) + note
        lines.append("| `%s` | %s | %s | %s | %s | %s | %s | %s |" % (
            e["name"], e["module"], e["role"], e["steps"], e["paint"], state, "yes" if e["length"] else "", note.replace("|", "\\|").strip()))
    lines += [
        "",
        "## Specifications no property comes from",
        "",
        "A specification of the pin that defines no property, or whose properties are listed under a later level, is",
        "classified by its `module` rule: what layout does with what it defines. Its features are in `design.md` §9's",
        "feature ledger where they are layout's.",
        "",
        "| Specification | Title | Class | Steps | Paint | Note |",
        "| --- | --- | --- | --- | --- | --- |",
    ]
    for m in modules:
        lines.append("| %s | %s | %s | %s | %s | %s |" % (m["module"], m["title"].replace("|", "\\|"), m["role"], m["steps"], m["paint"],
                                                (m["note"] or "").replace("|", "\\|").strip()))
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pin", required=True)
    ap.add_argument("--rules", required=True)
    ap.add_argument("--implemented", required=True)
    ap.add_argument("--inc", required=True)
    ap.add_argument("--md", required=True)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    try:
        entries, modules, spec_count = build(args.pin, args.rules, args.implemented)
    except (Refusal, OSError) as e:
        print("gen-ledger: %s" % e, file=sys.stderr)
        return 1
    outputs = ((args.inc, render_inc(entries)), (args.md, render_md(entries, modules, spec_count)))
    if args.check:
        stale = []
        for path, text in outputs:
            try:
                with open(path, encoding="utf-8") as f:
                    if f.read() != text:
                        stale.append(path)
            except OSError:
                stale.append(path)
        if stale:
            print("gen-ledger: %s out of date with the pin or the rules; run `make ledger`" % ", ".join(stale),
                  file=sys.stderr)
            return 1
        return 0
    for path, text in outputs:
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
