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
below it pointing at other lines.  Worse, a fragment of one character or one operator is "on the line exactly once" on many
lines, so a stale plant can apply by chance to a line it was never written for, and nothing but a sweep would see it.  So every
plant is looked up in history, whether it applies now or not: the revision of its file that was current when its anchor was
written (the oldest commit of its table that holds this id with this anchor; for an anchor in no commit, the newest revision of
the file at which it applied) is aligned with the file now (difflib's longest matching blocks, over whole lines), and the plant
moves to the line its line is now, provided that line and the lines on either side of it are unchanged, so that a line of text
that is common (``return GSHSCENE_ERR_INVALID;``) cannot move to another one of its kind.  The ids keep their old numbers (they
only have to be unique).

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


def table_history(path):
    """The commits of a table, newest first."""
    return git("log", "--format=%H", "--", path).split()


def base_revision(cache, path, entry):
    """The commit of the table whose source revision this anchor was written against: the oldest commit holding this id with this
    anchor, in the unbroken run that reaches the table as it is.  None when the table never held it."""
    commits = cache.setdefault(path, table_history(path))
    found = None
    for commit in commits:
        key = (commit, path)
        if key not in cache:
            try:
                cache[key] = {e[0]: e[3] for e in json.loads(git("show", "%s:%s" % (commit, path)))}
            except ValueError:
                cache[key] = {}
        if cache[key].get(entry[0]) == entry[3]:
            found = commit
        elif found:
            break
    return found


def main():
    args = sys.argv[1:]
    drop_file = None
    if args[:1] == ["--drop"] and len(args) >= 2:
        drop_file, args = args[1], args[2:]
    if any(a.startswith("-") for a in args):
        sys.exit(__doc__)
    tables = args or TABLES
    history = History()
    cache = {}
    counts = {"moved": 0, "stayed": 0, "left": 0, "dropped": 0, "unverified": 0}
    reasons = {}
    removed = []
    used = {}  # file -> {revision: plants dropped against it}
    for path in tables:
        table = json.loads((ROOT / path).read_text())
        kept = []
        for entry in table:
            if entry[1] != "srcl":
                kept.append(entry)
                continue
            fname = entry[2]
            current = history.current(fname)
            line, _, fragment = entry[3].partition(":")
            n = int(line) if line.isdigit() else 0
            rev = base_revision(cache, path, entry)
            if rev is None or not applies(history.text(rev, fname), entry[3]):
                rev = next((r for r in history.revisions(fname) if applies(history.text(r, fname), entry[3])), None)
            reason, span = None, None
            if rev is None:
                if applies(current, entry[3]):
                    counts["unverified"] += 1  # it applies, and no revision says what it was written for
                    kept.append(entry)
                    continue
                reason = "applied at no revision of the file, so it was stale before"
            else:
                mapping, opcodes = history.alignment(rev, fname)
                if n in mapping and applies(current, "%d:%s" % (mapping[n], fragment)):
                    counts["moved" if mapping[n] != n else "stayed"] += 1
                    entry[3] = "%d:%s" % (mapping[n], fragment)
                    kept.append(entry)
                    continue
                span = replaced_lines(opcodes, n)
                reason = ("its line was edited (it is now line%s)" % (" %d" % span[0] if span[0] == span[1] else "s %d to %d" % span)
                          if span else "its line was deleted")
                if n in mapping:
                    reason = "its line is unchanged and its neighbors were edited, so the same text may stand somewhere else now"
                    span = (max(1, mapping[n] - 1), mapping[n] + 1)
                used.setdefault(fname, {}).setdefault(rev, 0)
                used[fname][rev] += 1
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
        # The lines of each file that are not what the dropped plants were written against: edited or added since each such
        # revision.  These are the lines whose candidates tools/gen-scene-plants.py --lines writes.
        changed = {}
        for fname, revs in used.items():
            now = history.current(fname)
            same = None
            for rev in revs:
                mapping, _ = history.alignment(rev, fname)
                same = set(mapping.values()) if same is None else same & set(mapping.values())
            ranges = []
            for n in range(1, len(now) + 1):
                if n in same:
                    continue
                if ranges and ranges[-1][1] == n - 1:
                    ranges[-1][1] = n
                else:
                    ranges.append([n, n])
            changed[fname] = ranges
        Path(drop_file).write_text(json.dumps({"changed": changed, "removed": removed}, indent=0) + "\n")
    print("relocate-plants: %d moved, %d stayed, %d unverified, %d left, %d dropped" % tuple(
        counts[k] for k in ("moved", "stayed", "unverified", "left", "dropped")), file=sys.stderr)
    for reason, n in sorted(reasons.items(), key=lambda kv: -kv[1]):
        print("  %5d  %s" % (n, reason), file=sys.stderr)


if __name__ == "__main__":
    main()
