#!/usr/bin/env python3
"""RQ1 and reach: AuRUS's runs reduced, and the descriptive tables and figure
data of the journal campaign.

usage: journal_rq1.py aurus-runs --corpus TAG --out DIR [options] RESULTS...
       journal_rq1.py tables --runs RUNS.csv --out DIR [options]

aurus-runs reduces the runs of one aurus phase (scripts/aurus_campaign.py),
each RESULTS being its aurus_results.csv, whose out_dir, relative to the
CSV, holds AuRUS's output for one (subject, seed): spec<i>.tlsf, run.log and,
at AuRUS e1cfadf, solution-times.csv (solution, seconds, generation,
fitness, timestamp), one row written as each solution is found. It writes
DIR/aurus-runs.csv, one row per run, and DIR/aurus-solutions.csv, one row
per solution:

  aurus-runs.csv   corpus, subject, id (the registry id of the input, else
                   the subject), seed, input, outcome, killed, capped
                   (killed, or a wall time at the 7,200 s cap), wall_s (a
                   killed run's clamped to the cap), n_solutions, n_valid
                   and n_undecided (with --screen), first_s and
                   first_valid_s, found_10s, found_100s, found_end (any
                   solution by 10 s, 100 s, the end), recovered and
                   first_ideal_s (with --compare, on a seeded corpus),
                   offset_s, clock, error
  aurus-solutions  corpus, subject, id, seed, repair (i of spec<i>.tlsf),
                   elapsed_s, dated_by (solution-times, or end for a
                   solution the file does not date, put at the run's wall
                   time as an upper bound), valid (1, 0, or empty when
                   unscreened or undecided), implies_target (1, 0, or empty)

The clock. AuRUS dates a solution from a clock it starts after the JVM has
started and parsed the input; PEREDUR's starts before it parses. --clock
launch (the default) adds each run's offset, the solution-times.csv
timestamp less its seconds against run.log's birth time (stat %W), which
the harness creates just before it launches AuRUS. A birth time survives
neither rsync nor a copy, so run this on the host that ran the phase,
before the trees are collected, as a per-run step. Where the file system
records no birth time the script stops; --clock aurus keeps AuRUS's own
clock and says so in the clock column.

Validity (--screen, aurus_screen.py's screen.tsv): a solution is valid when
it is well-separated with no assumption-vacuous guarantee. Recovery
(--compare BIN, on a corpus whose tag ends in seeded): PEREDUR's compare of
the run's solutions against the mutant's target, found as
journal_recovery.py finds it (seed.json beside the input, else bases.tsv),
under --peredur; a solution implies the target when compare says
equivalent or strictly stronger. A compare that fails leaves the run's
recovery empty and the script exits 1.

tables writes the descriptive tables of RQ1 and reach into DIR, from
journal_reduce.py's runs.csv (--runs), aurus-runs.csv and
aurus-solutions.csv (--aurus DIR, repeatable), journal_recovery.py's CSV
(--recovery, for each seeded mutant's seed.json through its input column),
closeness.py's scores (--closeness, AuRUS's rows), journal_reduce.py's
strength.csv (--strength) and score_curves.py --maximality's long CSVs, one
per run named <run_dir>.csv (--maximal-curves DIR... for the climbed output,
--maximal-curves-noclimb DIR... for the climb_free.py rebuilds, each the
directories of every host). RQ1 reads
full with the climb and base without it. A seeded table keeps the stratum
--stratum names (default headline); every rate on it is the mean over
mutants of the share of a mutant's runs.

  rq1.csv               tab:rq1: per corpus (subject, seeded) and tool (full,
                        base, aurus) on TLSF, runs, subjects, found rates,
                        valid share, median repairs and wall time,
                        recovery, and the Hodges-Lehmann shift against AuRUS
                        of strength (AuRUS's share less the arm's, so
                        positive is stronger, when strength.csv has an aurus
                        arm), synsim and semsim (the arm's subject median
                        less AuRUS's)
  reach.csv             tab:reach: per language and tool, entries, found
                        rates, median repairs, synsim, semsim and wall time,
                        and the share of runs with no repair that finished,
                        timed out or failed. The reach runs are the reach
                        corpus and the first 3 seeds of full (and AuRUS) on
                        the subject and Spectra corpora.
  reach-notations.csv   tab:reach-notations: TLSF entries with a FRETish
                        translation (registry translation_of), by the
                        languages full finds a repair in on some run
  rq1-sections.csv      tab:rq1-sections: TLSF seeded mutants by whether
                        every fault is in ASSUME or GUARANTEE (seed.json
                        slots), with full, base and AuRUS's recovery
  gr1-seeded.csv        tab:gr1-seeded's PEREDUR columns: Spectra seeded
                        mutants by group (weak: every fault on an
                        assumption, the mutant strictly stronger than its
                        base; side: every fault on an assumption, the two
                        incomparable; gar: a fault on a guarantee)
  corpora.csv           per language and corpus: subjects, clusters, runs
  anytime-tlsf.csv      fig:anytime's top row (paper/anytime.tex)
  anytime-reach.csv     its reach panel
  walltime-tlsf-specs.csv, walltime-tlsf-full.csv, walltime-tlsf-aurus.csv
                        fig:walltime (paper/walltime.tex), the specs in
                        --spec-order's order (one spec or id a line), else
                        sorted
  numbers-rq1.tex       one \\newcommand per cell of the tables above
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_reduce as red  # noqa: E402
from journal_recovery import TargetError, target_of  # noqa: E402

CAP_S = red.CAP_S
BUDGETS = red.BUDGETS
# The anytime cuts of the 2026-10 rerun's tables.CUTS: AuRUS's first
# solution on a small subject lands near 0.35 s and PEREDUR's near 0.6 s.
CUTS = (0.3, 0.5, 0.7, 1, 1.5, 2, 3, 5, 7, 10, 20, 50, 100, 200, 500, 1000,
        2000, 5000, 7200)
REACH_SEEDS = 3
TIMES_NAME = "solution-times.csv"
SOLUTION = re.compile(r"^spec(\d+)\.tlsf$")
IMPLYING = {"equivalent", "strictly stronger"}
RELATION_LINE = re.compile(
    r"^(\S+)\s+:\s+(equivalent|strictly stronger|strictly weaker|"
    r"incomparable|timeout)")
# The reading RQ1 takes of each arm: (found, size, wall, recovery) columns.
READING = {
    "full": ("first_repair_s", "n_out", "wall_s", "first_s"),
    "base": ("first_repair_s", "n_out_noclimb", "wall_noclimb_s",
             "first_search_s"),
}
EXCLUDED = {"unknown"}
ERRORS = {"tooling-error", "crash"}
LANG_ORDER = ("tlsf", "fretish", "psp", "spectra")


def num(text):
    return None if text in ("", None) else float(text)


def fmt(v):
    if v is None:
        return ""
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, float):
        return round(v, 6)
    return v


def write(path, fields, rows):
    with open(path, "w", newline="") as handle:
        w = csv.DictWriter(handle, fieldnames=fields, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow({k: fmt(r.get(k)) for k in fields})


def read(path):
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def median(values):
    values = [v for v in values if v is not None]
    return statistics.median(values) if values else None


def share(flags):
    flags = [f for f in flags if f is not None]
    return sum(flags) / len(flags) if flags else None


def examples_relative(text):
    """A path from its examples/ component, as the registry names it."""
    parts = Path(text).parts
    if "examples" not in parts:
        return None
    rel = Path(*parts[parts.index("examples"):])
    if rel.name == "aurus.tlsf":  # aurus_rewrite.py's twin of spec.tlsf
        rel = rel.with_name("spec.tlsf")
    return rel.as_posix()


# aurus-runs ------------------------------------------------------------------

def instant_s(stamp):
    """Seconds since the epoch of a java.time.Instant string."""
    head, _, frac = stamp.strip().rstrip("Z").partition(".")
    whole = datetime.fromisoformat(head).replace(tzinfo=timezone.utc)
    return whole.timestamp() + (float("0." + frac) if frac else 0.0)


def solution_times(out_dir):
    """{i: (seconds, clock zero)} from solution-times.csv, the last row of a
    killed run's file being allowed to be short."""
    path = out_dir / TIMES_NAME
    times = {}
    if not path.exists():
        return times
    with open(path, newline="", errors="replace") as handle:
        for row in csv.DictReader(handle):
            m = SOLUTION.match((row.get("solution") or "").strip())
            if not m:
                continue
            try:
                seconds = float(row["seconds"])
                zero = instant_s(row["timestamp"]) - seconds \
                    if row.get("timestamp") else None
            except (KeyError, TypeError, ValueError):
                continue
            times[int(m.group(1))] = (seconds, zero)
    return times


def birth_s(path):
    """A file's birth time in seconds since the epoch, or None."""
    try:
        out = subprocess.run(["stat", "-c", "%W", str(path)], check=True,
                             capture_output=True, text=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None
    if out in ("", "0", "-"):
        return None
    # %W is whole seconds; %w carries the fraction.
    human = subprocess.run(["stat", "-c", "%w", str(path)],
                           capture_output=True, text=True).stdout.strip()
    m = re.search(r"\.(\d+)", human)
    return int(out) + (float("0." + m.group(1)) if m else 0.0)


def read_screen(paths):
    """{(subject, seed, repair): (valid or None)} from screen.tsv files."""
    out = {}
    for path in paths or []:
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle, delimiter="\t"):
                if r["tool"] != "aurus":
                    continue
                if r["status"] != "screened":
                    valid = 0
                elif "undecided" in (r["wellsep"], r["vacuous"]):
                    valid = None
                else:
                    valid = int(r["wellsep"] == "yes" and r["vacuous"] == "no")
                out[r["id"], int(r["seed"]), int(r["repair"])] = valid
    return out


def compare_target(compare, out_dir, target, timeout):
    """{file: implies} of the run's solutions against the target, or None."""
    with tempfile.TemporaryDirectory() as tmp:
        ideals = Path(tmp)
        shutil.copyfile(target, ideals / target.name)
        try:
            proc = subprocess.run(
                [str(compare), "--repairs", str(out_dir), "--ideals",
                 str(ideals)], capture_output=True, text=True,
                timeout=timeout, check=True)
        except (OSError, subprocess.SubprocessError):
            return None
    out = {}
    for line in proc.stdout.splitlines():
        m = RELATION_LINE.match(line.strip())
        if m:
            out[m.group(1)] = m.group(2) in IMPLYING
    return out


def reduce_aurus_run(r, listing, args, registry, screen, birth=birth_s):
    """(run row, solution rows, error or None) for one aurus_results row."""
    subject, seed = r["subject"], int(r["seed"])
    out_dir = listing.resolve().parent / r["out_dir"]
    rel = examples_relative(r["input"])
    reg = registry.by_path.get(rel) if rel else None
    ident = reg["id"] if reg else subject
    killed = r["killed"] == "1"
    wall = num(r["wall_time_s"])
    capped = killed or (wall is not None and wall >= CAP_S)
    if killed and wall is not None:
        wall = min(wall, float(CAP_S))
    run = {"corpus": args.corpus, "subject": subject, "id": ident,
           "seed": seed, "input": rel or r["input"], "outcome": r["outcome"],
           "killed": int(killed), "capped": int(capped), "wall_s": wall,
           "clock": args.clock, "error": ""}
    if not out_dir.is_dir():
        run["error"] = f"no run directory {out_dir}"
        return run, [], run["error"]
    files = sorted((int(m.group(1)), p.name) for p in out_dir.iterdir()
                   if (m := SOLUTION.match(p.name)))
    times = solution_times(out_dir)
    offset = 0.0
    if args.clock == "launch" and times:
        zeros = [z for _, z in times.values() if z is not None]
        launch = birth(out_dir / "run.log")
        if not zeros or launch is None:
            run["error"] = ("no birth time for run.log or no timestamp in "
                            f"{TIMES_NAME}; use --clock aurus")
            return run, [], run["error"]
        offset = min(zeros) - launch
    run["offset_s"] = offset if args.clock == "launch" else None

    implies, error = {}, None
    if args.compare and args.corpus.endswith("seeded") and files:
        try:
            target = args.peredur / target_of(args.peredur, reg, rel)
        except TargetError as exc:
            target, error = None, f"{subject} seed {seed}: {exc}"
        if target is not None:
            got = compare_target(args.compare, out_dir, target,
                                 args.compare_timeout)
            if got is None:
                error = f"{subject} seed {seed}: compare failed"
            else:
                implies = got
    sols = []
    for i, name in files:
        if i in times:
            elapsed, dated = times[i][0] + offset, "solution-times"
            if wall is not None:
                elapsed = min(elapsed, wall)
        else:
            elapsed, dated = wall, "end"
        sols.append({"corpus": args.corpus, "subject": subject, "id": ident,
                     "seed": seed, "repair": i, "elapsed_s": elapsed,
                     "dated_by": dated,
                     "valid": screen.get((subject, seed, i)) if screen
                     else None,
                     "implies_target": (int(implies[name]) if name in implies
                                        else None)})
    firsts = [s["elapsed_s"] for s in sols if s["elapsed_s"] is not None]
    first = min(firsts, default=None)
    valid = [s["elapsed_s"] for s in sols if s["valid"] == 1]
    ideal = [s["elapsed_s"] for s in sols if s["implies_target"] == 1]
    run.update({
        "n_solutions": len(sols),
        "n_valid": sum(s["valid"] == 1 for s in sols) if screen else None,
        "n_undecided": (sum(s["valid"] is None for s in sols) if screen
                        else None),
        "first_s": first, "first_valid_s": min(valid, default=None),
        "found_10s": int(first is not None and first <= 10),
        "found_100s": int(first is not None and first <= 100),
        "found_end": int(bool(sols)),
        "recovered": (int(bool(ideal)) if implies or
                      (args.compare and args.corpus.endswith("seeded")
                       and not files) else None),
        "first_ideal_s": min(ideal, default=None)})
    if error:
        run["error"] = error
        run["recovered"] = None
    return run, sols, error


AURUS_RUN_FIELDS = [
    "corpus", "subject", "id", "seed", "input", "outcome", "killed", "capped",
    "wall_s", "n_solutions", "n_valid", "n_undecided", "first_s",
    "first_valid_s", "found_10s", "found_100s", "found_end", "recovered",
    "first_ideal_s", "offset_s", "clock", "error"]
AURUS_SOLUTION_FIELDS = ["corpus", "subject", "id", "seed", "repair",
                         "elapsed_s", "dated_by", "valid", "implies_target"]


def aurus_runs(args):
    registry = red.Registry(args.registry or args.peredur / "examples" /
                            "registry")
    screen = read_screen(args.screen)
    runs, sols, errors = [], [], []
    for listing in args.results:
        for r in read(listing):
            run, s, error = reduce_aurus_run(r, listing, args, registry,
                                             screen)
            runs.append(run)
            sols += s
            if error:
                errors.append(error)
    if any(e.startswith("no birth time") for e in errors):
        for e in errors:
            print(f"aurus-runs: {e}", file=sys.stderr)
        return 2
    args.out.mkdir(parents=True, exist_ok=True)
    runs.sort(key=lambda r: (r["subject"], r["seed"]))
    sols.sort(key=lambda s: (s["subject"], s["seed"], s["repair"]))
    write(args.out / "aurus-runs.csv", AURUS_RUN_FIELDS, runs)
    write(args.out / "aurus-solutions.csv", AURUS_SOLUTION_FIELDS, sols)
    print(f"{args.out}: {len(runs)} runs, {len(sols)} solutions")
    for e in errors:
        print(f"aurus-runs: {e}", file=sys.stderr)
    return 1 if errors else 0


# tables: inputs -------------------------------------------------------------

class Seeds:
    """seed.json of each seeded mutant, by its input path."""

    def __init__(self, peredur):
        self.peredur = peredur
        self.cache = {}

    def meta(self, input_path):
        if not input_path or self.peredur is None:
            return None
        if input_path not in self.cache:
            path = self.peredur / Path(input_path).parent / "seed.json"
            self.cache[input_path] = (json.loads(path.read_text())
                                      if path.exists() else None)
        return self.cache[input_path]


def slot_sections(meta):
    return [re.sub(r"\[.*", "", s.strip())
            for s in meta.get("slots", "").split(";;") if s.strip()]


def tlsf_group(meta):
    """ag when every fault is in ASSUME or GUARANTEE, else other."""
    return ("ag" if set(slot_sections(meta)) <= {"ASSUME", "GUARANTEE"}
            else "other")


def spectra_group(meta):
    """weak, side or gar (EVALUATION.md, GR(1) seeded recovery)."""
    if any(s != "asm" for s in slot_sections(meta)):
        return "gar"
    return ("weak" if meta.get("relation") == "strictly stronger than"
            else "side")


def maximal_at(curves_dirs, run_dir, cut):
    """The maximal set's size at cut from score_curves.py's long CSV, read
    from the first of the directories that holds the run's."""
    path = next((d / f"{run_dir}.csv" for d in curves_dirs or []
                 if (d / f"{run_dir}.csv").exists()), None)
    if path is None:
        return None
    points = sorted((float(r["elapsed_s"]), int(r["value"]))
                    for r in read(path)
                    if r["metric"] == "maximal_solutions" and r["value"]
                    and r["elapsed_s"])
    value = 0
    for moment, v in points:
        if moment > cut:
            break
        value = v
    return value


def hl(diffs):
    """The Hodges-Lehmann shift: the median of the Walsh averages of the
    non-zero differences, as paired_stats.hodges_lehmann estimates it."""
    if not diffs:
        return None
    nonzero = [d for d in diffs if d != 0]
    n = len(nonzero)
    if not n:
        return 0.0
    return statistics.median((nonzero[i] + nonzero[j]) / 2
                             for i in range(n) for j in range(i, n))


class Data:
    def __init__(self, args):
        self.args = args
        self.runs = [r for r in read(args.runs)
                     if r["status"] not in EXCLUDED]
        self.registry = red.Registry(
            args.registry or (args.peredur / "examples" / "registry"
                              if args.peredur else None))
        self.seeds = Seeds(args.peredur)
        self.aurus, self.solutions = [], []
        for d in args.aurus:
            self.aurus += read(d / "aurus-runs.csv")
            self.solutions += read(d / "aurus-solutions.csv")
        self.sol_by_run = defaultdict(list)
        for s in self.solutions:
            self.sol_by_run[s["corpus"], s["subject"], s["seed"]].append(s)
        # Recovery and seed.json per PEREDUR run.
        self.recovery = {}
        for path in args.recovery:
            for r in read(path):
                arm = red.CURVE_ARMS.get(r["arm"], r["arm"])
                self.recovery[r["corpus"], arm, r["spec"], r["seed"]] = r
        self.aurus_scores = defaultdict(lambda: defaultdict(list))
        for path in args.closeness:
            for r in read(path):
                if r["tool"] != "aurus" or r["error"]:
                    continue
                m = re.search(r"(?:^|/)([^/]+)/(?:seed|repeat)-\d+/?$",
                              r["run"])
                if m:
                    self.aurus_scores[m.group(1)]["syn"].append(
                        float(r["f_synsim"]))
                    self.aurus_scores[m.group(1)]["sem"].append(
                        float(r["f_semsim"]))
        self.strength = read(args.strength) if args.strength else []

    def key(self, r):
        return r["id"] or r["spec"]

    def meta_of_run(self, r):
        rec = self.recovery.get((r["corpus"], r["arm"], r["spec"], r["seed"]))
        return self.seeds.meta(rec["input"]) if rec and rec.get("input") \
            else None

    def keep(self, meta):
        stratum = self.args.stratum
        return meta is not None and (stratum == "all" or
                                     meta.get("stratum") == stratum)


# tables: rows ---------------------------------------------------------------

def peredur_row(data, rs, arm, seeded):
    found_col, size_col, wall_col, rec_col = READING[arm]
    firsts = [num(r[found_col]) for r in rs]
    out = {"runs": len(rs), "subjects": len({data.key(r) for r in rs})}
    for t in BUDGETS:
        out[f"found_{t}s"] = share([int(f is not None and f <= t)
                                    for f in firsts])
    out["found_end"] = share([int(r["found_end"] == "1") for r in rs])
    out["valid"] = 1.0 if rs else None
    out["rep_median"] = median(num(r[size_col]) for r in rs
                               if r["found_end"] == "1")
    out["wall_median"] = median(num(r[wall_col]) for r in rs)
    if seeded:
        out["recovery"] = recovery_rate(data, rs, rec_col)
    return out


def recovery_rate(data, rs, col):
    """Mean over mutants of the share of a mutant's runs that recover."""
    by = defaultdict(list)
    for r in rs:
        rec = data.recovery.get((r["corpus"], r["arm"], r["spec"], r["seed"]))
        if rec is None:
            continue
        by[data.key(r)].append(int(rec[col] != ""))
    return statistics.fmean(share(v) for v in by.values()) if by else None


def aurus_row(data, rs, seeded):
    out = {"runs": len(rs), "subjects": len({r["id"] for r in rs})}
    for t in BUDGETS:
        out[f"found_{t}s"] = share([int(r[f"found_{t}s"]) for r in rs])
    out["found_end"] = share([int(r["found_end"]) for r in rs])
    sols = [s for r in rs
            for s in data.sol_by_run[r["corpus"], r["subject"], r["seed"]]]
    screened = [int(s["valid"]) for s in sols if s["valid"] != ""]
    out["valid"] = share(screened)
    out["rep_median"] = median(num(r["n_solutions"]) for r in rs
                               if r["found_end"] == "1")
    out["wall_median"] = median(num(r["wall_s"]) for r in rs)
    if seeded:
        by = defaultdict(list)
        for r in rs:
            if r["recovered"] != "":
                by[r["id"]].append(int(r["recovered"]))
        out["recovery"] = (statistics.fmean(share(v) for v in by.values())
                           if by else None)
    return out


def subject_medians(data, rs, arm, column):
    """{subject: median over its runs' per-run closeness medians}."""
    by = defaultdict(list)
    col = column if arm == "full" else column + "_noclimb"
    for r in rs:
        v = num(r[col])
        if v is not None:
            by[data.key(r)].append(v)
    return {k: statistics.median(v) for k, v in by.items()}


def aurus_subjects(data, corpus):
    """{registry id: AuRUS subject name} for one corpus."""
    return {r["id"]: r["subject"] for r in data.aurus if r["corpus"] == corpus}


def shifts(data, rs, arm, corpus):
    """Hodges-Lehmann shifts against AuRUS: strength, synsim, semsim."""
    names = aurus_subjects(data, corpus)
    out = {}
    for column, key in (("syn_median", "syn"), ("sem_median", "sem")):
        mine = subject_medians(data, rs, arm, column)
        diffs = [v - statistics.median(data.aurus_scores[names[k]][key])
                 for k, v in mine.items()
                 if k in names and data.aurus_scores[names[k]][key]]
        out[f"{key}_shift"] = hl(diffs)
        out[f"{key}_n"] = len(diffs)
    reading = "climb" if arm == "full" else "noclimb"
    by = defaultdict(dict)
    for r in data.strength:
        if r["corpus"] == corpus and r["accepted_share"] != "":
            by[r["spec"]][r["arm"], r["reading"]] = float(r["accepted_share"])
    diffs = []
    for spec, got in by.items():
        theirs = got.get(("aurus", "climb"), got.get(("aurus", "noclimb")))
        if theirs is not None and (arm, reading) in got:
            diffs.append(theirs - got[arm, reading])
    out["str_shift"] = hl(diffs)
    out["str_n"] = len(diffs)
    return out


RQ1_FIELDS = ["corpus", "tool", "runs", "subjects", "found_10s",
              "found_100s", "found_end", "valid", "rep_median", "wall_median",
              "recovery", "str_shift", "str_n", "syn_shift", "syn_n",
              "sem_shift", "sem_n"]


def seeded_runs(data, rs):
    """The runs of the seeded mutants of the chosen stratum."""
    return [r for r in rs if data.keep(data.meta_of_run(r))]


def seeded_aurus(data, rs):
    return [r for r in rs if data.keep(data.seeds.meta(r["input"]))]


def rq1(data):
    rows = []
    for corpus in ("subject", "seeded"):
        seeded = corpus == "seeded"
        for arm in ("full", "base"):
            rs = [r for r in data.runs if r["language"] == "tlsf"
                  and r["corpus"] == corpus and r["arm"] == arm]
            if seeded:
                rs = seeded_runs(data, rs)
            if not rs:
                continue
            rows.append({"corpus": corpus, "tool": arm,
                         **peredur_row(data, rs, arm, seeded),
                         **shifts(data, rs, arm, corpus)})
        rs = [r for r in data.aurus if r["corpus"] == corpus]
        if seeded:
            rs = seeded_aurus(data, rs)
        if rs:
            rows.append({"corpus": corpus, "tool": "aurus",
                         **aurus_row(data, rs, seeded)})
    return rows


def reach_runs(data):
    """full's reach runs by language, and AuRUS's."""
    mine = defaultdict(list)
    for r in data.runs:
        if r["arm"] == "full" and (
                r["corpus"] == "reach" or
                (r["corpus"] in ("subject", "spectra")
                 and int(r["seed"]) < REACH_SEEDS)):
            mine[r["language"]].append(r)
    theirs = [r for r in data.aurus if r["corpus"] == "reach" or
              (r["corpus"] == "subject" and int(r["seed"]) < REACH_SEEDS)]
    return mine, theirs


REACH_FIELDS = ["language", "tool", "entries", "runs", "found_10s",
                "found_100s", "found_end", "rep_median", "syn_median",
                "sem_median", "wall_median", "none_finished", "none_timeout",
                "none_error"]


def reach(data):
    mine, theirs = reach_runs(data)
    rows = []
    for lang in sorted(mine, key=lambda x: (LANG_ORDER + (x,)).index(x)):
        rs = mine[lang]
        row = {"language": lang, "tool": "full",
               "entries": len({data.key(r) for r in rs}),
               **{k: v for k, v in peredur_row(data, rs, "full", False).items()
                  if k != "subjects"},
               "syn_median": median(num(r["syn_median"]) for r in rs),
               "sem_median": median(num(r["sem_median"]) for r in rs)}
        none = [r for r in rs if r["found_end"] != "1"]
        n = len(rs)
        row["none_finished"] = sum(r["status"] == "done" for r in none) / n
        row["none_timeout"] = sum(r["status"] == "cap" for r in none) / n
        row["none_error"] = sum(r["status"] in ERRORS for r in none) / n
        rows.append(row)
        if lang == "tlsf" and theirs:
            row = {"language": "tlsf", "tool": "aurus",
                   "entries": len({r["id"] for r in theirs}),
                   **{k: v for k, v in aurus_row(data, theirs, False).items()
                      if k not in ("subjects", "valid")}}
            subjects = {r["subject"] for r in theirs}
            row["syn_median"] = median(
                v for s in subjects for v in data.aurus_scores[s]["syn"]) \
                if data.aurus_scores else None
            row["sem_median"] = median(
                v for s in subjects for v in data.aurus_scores[s]["sem"]) \
                if data.aurus_scores else None
            none = [r for r in theirs if r["found_end"] != "1"]
            n = len(theirs)
            row["none_finished"] = sum(
                r["outcome"] == "none" and r["capped"] == "0"
                for r in none) / n
            row["none_timeout"] = sum(r["capped"] == "1" for r in none) / n
            row["none_error"] = sum(
                r["outcome"] in ("failed", "no-output") and r["capped"] == "0"
                for r in none) / n
            rows.append(row)
    return rows


def notations(data):
    """TLSF entries with a FRETish translation, by where full finds one."""
    mine, _ = reach_runs(data)
    found = defaultdict(dict)
    for lang in ("tlsf", "fretish"):
        for r in mine.get(lang, []):
            got = found[lang].get(data.key(r), 0)
            found[lang][data.key(r)] = max(got, int(r["found_end"] == "1"))
    tlsf_id = {row["path"]: row["id"] for row in data.registry.rows
               if row["language"] == "tlsf"}
    pairs = {}
    for row in data.registry.rows:
        if row["language"] == "fretish" and row["translation_of"]:
            t = tlsf_id.get(row["translation_of"])
            if t in found["tlsf"] and row["id"] in found["fretish"]:
                pairs[t] = (found["tlsf"][t], found["fretish"][row["id"]])
    counts = {"both": 0, "tlsf": 0, "fretish": 0, "neither": 0}
    for t, f in pairs.values():
        counts["both" if t and f else "tlsf" if t else
               "fretish" if f else "neither"] += 1
    return [{"found_in": k, "entries": v} for k, v in counts.items()]


def by_group(data, language, corpus, group_of, tools):
    """Mutants and recovery rates per fault group."""
    groups = defaultdict(lambda: defaultdict(list))
    for arm in ("full", "base"):
        for r in data.runs:
            if (r["language"], r["corpus"], r["arm"]) != (language, corpus,
                                                         arm):
                continue
            meta = data.meta_of_run(r)
            if not data.keep(meta):
                continue
            groups[group_of(meta)][arm].append(r)
    for r in data.aurus:
        if "aurus" in tools and r["corpus"] == corpus:
            meta = data.seeds.meta(r["input"])
            if data.keep(meta):
                groups[group_of(meta)]["aurus"].append(r)
    rows = []
    for group, by in sorted(groups.items()):
        row = {"group": group,
               "mutants": len({data.key(r) for rs in
                               (by["full"], by["base"]) for r in rs}
                              | {r["id"] for r in by["aurus"]})}
        for arm in ("full", "base"):
            row[arm] = recovery_rate(data, by[arm], READING[arm][3]) \
                if by[arm] else None
        if "aurus" in tools:
            row["aurus"] = aurus_row(data, by["aurus"], True)["recovery"] \
                if by["aurus"] else None
        rows.append(row)
    return rows


def with_all(rows, data, language, corpus, tools):
    """Adds the All row: every group together."""
    total = by_group(data, language, corpus, lambda m: "all", tools)
    return rows + total


def corpora(data):
    by = defaultdict(lambda: {"subjects": set(), "clusters": set(), "runs": 0})
    for r in data.runs:
        k = (r["language"], r["corpus"])
        by[k]["subjects"].add(data.key(r))
        if r["cluster"]:
            by[k]["clusters"].add(r["cluster"])
        by[k]["runs"] += 1
    for r in data.aurus:
        k = ("tlsf-aurus", r["corpus"])
        by[k]["subjects"].add(r["id"])
        by[k]["runs"] += 1
    return [{"language": lang, "corpus": c, "subjects": len(v["subjects"]),
             "clusters": len(v["clusters"]), "runs": v["runs"]}
            for (lang, c), v in sorted(by.items())]


# tables: figures ------------------------------------------------------------

def anytime(data):
    tlsf = {arm: [r for r in data.runs if r["language"] == "tlsf" and
                  r["corpus"] == "subject" and r["arm"] == arm]
            for arm in ("full", "base")}
    seeded = {arm: seeded_runs(data, [r for r in data.runs
                                      if r["language"] == "tlsf" and
                                      r["corpus"] == "seeded" and
                                      r["arm"] == arm])
              for arm in ("full", "base")}
    a_sub = [r for r in data.aurus if r["corpus"] == "subject"]
    a_seed = seeded_aurus(data, [r for r in data.aurus
                                 if r["corpus"] == "seeded"])
    curves = {"full": data.args.maximal_curves,
              "base": data.args.maximal_curves_noclimb}
    rows = []
    for cut in CUTS:
        row = {"cut": cut}
        for arm, rs in tlsf.items():
            col = READING[arm][0]
            row[f"{arm}_found"] = share([int(num(r[col]) is not None and
                                             num(r[col]) <= cut) for r in rs])
            row[f"{arm}_size"] = median(maximal_at(curves[arm], r["run_dir"],
                                                   cut) for r in rs)
            by = defaultdict(list)
            for r in seeded[arm]:
                rec = data.recovery.get((r["corpus"], r["arm"], r["spec"],
                                         r["seed"]))
                if rec is not None:
                    v = num(rec[READING[arm][3]])
                    by[data.key(r)].append(int(v is not None and v <= cut))
            row[f"{arm}_recovery"] = (statistics.fmean(share(v) for v in
                                                       by.values())
                                      if by else None)
        row["aurus_found"] = share([int(num(r["first_s"]) is not None and
                                        num(r["first_s"]) <= cut)
                                    for r in a_sub])
        row["aurus_size"] = median(
            sum(num(s["elapsed_s"]) is not None and num(s["elapsed_s"]) <= cut
                for s in data.sol_by_run[r["corpus"], r["subject"],
                                         r["seed"]])
            for r in a_sub)
        by = defaultdict(list)
        for r in a_seed:
            if r["recovered"] != "":
                v = num(r["first_ideal_s"])
                by[r["id"]].append(int(v is not None and v <= cut))
        row["aurus_recovery"] = (statistics.fmean(share(v) for v in
                                                  by.values())
                                 if by else None)
        rows.append(row)
    mine, theirs = reach_runs(data)
    reach_rows = []
    for cut in CUTS:
        row = {"cut": cut}
        for lang in ("tlsf", "fretish", "spectra"):
            rs = mine.get(lang, [])
            row[f"{lang}_found"] = share([
                int(num(r["first_repair_s"]) is not None and
                    num(r["first_repair_s"]) <= cut) for r in rs])
        row["aurus_found"] = share([int(num(r["first_s"]) is not None and
                                        num(r["first_s"]) <= cut)
                                    for r in theirs])
        reach_rows.append(row)
    return rows, reach_rows


ANYTIME_FIELDS = ["cut"] + [f"{a}_{m}" for a in ("full", "base", "aurus")
                            for m in ("found", "size", "recovery")]
REACH_ANYTIME_FIELDS = ["cut", "tlsf_found", "fretish_found",
                        "spectra_found", "aurus_found"]


def walltime(data):
    full = [r for r in data.runs if r["language"] == "tlsf" and
            r["corpus"] == "subject" and r["arm"] == "full"]
    theirs = [r for r in data.aurus if r["corpus"] == "subject"]
    names = {data.key(r): r["spec"] for r in full}
    names.update({r["id"]: r["subject"] for r in theirs
                  if r["id"] not in names})
    order = sorted(names)
    if data.args.spec_order:
        listed = [ln.strip() for ln in
                  data.args.spec_order.read_text().splitlines()
                  if ln.strip() and not ln.startswith("#")]
        by_spec = {v: k for k, v in names.items()}
        order = [by_spec.get(x, x) for x in listed
                 if x in names or x in by_spec]
    index = {k: i for i, k in enumerate(order)}
    mine = [{"index": index[data.key(r)], "wall": num(r["wall_s"]),
             "capped": int(r["status"] == "cap")}
            for r in full if data.key(r) in index]
    other = [{"index": index[r["id"]], "wall": num(r["wall_s"]),
              "capped": int(r["capped"])}
             for r in theirs if r["id"] in index]
    specs = [{"index": i, "family": names[k],
              "full_capped": sum(m["capped"] for m in mine
                                 if m["index"] == i),
              "aurus_capped": sum(m["capped"] for m in other
                                  if m["index"] == i)}
             for i, k in enumerate(order)]
    return specs, mine, other


# tables: macros -------------------------------------------------------------

DIGITS = {"10": "Ten", "100": "Hundred", "1": "One", "0": "Zero"}


def name_part(text):
    """CamelCase of text, with digits as words: a macro name has none."""
    text = re.sub(r"\d+", lambda m: "_" + DIGITS.get(m.group(), "N") + "_",
                  str(text))
    return "".join(w[:1].upper() + w[1:] for w in re.split(r"[^A-Za-z]+",
                                                            text) if w)


def macro_value(v, kind):
    if v is None:
        return None
    if kind == "pct":
        return f"{100 * v:.0f}"
    if kind == "count":
        return f"{v:.0f}" if isinstance(v, float) else str(v)
    if kind == "s":
        return f"{v:.1f}" if v < 100 else f"{v:.0f}"
    return f"{v:+.3f}"


KINDS = {"found_10s": "pct", "found_100s": "pct", "found_end": "pct",
         "valid": "pct", "recovery": "pct", "rep_median": "count",
         "wall_median": "s", "runs": "count", "subjects": "count",
         "entries": "count", "mutants": "count", "full": "pct",
         "base": "pct", "aurus": "pct", "syn_median": "shift",
         "sem_median": "shift", "none_finished": "pct",
         "none_timeout": "pct", "none_error": "pct", "str_shift": "shift",
         "syn_shift": "shift", "sem_shift": "shift", "clusters": "count"}


def macros(tables):
    lines = ["% Generated by PEREDUR's scripts/journal_rq1.py. Do not edit."]
    for prefix, rows, keys in tables:
        for r in rows:
            stem = prefix + "".join(name_part(r[k]) for k in keys)
            for col, kind in KINDS.items():
                if col in r and col not in keys:
                    text = macro_value(r[col], kind)
                    if text is not None:
                        lines.append(f"\\newcommand{{\\{stem}"
                                     f"{name_part(col)}}}{{{text}}}")
    return "\n".join(lines) + "\n"


def tables(args):
    data = Data(args)
    args.out.mkdir(parents=True, exist_ok=True)
    rq1_rows = rq1(data)
    write(args.out / "rq1.csv", RQ1_FIELDS, rq1_rows)
    reach_rows = reach(data)
    write(args.out / "reach.csv", REACH_FIELDS, reach_rows)
    nota = notations(data)
    write(args.out / "reach-notations.csv", ["found_in", "entries"], nota)
    sections = with_all(by_group(data, "tlsf", "seeded", tlsf_group,
                                 ("aurus",)), data, "tlsf", "seeded",
                        ("aurus",))
    write(args.out / "rq1-sections.csv",
          ["group", "mutants", "full", "base", "aurus"], sections)
    gr1 = by_group(data, "spectra", "spectra-seeded", spectra_group, ())
    write(args.out / "gr1-seeded.csv", ["group", "mutants", "full", "base"],
          gr1)
    corp = corpora(data)
    write(args.out / "corpora.csv",
          ["language", "corpus", "subjects", "clusters", "runs"], corp)
    top, bottom = anytime(data)
    write(args.out / "anytime-tlsf.csv", ANYTIME_FIELDS, top)
    write(args.out / "anytime-reach.csv", REACH_ANYTIME_FIELDS, bottom)
    specs, mine, other = walltime(data)
    write(args.out / "walltime-tlsf-specs.csv",
          ["index", "family", "full_capped", "aurus_capped"], specs)
    write(args.out / "walltime-tlsf-full.csv", ["index", "wall", "capped"],
          mine)
    write(args.out / "walltime-tlsf-aurus.csv", ["index", "wall", "capped"],
          other)
    (args.out / "numbers-rq1.tex").write_text(macros([
        ("JnlRqOne", rq1_rows, ("corpus", "tool")),
        ("JnlReach", reach_rows, ("language", "tool")),
        ("JnlNotations", nota, ("found_in",)),
        ("JnlSections", sections, ("group",)),
        ("JnlGrOneSeeded", gr1, ("group",)),
        ("JnlCorpus", corp, ("language", "corpus"))]))
    missing = [label for label, have in (
        ("AuRUS runs (--aurus)", data.aurus),
        ("recovery (--recovery)", data.recovery),
        ("AuRUS closeness (--closeness)", data.aurus_scores),
        ("strength (--strength)", data.strength),
        ("maximal curves (--maximal-curves)", args.maximal_curves))
        if not have]
    print(f"wrote the RQ1 and reach tables into {args.out}"
          + (f"; missing: {', '.join(missing)}" if missing else ""))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    a = sub.add_parser("aurus-runs")
    a.add_argument("results", nargs="+", type=Path)
    a.add_argument("--corpus", required=True)
    a.add_argument("--out", type=Path, required=True)
    a.add_argument("--peredur", type=Path, default=HERE.parent)
    a.add_argument("--registry", type=Path)
    # One path per --screen, so a results path after it stays positional.
    a.add_argument("--screen", action="append", default=[])
    a.add_argument("--compare", type=Path)
    a.add_argument("--compare-timeout", type=int, default=600)
    a.add_argument("--clock", choices=("launch", "aurus"), default="launch")
    t = sub.add_parser("tables")
    t.add_argument("--runs", type=Path, required=True)
    t.add_argument("--out", type=Path, required=True)
    t.add_argument("--aurus", nargs="*", type=Path, default=[])
    t.add_argument("--recovery", nargs="*", type=Path, default=[])
    t.add_argument("--closeness", nargs="*", type=Path, default=[])
    t.add_argument("--strength", type=Path)
    t.add_argument("--maximal-curves", nargs="*", default=[], type=Path)
    t.add_argument("--maximal-curves-noclimb", nargs="*", default=[],
                   type=Path)
    t.add_argument("--peredur", type=Path, default=HERE.parent)
    t.add_argument("--registry", type=Path)
    t.add_argument("--stratum", default="headline")
    t.add_argument("--spec-order", type=Path)
    args = ap.parse_args(argv)
    if args.command == "aurus-runs":
        args.peredur = args.peredur.resolve()
        return aurus_runs(args)
    return tables(args)


if __name__ == "__main__":
    sys.exit(main())
