#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Shape Scene.
#
# Ghoti.io Shape Scene is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
"""Operator-level mutation generator for the retained scene's planted defects.

Emits, as JSON on stdout, every candidate mutation of the scene sources as the
tuples tools/check-planted.py takes: (id, 'srcl', file, 'LINE:FRAGMENT',
REPLACEMENT, tests).  The candidates are the relational and logical operators
flipped, each condition negated, each statement deleted, the hash widths
swapped, a letter of each output string changed and a returned status swapped.
It is a generator, not the gate: tools/scene-plants.json holds the candidates
the tests were seen to catch (the sweep's survivors are the equivalent or
unreachable mutants check-planted.py's docstring lists, and compile failures
are dropped), and it is generated from the sources as they stood, so a source
edit that moves a line means regenerating and re-running the sweep:

  python3 tools/gen-scene-plants.py > /tmp/candidates.json
  PLANT_EXTRA_JSON=/tmp/candidates.json make check-planted PREFIX=...

then keep the lines the sweep reports as ok (tools/keep-caught-plants.py).  After an edit, ``python3 tools/check-planted.py
--anchors`` (``make check-plant-anchors``) says which plants no longer apply; ``python3 tools/relocate-plants.py --drop
REMOVED.json`` moves the ones whose line only moved and takes out the rest, with the reason, and the lines that were edited or
added; ``--lines REMOVED.json`` (with or without ``--sink``) writes the candidates on exactly those lines that the committed
tables do not already hold, and ``keep-caught-plants.py --merge`` adds the ones the sweep caught to them.  ``--new`` alone
writes every candidate that the committed tables do not hold, the survivors of earlier sweeps among them.  (Strokes story S1 added src/resource/stroke.c, its tag ``bk``, and
the stroke lines of list.c and resource.c to the filters.)

With --sink it writes the candidates of the sink contract's sources (story 13a, src/sink; and story 14a's
src/glyph) instead, for tools/sink-plants.json:

  python3 tools/gen-scene-plants.py --sink > /tmp/sink-candidates.json
  PLANT_EXTRA_JSON=/tmp/sink-candidates.json PLANT_ONLY='^(sk|rp|ds|cn)-' make check-planted PREFIX=..."""
import json, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXCL = {}

FILES = {
    "src/paint/color_space.c": "cs",
    "src/scene/node.c": "nd",
    "src/scene/edit.c": "ed",
    "src/scene/scene.c": "sc",
    "src/scene/version.c": "vs",
    "src/scene/walk.c": "wk",
    "src/scene/validate.c": "va",
    "src/scene/emit.c": "em",
    "src/scene/diff.c": "df",
    "src/list/fixed.c": "lf",
    "src/resource/gradient.c": "bg",
    "src/paint/convert.c": "bv",
    "src/resource/stroke.c": "bk",
    "src/resource/mask.c": "mk",
}
LINE_FILTER = {
    "src/store/store.c": r"bytes|fits\(",
    "src/resource/resource.c": r"BYTES|bytes|sat_|palette|rgba|colors|PALETTE|gradient|GRADIENT|stroke|STROKE|MASK|mask",
    "src/list/list.c": r"max_bytes|max_nodes|max_node_depth|NODE_DEPTH_CEILING|gshscene_list_canonical|gshscene_list_check_rule|return canonical_|return check_rule"
    # story 12: the order, the ties, the foreground, the composite helpers and the new equality
    r"|unit|frame|scratch|\btie|ties|nonflat|composite|foreground|context|space_equal|color_equal|open_n|out_n|prev_pos|closing|match\["
    # story 14c: the palette, its paint and its resolution, the entry, truncation
    r"|palette|PALETTE|entry|truncate|instance \?|picture >|list->count = count|list->depth|list->expansion =|resolve"
    # color-paint story P1: the gradient paint, its references, hash and dump
    r"|gradient|GRADIENT"
    # color-paint story P3: the blend modes' names and PDF's group fields, their references, hash and dump
    r"|soft_mask|isolation|knockout|ISOLATION|pdf_default|group_hash_composite|group_dump_pdf|item_release"
    r"|item_picture_depth|picture_depth|0x80u|SCREEN|OVERLAY|DARKEN|LIGHTEN|DODGE|BURN|LIGHT|DIFFERENCE|EXCLUSION"
    r"|MULTIPLY|HUE|SATURATION|COLOR:|LUMINOSITY|\"(screen|overlay|darken|lighten|color|hard|soft|difference|exclusion|multiply|hue|saturation|luminosity)"
    # strokes story S1: the stroke item, its style, centerline and paint helpers, hash and dump
    r"|stroke|STROKE|style|centerline|paint_hash|dump_paint"
    # masks-images-patterns story M1: the mask slot, its placement, its depth and the helpers that compare and hash a map
    r"|mask|MASK|placement|placed\b|map_bits_equal|a->dim|a->m\[i\]\[j\]|a->t\[i\]",
    "src/core/core.c": r"max_bytes|max_nodes|max_node_depth|REFUSED|refused",
}
EXTRA = {
    "src/store/store.c": "bs",
    "src/resource/resource.c": "br",
    "src/list/list.c": "bl",
    "src/core/core.c": "bc",
}
TESTS_EXTRA = ["testBytes", "testCore", "testStore", "testScene_limits", "testOrder", "testList", "testColor", "testDump",
               "testComposite", "testPaint_scene", "testEmit", "testPalette", "testGradient", "testColor_bound",
               "testGroup_fields", "testStroke", "testPlane", "testPlaceholder", "testImage_paint", "testMask"]
TESTS_BY_FILE = {
    "src/paint/color_space.c": ["testColor", "testColor_bound", "testList", "testNode", "testPaint_scene", "testScene_dump", "testPlane"],
    "src/scene/node.c": ["testNode", "testDiff", "testEdit", "testScene", "testScene_dump", "testVersion", "testPaint_scene", "testOrder", "testEmit", "testPalette", "testGradient", "testGroup_fields", "testStroke", "testPlane", "testPlaceholder"],
    "src/scene/edit.c": ["testEdit", "testScene", "testNode", "testPaint_scene", "fuzz-replay", "testPalette", "testPlane", "testPlaceholder"],
    "src/scene/scene.c": ["testScene", "testEdit", "testScene_limits", "testDiff", "testEmit", "testPaint_scene", "fuzz-replay", "testPalette", "testPlane", "testPlaceholder"],
    "src/scene/version.c": ["testVersion", "testScene_dump", "testScene", "testEmit", "testDiff", "testPaint_scene", "testOrder", "testPalette", "testGradient", "testGroup_fields", "testStroke", "testPlane", "testPlaceholder"],
    "src/scene/walk.c": ["testVersion", "testEmit", "testDiff", "testScene_limits", "testOrder", "testStroke"],
    "src/scene/validate.c": ["testScene", "testScene_limits", "testEdit", "testPaint_scene", "fuzz-replay", "testGroup_fields", "testStroke", "testPlane", "testPlaceholder"],
    "src/scene/emit.c": ["testEmit", "testScene_limits", "testVersion", "testDiff", "testOrder", "testPaint_scene", "testPalette", "testGroup_fields", "testStroke", "testPlane", "testPlaceholder"],
    "src/scene/diff.c": ["testDiff", "testScene", "testVersion", "testPaint_scene", "testGlyph", "testPalette", "testGradient", "testGroup_fields", "testStroke", "testPlane", "testPlaceholder"],
    "src/list/fixed.c": ["testPalette", "testGradient", "testPlane", "testPlaceholder", "fuzz-replay"],
    "src/resource/gradient.c": ["testGradient", "testColor_bound", "testDump", "testDump_sink", "fuzz-replay", "fuzz-render", "probe", "testStroke"],
    "src/paint/convert.c": ["testGradient", "testColor_bound", "testMask", "probe"],
    "src/resource/stroke.c": ["testStroke", "testDiff", "testDump", "testDump_sink", "testResource", "testSink",
                              "testPlane", "testPlaceholder", "fuzz-replay", "fuzz-render", "probe"],
    # masks-images-patterns story M1: the resource's unit tests, then the evaluator's known answers (the transfer and the
    # coefficients), the group and the sink that record it, the fuzzers and the cross-target probe
    "src/resource/mask.c": ["testMask", "testComposite", "testGroup_fields", "testDump_sink", "testSink", "testResource", "testDump",
                            "fuzz-replay", "fuzz-render", "probe"],
}

SINK_FILES = {
    "src/sink/sink.c": "sk",
    "src/sink/report.c": "rp",
    "src/sink/dump_sink.c": "ds",
    "src/sink/cancel.c": "cn",
    "src/glyph/glyph.c": "gl",
}
SINK_TESTS = ["testDump_sink", "testSink", "testReport", "testGlyph", "testPalette", "testGradient", "testGroup_fields",
              "testStroke", "testPlane", "testPlaceholder", "fuzz-render", "probe"]

# The image paint's tests (testImage_paint) see the image arms of list.c, diff.c, gradient.c, stroke.c, sink.c and dump_sink.c,
# which no other test reaches; a candidate on those lines was a survivor only because this test was not asked.
for _tests in TESTS_BY_FILE.values():
    if "testImage_paint" not in _tests:
        _tests.append("testImage_paint")
SINK_TESTS.append("testImage_paint")

REL = [("==", "!="), ("!=", "=="), ("<=", "<"), (">=", ">"), ("<", "<="), (">", ">=")]


def strip_strings(line):
    """Blank out string literals and comments so operators inside them are not found."""
    out = []
    i = 0
    in_s = None
    while i < len(line):
        c = line[i]
        if in_s:
            out.append(" ")
            if c == "\\":
                out.append(" ")
                i += 1
            elif c == in_s:
                in_s = None
        elif c in "\"'":
            in_s = c
            out.append(" ")
        elif line.startswith("/*", i):
            j = line.find("*/", i)
            j = len(line) if j < 0 else j + 2
            out.append(" " * (j - i))
            i = j - 1
        elif line.startswith("//", i):
            out.append(" " * (len(line) - i))
            break
        else:
            out.append(c)
        i += 1
    return "".join(out)


def unique_fragment(line, a, b, new_text):
    """Expand [a, b) of line until its text occurs once in the line; returns (fragment, replacement)."""
    lo, hi = a, b
    while True:
        frag = line[lo:hi]
        if line.count(frag) == 1:
            return frag, line[lo:a] + new_text + line[b:hi]
        if lo == 0 and hi == len(line):
            return None
        lo = max(0, lo - 3)
        hi = min(len(line), hi + 3)


def candidates(path):
    text = (ROOT / path).read_text().split("\n")
    flt = re.compile(LINE_FILTER[path]) if path in LINE_FILTER else None
    out = []
    in_comment = False
    for no, raw in enumerate(text, 1):
        stripped = raw.strip()
        if in_comment:
            if "*/" in raw:
                in_comment = False
            continue
        if stripped.startswith("/*") and "*/" not in stripped:
            in_comment = True
            continue
        if not stripped or stripped.startswith(("/*", "*", "//", "#")):
            continue
        if "GSHSCENE_ERR_INTERNAL" in raw:
            continue
        if flt and not flt.search(raw):
            continue
        code = strip_strings(raw)
        # relational and logical operators
        for m in re.finditer(r"(==|!=|<=|>=|&&|\|\||<<|>>|->|<|>)", code):
            op = m.group(1)
            if op in ("<<", ">>", "->"):
                continue
            if op in ("<", ">") and (code[m.start() - 1:m.start()] in ("<", ">", "-") or code[m.end():m.end() + 1] in ("=", "<", ">")):
                continue
            if op in ("<", ">") and "#include" in raw:
                continue
            if op == "&&":
                new = "||"
            elif op == "||":
                new = "&&"
            else:
                new = dict(REL)[op]
            f = unique_fragment(raw, m.start(), m.end(), new)
            if f:
                out.append((no, "op%s" % op, f[0], f[1]))
        # negate a condition
        for kw in ("if (", "while ("):
            idx = code.find(kw)
            if idx >= 0 and (code[:idx].strip() in ("", "}", "} else")):
                start = idx + len(kw)
                depth = 1
                j = start
                while j < len(code) and depth:
                    if code[j] == "(":
                        depth += 1
                    elif code[j] == ")":
                        depth -= 1
                    j += 1
                if depth == 0:
                    cond = raw[start:j - 1]
                    f = unique_fragment(raw, start - 1, j, "(!(" + cond + "))")
                    if f:
                        out.append((no, "neg", f[0], f[1]))
        # delete a statement
        s = stripped
        if s.endswith(";") and not s.startswith(("return", "break", "continue", "goto", "case ", "default", "typedef", "static ", "const ", "int ", "size_t ", "uint", "GSHSCENE_", "GSHGEOM_", "struct ", "unsigned ", "double ", "void ", "char ", "else", "}", "{")) :
            if re.match(r"^[A-Za-z_][A-Za-z0-9_>.\[\]\-*() ]*(\(|=|\+\+|--|\+=|-=)", s) or s.endswith("++;") or s.endswith("--;"):
                indent = raw[: len(raw) - len(raw.lstrip())]
                f = unique_fragment(raw, len(indent), len(raw), ";")
                if f:
                    out.append((no, "del", f[0], f[1]))
        # hash width: a field written with another width
        for old_fn, new_fn in (("gshgeom_hash_u8(", "gshgeom_hash_u32("), ("gshgeom_hash_u32(", "gshgeom_hash_u64("), ("gshgeom_hash_u64(", "gshgeom_hash_u32(")):
            idx = raw.find(old_fn)
            if idx >= 0:
                f = unique_fragment(raw, idx, idx + len(old_fn), new_fn)
                if f:
                    out.append((no, "hw" + old_fn[len("gshgeom_hash_"):-1], f[0], f[1]))
        # a string literal that is output text or a name: its first letter changed
        if path in STRING_FILES:
            for m in re.finditer(r'"([A-Za-z][^"\\]*)"', raw):
                lit = m.group(1)
                if lit.startswith(("/dev", "%")) and False:
                    continue
                a = m.start(1)
                ch = raw[a]
                new_ch = "Z" if ch != "Z" else "Y"
                f = unique_fragment(raw, a, a + 1, new_ch)
                if f:
                    out.append((no, "str", f[0], f[1]))
            for m in re.finditer(r"%016llx|%016|%08" if path in SINK_FILES else r"%016llx", raw):
                f = unique_fragment(raw, m.start(), m.end(), "%llx" if m.group(0) == "%016llx" else "%")
                if f:
                    out.append((no, "wd", f[0], f[1]))
        # swap returned results
        m = re.search(r"return (GSHSCENE_ERR_(INVALID|LIMIT|UNSUPPORTED));", raw)
        if m:
            swap = {"INVALID": "LIMIT", "LIMIT": "INVALID", "UNSUPPORTED": "INVALID"}[m.group(2)]
            f = unique_fragment(raw, m.start(1), m.end(1), "GSHSCENE_ERR_" + swap)
            if f:
                out.append((no, "ret", f[0], f[1]))
    return out


STRING_FILES = {"src/resource/mask.c", "src/scene/version.c", "src/scene/validate.c", "src/scene/node.c", "src/list/list.c",
                "src/sink/report.c", "src/sink/dump_sink.c", "src/sink/sink.c", "src/resource/gradient.c",
                "src/resource/stroke.c"}


def main():
    plants = []
    if "--sink" in sys.argv:
        allfiles = dict(SINK_FILES)
        for path in SINK_FILES:
            TESTS_BY_FILE[path] = SINK_TESTS
    else:
        allfiles = dict(FILES)
        allfiles.update(EXTRA)
    only_lines = None
    if "--lines" in sys.argv:
        # The lines tools/relocate-plants.py --drop found edited or added since the plants were in step with the file.
        only_lines = {f: [tuple(r) for r in rs] for f, rs in json.load(open(sys.argv[sys.argv.index("--lines") + 1]))["changed"].items()}
    for path, tag in allfiles.items():
        seen = {}
        for no, kind, frag, new in candidates(path):
            if only_lines is not None and not any(lo <= no <= hi for lo, hi in only_lines.get(path, [])):
                continue
            k = (no, kind)
            seen[k] = seen.get(k, 0) + 1
            pid = "%s-%d-%s%s" % (tag, no, {"op==": "eq", "op!=": "ne", "op<=": "le", "op>=": "ge", "op<": "lt", "op>": "gt", "op&&": "and", "op||": "or"}.get(kind, kind), "" if seen[k] == 1 else str(seen[k]))
            if pid in EXCL:
                continue
            plants.append((pid, "srcl", path, "%d:%s" % (no, frag), new, TESTS_BY_FILE.get(path, TESTS_EXTRA)))
    if "--new" in sys.argv or only_lines is not None:
        # Only the candidates that the committed tables do not already hold (by what they change, not by id: a plant keeps
        # its id when it moves, so a new candidate can carry the id of another): the ones to sweep after a source edit.  An
        # id that another plant holds gets a suffix.
        held = set()
        ids = set()
        for name in ("scene-plants.json", "sink-plants.json"):
            for e in json.load(open(ROOT / "tools" / name)):
                held.add((e[2], e[3], e[4]))
                ids.add(e[0])
        fresh = []
        for p in plants:
            if (p[2], p[3], p[4]) in held:
                continue
            pid = p[0]
            n = 1
            while pid in ids:
                n += 1
                pid = "%s.%d" % (p[0], n)
            ids.add(pid)
            fresh.append((pid,) + tuple(p[1:]))
        plants = fresh
    json.dump(plants, sys.stdout)


main()
