#!/usr/bin/env python3
"""Check that the rerun's non-climbing arms repeat the paper's sweeps' repairs.

PR #274 changes only what the climb runs on, so an arm with the climb off
(base, random/base, only-remove, only-novelty, no-climb) should return the same
repairs as its twin in sweeps F, T and R, run for run, wherever no tool call
timed out. PR #275's symbolic backend should not change a verdict either. A
twin is the run directory of the same name in one of the final-engine
checkout's result trees (TWINS). The twins must agree byte for byte in every
repair_*.json and in the accumulated set (the files under accumulated/, less
the elapsed-time column of its index.tsv), as in
2026-11-26-one-way-wall/scripts/check_repairs.py.

Prints one line per pair that differs, then per tree and per subject the pairs
checked, differing and without a local twin. Not every twin is kept locally
(the final-engine checkout holds part of sweep F's seeded runs), so a run
without a twin is counted, not an error. Exits 1 if any pair differs.

Usage: check_repairs.py [EXPERIMENTS_DIR [FINAL_EXPERIMENTS_DIR]]
"""

import collections
import sys
from pathlib import Path

TREES = ("results-maximal-rerun", "results-maximal-rerun-large",
         "results-maximal-rerun-lpc", "results-maximal-rerun-lmcps",
         "results-maximal-rerun-seeded", "results-maximal-rerun-seeded-extra")
# The final-engine trees that hold twins, searched in order.
TWINS = ("results-final-engine", "results-one-way", "results-final-engine-seeded",
         "results-final-engine-seeded-random", "results-one-way-seeded",
         "results-extra-seeds-seeded", "results-seeded-m09-extra",
         "results-seeded-random-extra", "results-seeded-random-extra-farm")
# (sweep, level, selection) of the arms with the climb off.
NON_CLIMBING = {("F", "base", "nsga2-apportion"), ("F", "base", "random"),
                ("F", "only-remove", "nsga2-apportion"),
                ("F", "only-novelty", "nsga2-apportion"),
                ("T", "no-climb", "nsga2-apportion")}
DEFAULT_FINAL = Path("~/projects/peredur/.claude/worktrees/final-engine/experiments")


def files(run):
    """Relative path -> bytes of every file that holds a repair."""
    out = {p.name: p.read_bytes() for p in run.glob("repair_*.json")}
    acc = run / "accumulated"
    if acc.is_dir():
        out.update({f"accumulated/{p.relative_to(acc)}": p.read_bytes()
                    for p in acc.rglob("*") if p.is_file() and p.name != "index.tsv"})
        index = acc / "index.tsv"
        if index.exists():
            # file, generation, elapsed_s: the elapsed time is a timing.
            out["accumulated/index.tsv"] = b"\n".join(
                b"\t".join(line.split(b"\t")[:2])
                for line in index.read_bytes().splitlines())
    return out


def arm(run):
    # sweep_<S>_<level>_<selection>_<weakening>_<metric>_<spec>_seed<NN>
    _, sweep, level, selection, rest = run.name.split("_", 4)
    return (sweep, level, selection), rest.split("_", 2)[2].rsplit("_seed", 1)[0]


def main(argv):
    here = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().parents[2]
    final = Path(argv[2] if len(argv) > 2 else DEFAULT_FINAL).expanduser()
    twin_trees = [final / t for t in TWINS if (final / t).is_dir()]
    counts = collections.defaultdict(collections.Counter)
    by_subject = collections.defaultdict(collections.Counter)
    for tree in TREES:
        for run in sorted((here / tree).glob("sweep_*")):
            key, subject = arm(run)
            if key not in NON_CLIMBING:
                continue
            other = next((t / run.name for t in twin_trees if (t / run.name).is_dir()), None)
            if other is None:
                counts[tree]["no twin"] += 1
                continue
            counts[tree]["pairs"] += 1
            by_subject[subject]["pairs"] += 1
            a, b = files(run), files(other)
            bad = sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))
            if bad:
                counts[tree]["differ"] += 1
                by_subject[subject]["differ"] += 1
                print(f"differs: {tree}/{run.name} vs {other.parent.name}: "
                      f"{len(bad)} file(s), e.g. {bad[0]}")
    for tree in TREES:
        c = counts[tree]
        print(f"{tree}: {c['pairs']} pairs, {c['differ']} differ, "
              f"{c['no twin']} without a local twin")
    for subject, c in sorted(by_subject.items()):
        if c["differ"]:
            print(f"  {subject}: {c['differ']} of {c['pairs']} differ")
    return 1 if any(c["differ"] for c in counts.values()) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
