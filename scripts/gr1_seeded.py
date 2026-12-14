#!/usr/bin/env python3
"""Compare the GR(1) repair tools' repairs of seeded mutants with their bases.

usage: gr1_seeded.py --stratum NAME RUN SUBJECTS [--stratum ...]
           --compare COMPARE --out DIR [--jobs N] [--timeout S]

Each --stratum names one run of the GR(1) tools (GLASS, JVTS-Repair and
AMT13) on a Spectra seeded corpus: RUN is the tracked run
(experiments/2026-12-journal/gr1/seeded/ or asm-seeded/), whose out.tar.xz
holds every job's .out and whose readable.txt lists the mutants the tools
read, and SUBJECTS is the corpus's subjects/ directory
(examples/spectra-seeded/subjects or
examples/spectra-assumption-seeded/subjects), with spec.spectra and
fixes/base.spectra in each <id>/; every stratum's subjects are checked
for them before anything runs. The step is the one of the paper
repository's data/gr1-seeded-2026-12 and data/gr1-asm-seeded-2026-12
(split_repairs.py, compare_all.sh, recovery_tsv.py), ported as one declared
step.

1. Split. Each repair a tool printed becomes
   OUT/NAME/repairs/<tool>/<id>/repair_<n>.spectra: the subject's
   spec.spectra with the repair's assumption lines appended, GLASS's value
   sets rewritten (gr1_screen.split). The reader takes any import that ends
   in DwyerPatterns.spectra, so the repair files need not sit beside the
   subject. OUT/NAME/repairs.tsv lists them (tool, id, repair, lines).

2. Compare. PEREDUR's compare, under its default pair order, on each tool
   and mutant with a repair against the subject's fixes/ (its base): one
   call per tool and mutant, with --jobs N solver calls in flight and a cap
   of --timeout seconds on the call. Its output goes to
   OUT/NAME/compare/<tool>.<id>.out and .err. A call that fails, or prints
   no Summary line, or whose Summary does not count every repair, stops the
   step.

3. Recovery. OUT/NAME/recovery.tsv has one row per tool and mutant with a
   repair: tool, id, repairs, and compare's counts of repairs equivalent to,
   strictly stronger than, strictly weaker than and incomparable with the
   base, and timed out. A repair recovers the base when it is equivalent or
   strictly stronger. OUT/recovery.tsv holds every stratum's rows, with the
   stratum's NAME as its first column.

Every step runs again on a rerun; nothing is resumed.
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gr1_screen  # noqa: E402

COUNTS = ("equivalent", "stronger", "weaker", "incomparable", "timeout")
COLUMNS = ("tool", "id", "repairs") + COUNTS
SUMMARY = re.compile(r"^Summary: (\d+) equivalent, (\d+) strictly stronger, "
                     r"(\d+) strictly weaker, (\d+) incomparable, "
                     r"(\d+) timeout$")


def subject_files(run: Path, subjects: Path) -> dict:
    """{id: spec.spectra relative to SUBJECTS}, for each mutant the tools
    read (the run's readable.txt)."""
    files = {}
    for sid in gr1_screen.readable_files(run / "readable.txt"):
        for need in (subjects / sid / "spec.spectra",
                     subjects / sid / "fixes" / "base.spectra"):
            if not need.is_file():
                raise SystemExit(f"gr1_seeded.py: no {need}")
        files[sid] = f"{sid}/spec.spectra"
    return files


def summary_counts(text: str):
    """compare's five Summary counts, or None without a Summary line."""
    for line in text.splitlines():
        m = SUMMARY.match(line)
        if m:
            return tuple(int(g) for g in m.groups())
    return None


def compare(args, subjects: Path, repairs: Path, dest: Path) -> list:
    """One recovery row per tool and mutant with a repair."""
    dest.mkdir()
    rows = []
    for tool_dir in sorted(p for p in repairs.iterdir() if p.is_dir()):
        for sid_dir in sorted(tool_dir.iterdir()):
            tool, sid = tool_dir.name, sid_dir.name
            n = len(list(sid_dir.glob("repair_*.spectra")))
            cmd = [args.compare, "--repairs", str(sid_dir), "--ideals",
                   str(subjects / sid / "fixes"), "--jobs", str(args.jobs)]
            try:
                proc = subprocess.run(cmd, capture_output=True, text=True,
                                      timeout=args.timeout)
            except subprocess.TimeoutExpired:
                raise SystemExit(f"gr1_seeded.py: compare of {tool} {sid} "
                                 f"over its {args.timeout:.0f} s cap")
            (dest / f"{tool}.{sid}.out").write_text(proc.stdout)
            (dest / f"{tool}.{sid}.err").write_text(proc.stderr)
            counts = summary_counts(proc.stdout)
            if proc.returncode != 0 or counts is None:
                raise SystemExit(f"gr1_seeded.py: compare of {tool} {sid} "
                                 f"exited {proc.returncode}"
                                 + ("" if counts else ", with no Summary"))
            if sum(counts) != n:
                raise SystemExit(f"gr1_seeded.py: compare of {tool} {sid} "
                                 f"counts {sum(counts)} of {n} repairs")
            rows.append(dict(zip(COLUMNS, (tool, sid, n) + counts)))
            print(f"{tool} {sid}: {' '.join(map(str, counts))}", flush=True)
    return sorted(rows, key=lambda r: (r["tool"], r["id"]))


def write_tsv(path: Path, columns, rows) -> None:
    with open(path, "w") as handle:
        handle.write("\t".join(columns) + "\n")
        for r in rows:
            handle.write("\t".join(str(r[c]) for c in columns) + "\n")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--stratum", nargs=3, action="append", required=True,
                    metavar=("NAME", "RUN", "SUBJECTS"))
    ap.add_argument("--compare", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--timeout", type=float, default=14400)
    args = ap.parse_args(argv)
    names = [s[0] for s in args.stratum]
    if len(set(names)) != len(names):
        ap.error(f"a stratum is named twice: {names}")
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    strata = [(name, Path(run), Path(subjects),
               subject_files(Path(run), Path(subjects)))
              for name, run, subjects in args.stratum]
    every = []
    for name, run, subjects, files in strata:
        here = out / name
        if here.exists():
            shutil.rmtree(here)
        here.mkdir()
        raw = gr1_screen.extract(run / "out.tar.xz", here / "work")
        (here / "repairs").mkdir()
        listed, cut = gr1_screen.split(raw, subjects, files,
                                       here / "repairs")
        write_tsv(here / "repairs.tsv", ("tool", "id", "repair", "lines"),
                  [dict(zip(("tool", "id", "repair", "lines"), r))
                   for r in listed])
        print(f"{name}: {len(listed)} repairs written, {cut} unfinished "
              f"blocks skipped", flush=True)
        rows = compare(args, subjects, here / "repairs", here / "compare")
        write_tsv(here / "recovery.tsv", COLUMNS, rows)
        shutil.rmtree(here / "work")
        every += [{"stratum": name, **r} for r in rows]
        print(f"{here / 'recovery.tsv'}: {len(rows)} rows, "
              f"{sum(r['repairs'] for r in rows)} repairs")
    write_tsv(out / "recovery.tsv", ("stratum",) + COLUMNS, every)
    return 0


if __name__ == "__main__":
    sys.exit(main())
