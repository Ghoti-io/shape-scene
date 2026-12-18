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
"""Move the generated line-addressed plants to the lines their text is on now.

    python3 tools/relocate-plants.py [--drop REMOVED.json] [TABLE.json ...]

With no table, the three that hold line-addressed plants are done in place: tools/scene-plants.json, tools/sink-plants.json and
tools/equivalent-plants.json.  ``python3 tools/check-planted.py --anchors`` (``make check-plant-anchors``, in ``make test``) is
what says that one is needed.

The generated plants are addressed by line (``LINE:FRAGMENT``), so a source edit that inserts or deletes lines leaves the plants
below it pointing at other lines.  Each plant that does not apply to the file as it is now is looked up in the file's history: the
newest revision of the file at which the plant applied (the fragment on that line exactly once) is aligned with the file now
(difflib's longest matching blocks, over whole lines), and the plant moves to the line its line is now, provided that line and the
lines on either side of it are unchanged, so that a line of text that is common (``return GSHSCENE_ERR_INVALID;``) cannot move
to another one of its kind.  The ids keep their old numbers (they only have to be unique).

A plant that cannot move, because the line it mutated was edited or deleted, or because it applied at no revision, is not left
pointing at something else.  It is taken out of the table when ``--drop`` names a file, and written there with the reason and
the lines of the file now that replaced the line it was on; ``tools/gen-scene-plants.py --new`` then writes the candidates for the
new text, and the sweep says which of them a test catches.  Without ``--drop`` a plant that cannot move is left as it is, which
is what ``--anchors`` then reports.

Prints on stderr how many plants moved, stayed and were left or dropped, by reason.
"""
import difflib
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TABLES = ["tools/scene-plants.json", "tools/sink-plants.json", "tools/equivalent-plants.json"]
DEPTH = 400


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True).stdout


def applies(lines, spec):
    number, _, fragment = spec.partition(":")
    return number.isdigit() and fragment != "" and 1 <= int(number) <= len(lines) and lines[int(number) - 1].count(fragment) == 1


class History:
    """The revisions of each file, newest first, their text, and the alignment of each with the file now."""

    def __init__(self):
        self.revs = {}
        self.texts = {}
        self.now = {}
        self.aligned = {}

    def current(self, fname):
        if fname not in self.now:
            self.now[fname] = (ROOT / fname).read_text().split("\n")
        return self.now[fname]

    def revisions(self, fname):
        if fname not in self.revs:
            self.revs[fname] = git("log", "--format=%H", "-%d" % DEPTH, "--", fname).split()
        return self.revs[fname]

    def text(self, rev, fname):
        key = (rev, fname)
        if key not in self.texts:
            self.texts[key] = git("show", "%s:%s" % (rev, fname)).split("\n")
        return self.texts[key]

    def alignment(self, rev, fname):
        """(map, opcodes): map takes a line of the revision to its line now when the line and its neighbors are unchanged."""
        key = (rev, fname)
        if key not in self.aligned:
            old, new = self.text(rev, fname), self.current(fname)
            matcher = difflib.SequenceMatcher(None, old, new, autojunk=False)
            equal = {}
            for block in matcher.get_matching_blocks():
                for k in range(block.size):
                    equal[block.a + k + 1] = block.b + k + 1
            mapping = {}
            for n, m in equal.items():
                # a neighbor that is not there (the first or last line) agrees; one that is must have moved with it
                if all((n + d not in range(1, len(old) + 1)) or (m + d not in range(1, len(new) + 1)) or equal.get(n + d) == m + d
                       for d in (-1, 1)):
                    mapping[n] = m
            self.aligned[key] = (mapping, matcher.get_opcodes())
        return self.aligned[key]


def replaced_lines(opcodes, n):
    """Where the old line n went when it was edited: the new lines (lo, hi), inclusive, or None when it was only deleted."""
    for tag, i1, i2, j1, j2 in opcodes:
        if i1 < n <= i2:
            return (j1 + 1, j2) if tag == "replace" and j2 > j1 else None
    return None


def main():
    args = sys.argv[1:]
    drop_file = None
    if args[:1] == ["--drop"] and len(args) >= 2:
        drop_file, args = args[1], args[2:]
    if any(a.startswith("-") for a in args):
        sys.exit(__doc__)
    tables = args or TABLES
    history = History()
    counts = {"moved": 0, "stayed": 0, "left": 0, "dropped": 0}
    reasons = {}
    removed = []
    used = {}  # file -> {revision: plants that were found at it}
    for path in tables:
        table = json.loads((ROOT / path).read_text())
        kept = []
        for entry in table:
            if entry[1] != "srcl":
                kept.append(entry)
                continue
            fname = entry[2]
            current = history.current(fname)
            if applies(current, entry[3]):
                counts["stayed"] += 1
                kept.append(entry)
                continue
            line, _, fragment = entry[3].partition(":")
            reason = "applied at no revision of the file, so it was stale before"
            span = None
            for rev in history.revisions(fname):
                if not applies(history.text(rev, fname), entry[3]):
                    continue
                used.setdefault(fname, {}).setdefault(rev, 0)
                used[fname][rev] += 1
                mapping, opcodes = history.alignment(rev, fname)
                n = int(line)
                if n in mapping and applies(current, "%d:%s" % (mapping[n], fragment)):
                    entry[3] = "%d:%s" % (mapping[n], fragment)
                    counts["moved"] += 1
                    kept.append(entry)
                    reason = None
                    break
                span = replaced_lines(opcodes, n)
                reason = ("its line was edited (it is now line%s)" % (" %d" % span[0] if span[0] == span[1] else "s %d to %d" % span)
                          if span else "its line was deleted")
                if n in mapping:
                    reason = "its line is unchanged and its neighbors were edited, so the same text may stand somewhere else now"
                    span = (max(1, mapping[n] - 1), mapping[n] + 1)
                break
            if reason is None:
                continue
            reasons[reason.split(" (")[0]] = reasons.get(reason.split(" (")[0], 0) + 1
            if drop_file:
                counts["dropped"] += 1
                removed.append({"id": entry[0], "table": path, "file": fname, "anchor": entry[3], "replacement": entry[4],
                                "reason": reason, "now": list(span) if span else None})
            else:
                counts["left"] += 1
                kept.append(entry)
        (ROOT / path).write_text(json.dumps(kept, indent=0) + "\n")
    if drop_file:
        # The lines of each file that the plants were last in step with and that are not there now, edited or added: the
        # lines whose candidates tools/gen-scene-plants.py --lines writes.  The baseline of a file is the revision most of
        # its plants were found at.
        changed = {}
        baseline = {}
        for fname, found in used.items():
            rev = max(found, key=lambda r: (found[r], -history.revisions(fname).index(r)))
            baseline[fname] = rev
            mapping, _ = history.alignment(rev, fname)
            now = history.current(fname)
            same = set(mapping.values())
            ranges = []
            for n in range(1, len(now) + 1):
                if n in same:
                    continue
                if ranges and ranges[-1][1] == n - 1:
                    ranges[-1][1] = n
                else:
                    ranges.append([n, n])
            changed[fname] = ranges
        Path(drop_file).write_text(json.dumps({"baseline": baseline, "changed": changed, "removed": removed}, indent=0) + "\n")
    print("relocate-plants: %d moved, %d stayed, %d left, %d dropped" % tuple(counts[k] for k in ("moved", "stayed", "left", "dropped")),
          file=sys.stderr)
    for reason, n in sorted(reasons.items(), key=lambda kv: -kv[1]):
        print("  %5d  %s" % (n, reason), file=sys.stderr)


if __name__ == "__main__":
    main()
