#!/usr/bin/env python3
"""Compare the GR(1) repair tools' repairs of seeded mutants with their bases.

usage: gr1_seeded.py --stratum NAME RUN SUBJECTS [--stratum ...]
           --compare COMPARE --out DIR [--jobs N] [--timeout S]
       gr1_seeded.py tables --recovery TSV --stratum NAME RUN SUBJECTS
           [--stratum ...] --out DIR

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

`tables` counts tab:gr1-seeded's tool columns from the recovery step's
OUT/recovery.tsv (--recovery), each stratum's RUN/outcomes.tsv and each
mutant's SUBJECTS/<id>/seed.json. It is the paper repository's tables.py of
data/gr1-seeded-2026-12 (stratum `guarantee`) and data/gr1-asm-seeded-2026-12
(stratum `assumption`), ported. A mutant's group is `weak` when every fault
is in an assumption (every seed.json slot is asm[...]) and the mutant is
strictly stronger than its base, `side` when every fault is in an assumption
and the two are incomparable, and `gar` when a fault is in a guarantee. A
tool returns a repair on a mutant when its outcome is repair or cap, or a
timeout that printed repairs; a repair recovers the target when compare
finds it equivalent to the base or strictly stronger. Adding assumptions
cannot recover a side mutant under the pair order, since the base's
assumptions do not imply the mutant's, and the step stops if one is. The
assumption stratum must hold no gar mutant.

- DIR/gr1-seeded-tools.csv: per stratum, group and tool, the mutants, those
  with a repair (repair) and those recovered (recovered), and the tool's
  repairs on them (repairs), split into those that imply the target
  (implying: equivalent or strictly stronger) and those that do not
  (not_implying: strictly weaker or incomparable), with compare's timeouts.
- DIR/numbers-gr1-seeded.tex and DIR/numbers-gr1-asm-seeded.tex: the paper's
  \\GroneSeeded... and \\GroneAsmSeeded... macros, the same names and values
  as the paper repository's files of those names.
"""
from __future__ import annotations

import argparse
import csv
import json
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


TOOL_MACROS = {"GLASS": "Glass", "JVTS-Repair": "Jvts", "AMT13": "Amt"}
GROUPS = ("weak", "side", "gar")
RELATIONS = {"strictly stronger than": "weak", "incomparable": "side"}
# The stratum names `tables` knows, and the macro file each one writes.
FAMILIES = {"guarantee": "numbers-gr1-seeded.tex",
            "assumption": "numbers-gr1-asm-seeded.tex"}
TABLE_COLUMNS = ("stratum", "group", "tool", "mutants", "repair",
                 "recovered", "repairs", "implying", "not_implying",
                 "timeout")


def read_rows(path: Path) -> list:
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle, delimiter="\t"))


def mutant_group(seed: dict) -> str:
    """weak, side or gar, from seed.json's slots and relation."""
    slots = [s.strip() for s in seed["slots"].split(";;")]
    if not all(s.startswith("asm[") for s in slots):
        return "gar"
    if seed["relation"] not in RELATIONS:
        raise SystemExit(f"gr1_seeded.py: an assumption-only mutant with "
                         f"relation {seed['relation']!r}")
    return RELATIONS[seed["relation"]]


def found(row: dict) -> bool:
    """Whether a tool returned at least one repair: a timeout that printed
    repairs counts, as tab:construction counts it."""
    return row["outcome"] in ("repair", "cap") or (
        row["outcome"] == "timeout" and int(row["distinct"] or 0) > 0)


def stratum_counts(name: str, run: Path, subjects: Path,
                   recovery: dict) -> tuple:
    """The stratum's mutants ({id: seed.json}) and its rows of
    gr1-seeded-tools.csv, one per group and tool."""
    outcomes = read_rows(run / "outcomes.tsv")
    ids = sorted({r["id"] for r in outcomes})
    seeds = {}
    for sid in ids:
        path = subjects / sid / "seed.json"
        if not path.is_file():
            raise SystemExit(f"gr1_seeded.py: no {path}")
        seeds[sid] = json.loads(path.read_text())
    pairs = {(r["tool"], r["id"]) for r in outcomes}
    if (len(pairs) != len(outcomes)
            or pairs != {(t, i) for t in TOOL_MACROS for i in ids}):
        raise SystemExit(f"gr1_seeded.py: {run / 'outcomes.tsv'} does not "
                         f"hold one row per tool and each of its "
                         f"{len(ids)} mutants")
    rows = {(g, t): dict(zip(TABLE_COLUMNS, (name, g, t) + (0,) * 7))
            for g in GROUPS for t in TOOL_MACROS}
    for row in outcomes:
        tool, sid = row["tool"], row["id"]
        group = mutant_group(seeds[sid])
        rec = recovery.get((name, tool, sid))
        # Every tool and mutant with a repair has a compare row, and no other.
        if (rec is not None) != (int(row["distinct"] or 0) > 0):
            raise SystemExit(f"gr1_seeded.py: {name} {tool} {sid}: "
                             f"{row['distinct'] or 0} distinct repairs but "
                             f"{'a' if rec else 'no'} recovery row")
        implying = (int(rec["equivalent"]) + int(rec["stronger"])
                    if rec else 0)
        if implying and group == "side":
            raise SystemExit(f"gr1_seeded.py: {tool} recovers the sideways "
                             f"mutant {sid}, which adding assumptions "
                             f"cannot")
        r = rows[group, tool]
        r["mutants"] += 1
        r["repair"] += found(row)
        r["recovered"] += implying > 0
        if rec:
            r["repairs"] += int(rec["repairs"])
            r["implying"] += implying
            r["not_implying"] += (int(rec["weaker"])
                                  + int(rec["incomparable"]))
            r["timeout"] += int(rec["timeout"])
    extra = {k[1:] for k in recovery if k[0] == name} - pairs
    if extra:
        raise SystemExit(f"gr1_seeded.py: recovery rows for {name} with no "
                         f"outcome: {sorted(extra)}")
    return seeds, [rows[g, t] for g in GROUPS for t in TOOL_MACROS]


def macro(name: str, value: int) -> str:
    return "\\newcommand{\\%s}{%d}" % (name, value)


def common_macros(prefix: str, seeds: dict, rows: list) -> list:
    return [macro(prefix + "Mutants", len(seeds)),
            macro(prefix + "Bases", len({s["base"] for s in seeds.values()})),
            macro(prefix + "Clusters",
                  len({s["cluster"] for s in seeds.values()})),
            macro(prefix + "Repairs", sum(r["repairs"] for r in rows))]


def tool_macros(prefix: str, rows: list, cells: dict) -> list:
    """One Repair and one Recovered macro per tool and cell, a cell being
    the groups it adds up."""
    by = {(r["group"], r["tool"]): r for r in rows}
    return [macro(prefix + short + cell + what,
                  sum(by[g, tool][col] for g in groups))
            for tool, short in TOOL_MACROS.items()
            for cell, groups in cells.items()
            for what, col in (("Repair", "repair"),
                              ("Recovered", "recovered"))]


def guarantee_macros(seeds: dict, rows: list) -> list:
    """numbers-gr1-seeded.tex: Asm is weak and side together."""
    p = "GroneSeeded"
    groups = [mutant_group(s) for s in seeds.values()]
    return (common_macros(p, seeds, rows)
            + [macro(p + "AsmMutants", sum(g != "gar" for g in groups)),
               macro(p + "GarMutants", groups.count("gar")),
               macro(p + "AsmWeakMutants", groups.count("weak")),
               macro(p + "AsmSideMutants", groups.count("side"))]
            + tool_macros(p, rows, {"Asm": ("weak", "side"),
                                    "AsmWeak": ("weak",),
                                    "AsmSide": ("side",),
                                    "Gar": ("gar",)}))


def assumption_macros(seeds: dict, rows: list) -> list:
    """numbers-gr1-asm-seeded.tex: every mutant is weak or side."""
    p = "GroneAsmSeeded"
    gar = sorted(sid for sid, s in seeds.items() if mutant_group(s) == "gar")
    if gar:
        raise SystemExit(f"gr1_seeded.py: the assumption stratum has a "
                         f"guarantee fault in {gar}")
    groups = [mutant_group(s) for s in seeds.values()]
    return (common_macros(p, seeds, rows)
            + [macro(p + "WeakMutants", groups.count("weak")),
               macro(p + "SideMutants", groups.count("side"))]
            + tool_macros(p, rows, {"": ("weak", "side"),
                                    "Weak": ("weak",),
                                    "Side": ("side",)}))


WRITERS = {"guarantee": guarantee_macros, "assumption": assumption_macros}


def tables(argv) -> int:
    ap = argparse.ArgumentParser(
        prog="gr1_seeded.py tables",
        description="Count tab:gr1-seeded's tool columns.")
    ap.add_argument("--recovery", required=True,
                    help="the recovery step's OUT/recovery.tsv")
    ap.add_argument("--stratum", nargs=3, action="append", required=True,
                    metavar=("NAME", "RUN", "SUBJECTS"))
    ap.add_argument("--out", required=True)
    args = ap.parse_args(argv)
    names = [s[0] for s in args.stratum]
    if sorted(names) != sorted(FAMILIES):
        ap.error(f"the strata must be {sorted(FAMILIES)}, once each, not "
                 f"{names}")
    recovery = {}
    for r in read_rows(Path(args.recovery)):
        key = (r["stratum"], r["tool"], r["id"])
        if key in recovery:
            raise SystemExit(f"gr1_seeded.py: {key} twice in "
                             f"{args.recovery}")
        recovery[key] = r
    unknown = sorted({k[0] for k in recovery} - set(names))
    if unknown:
        raise SystemExit(f"gr1_seeded.py: {args.recovery} has strata "
                         f"{unknown} that are not given")
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    every = []
    for name, run, subjects in args.stratum:
        seeds, rows = stratum_counts(name, Path(run), Path(subjects),
                                     recovery)
        every += rows
        lines = (["% Generated by scripts/gr1_seeded.py tables. Do not edit."]
                 + WRITERS[name](seeds, rows))
        (out / FAMILIES[name]).write_text("\n".join(lines) + "\n")
        print(f"wrote {out / FAMILIES[name]}")
    with open(out / "gr1-seeded-tools.csv", "w", newline="") as handle:
        w = csv.DictWriter(handle, fieldnames=TABLE_COLUMNS,
                           lineterminator="\n")
        w.writeheader()
        w.writerows(every)
    print(f"wrote {out / 'gr1-seeded-tools.csv'}")
    return 0


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] == ["tables"]:
        return tables(argv[1:])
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
