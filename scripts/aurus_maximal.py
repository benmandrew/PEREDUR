#!/usr/bin/env python3
"""Reduce each AuRUS run's solutions to that run's maximal set.

    python3 scripts/aurus_maximal.py AURUS_OUT [--subjects SUBJECT...] \\
        [--maximal build-release/maximal] [--order pair] [--jobs 8] \\
        [--timeout 20]

AURUS_OUT is an aurus phase's output (scripts/aurus_campaign.py): one
`<subject>/seed-NN/` directory per run, holding AuRUS's `spec<i>.tlsf`
solutions, and `aurus_results.csv` with a row per finished run. For each run
with a row, this runs PEREDUR's `maximal` over its solutions under the
implication order PEREDUR's own runs filter with (`--order`, the
`filters.implication_order` key, `pair` in every journal arm), and writes
`maximal.tsv` into the run directory: a header, then one solution a line with
its mutual-implication class. A solution structurally identical to an earlier
one is listed once, as `maximal` reports it, and a run with no solutions gets
a header alone. scripts/pool_members.py reads these as the members of the
arm `aurus` (`members = "aurus"` in the pooled design).

A run whose maximal.tsv exists is skipped, so a killed pass resumes. A run
`maximal` fails on, or one with a solution it cannot parse, gets no
maximal.tsv and is named on stderr. Exits 0 only when every run with a row
has its maximal.tsv.

Stdlib only.
"""

import argparse
import csv
import os
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
RESULTS = "aurus_results.csv"
LISTING = "maximal.tsv"
SOLUTION = re.compile(r"^spec(\d+)\.tlsf$")
# `maximal`'s report: a count line per measure, then one line a survivor.
REPORT_COUNT = re.compile(r"^(files|distinct|maximal|classes|unparsed)\s+(\d+)$")
REPORT_CLASS = re.compile(r"^class (\d+)  (\S+)(?:  \(\+\d+ identical\))?$")


def solutions(run: Path) -> list:
    """The run's solution files in AuRUS's own order."""
    return sorted((f for f in os.listdir(run) if SOLUTION.match(f)),
                  key=lambda f: int(SOLUTION.match(f).group(1)))


def parse_report(text: str) -> tuple:
    """(counts, [(file, class)]) from `maximal`'s stdout."""
    counts, rows = {}, []
    for line in text.splitlines():
        if m := REPORT_COUNT.match(line):
            counts[m.group(1)] = int(m.group(2))
        elif m := REPORT_CLASS.match(line):
            rows.append((m.group(2), int(m.group(1))))
    return counts, rows


def reduce_run(run: Path, args) -> int:
    """Write run/maximal.tsv; the number of survivors."""
    names = solutions(run)
    rows = []
    if names:
        proc = subprocess.run(
            [args.maximal, *(str(run / n) for n in names), "--order",
             args.order, "--jobs", str(args.jobs), "--timeout",
             str(args.timeout)],
            capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(f"maximal exited {proc.returncode}: "
                               f"{proc.stderr.strip()[-500:]}")
        counts, found = parse_report(proc.stdout)
        if counts.get("unparsed"):
            raise RuntimeError(f"maximal could not parse {counts['unparsed']} "
                               f"of {len(names)} solutions: "
                               f"{proc.stderr.strip()[-500:]}")
        if counts.get("files") != len(names) or len(found) != counts.get(
                "maximal"):
            raise RuntimeError(f"maximal's report does not add up: {counts}, "
                               f"{len(found)} survivors listed")
        rows = [(os.path.relpath(path, run), cls) for path, cls in found]
    tmp = run / (LISTING + ".part")
    with open(tmp, "w") as handle:
        handle.write("file\tclass\n")
        handle.writelines(f"{name}\t{cls}\n" for name, cls in rows)
    os.replace(tmp, run / LISTING)
    return len(rows)


def finished_runs(out: Path, subjects) -> list:
    """The run directories aurus_results.csv records, in its order."""
    with open(out / RESULTS, newline="") as handle:
        rows = list(csv.DictReader(handle))
    return [out / r["out_dir"] for r in rows
            if subjects is None or r["subject"] in subjects]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path, help="an aurus phase's output directory")
    ap.add_argument("--subjects", nargs="*", default=None)
    ap.add_argument("--maximal", default=os.environ.get(
        "PEREDUR_MAXIMAL", str(REPO_ROOT / "build-release" / "maximal")))
    ap.add_argument("--order", default="pair", choices=("pair", "implication"))
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--timeout", type=int, default=20,
                    help="maximal's per-black-call budget (s)")
    args = ap.parse_args(argv)
    try:
        runs = finished_runs(args.out, args.subjects)
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    failed = []
    for run in runs:
        if (run / LISTING).exists():
            continue
        try:
            kept = reduce_run(run, args)
        except (OSError, RuntimeError) as exc:
            print(f"{run}: FAILED {exc}", file=sys.stderr, flush=True)
            failed.append(run)
            continue
        print(f"{run.relative_to(args.out)}: {kept} maximal", flush=True)
    if failed:
        print(f"incomplete: {len(failed)} of {len(runs)} runs",
              file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
