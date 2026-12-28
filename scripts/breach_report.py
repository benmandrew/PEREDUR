#!/usr/bin/env python3
"""Score and compare the runs of the breach tie-break campaign.

    breach_report.py score  --out runs.csv [--jobs N] TREE
    breach_report.py report --out DIR RUNS.csv...
    breach_report.py size   --measure recovered RUNS.csv...

The campaign (experiments/2026-12-breach-tiebreak, and its smoke test) runs
each seeded mutant and seed in four arms: the searches `base` and `full`, each
with fitness.status_tiebreak off and at "breach" (the arm's -breach suffix).

`score` writes one row a run directory of TREE. A run *recovers* its target
when one of its accumulated repairs implies it (compare: equivalent or strictly
stronger). A run killed at the cap is scored on what it had accumulated. A run
whose comparison fails has an empty `recovered` and is never read as a failure
to recover; the script then exits 1 after writing every row.

`report` pairs breach against off within each (mutant, seed, search), averages
the differences over a mutant's seeds and searches, and averages those over
mutants. Mutants of one base specification share a cluster, in every language,
so the p-value flips the sign of whole clusters (20,000 draws) and the 95%
interval resamples whole clusters (10,000 draws). A pair missing either run is
left out and counted. It writes effects.csv, and variance.csv, which holds what
sizes a follow-up: the spread of the paired difference between mutants and
between seeds.

`size` ranks the designs of PLAN.md's grid by their predicted standard error
on one measure, and prints each one's predicted run hours a host. Stdlib only.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import random
import re
import statistics
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

RUN_DIR = re.compile(r"^sweep_B_(?P<search>base|full)(?P<breach>-breach)?"
                     r"_nsga2-apportion_wkoff_log_(?P<spec>.+)"
                     r"_seed(?P<seed>\d+)$")
FIELDS = ["language", "cluster", "spec", "seed", "search", "tiebreak",
          "outcome", "wall_s", "generations", "n_accumulated", "n_repairs",
          "found", "first_gen", "first_s", "recovered", "recovery_gen",
          "recovery_s", "tied", "undecided", "fallbacks", "breach_cpu_s",
          "breach_timeouts"]
FLIPS, RESAMPLES = 20_000, 10_000
# The restricted means' bound in generations: a run without the event counts
# at the bound, so it is not dropped.
MAX_GEN = 100


def score_run(run: Path) -> dict:
    """One run directory's row, less its language and cluster."""
    import score_curves as sc  # noqa: PLC0415
    import run_experiments as rx  # noqa: PLC0415
    m = RUN_DIR.match(run.name)
    harness = json.loads((run / "harness.json").read_text())
    try:
        manifest = json.loads((run / "run.json").read_text())
    except (OSError, json.JSONDecodeError):
        manifest = {}
    index = sc.read_index(run)
    relations = sc.compare_relations(
        run / sc.ACCUMULATED_DIR, rx.SPECS[m["spec"]]["ideals_dir"],
        rx.COMPARE_TIMEOUT_S) if index else {}
    hits = None if relations is None else [
        row for row in index
        if relations.get(row[0]) in sc.IMPLYING_RELATIONS]
    tie = manifest.get("status_tiebreak", {})
    calls = manifest.get("tool_calls", {}).get("breach", {})

    def first(rows, column):
        return min(r[column] for r in rows) if rows else ""
    return {
        "spec": m["spec"], "seed": int(m["seed"]), "search": m["search"],
        "tiebreak": "breach" if m["breach"] else "off",
        "outcome": harness.get("outcome", ""),
        "wall_s": harness.get("wall_s", ""),
        "generations": manifest.get("generations_run", ""),
        "n_accumulated": len(index),
        "n_repairs": len(list(run.glob("repair_*.fitness.json"))),
        "found": int(bool(index)),
        "first_gen": first(index, 1), "first_s": first(index, 2),
        "recovered": "" if hits is None else int(bool(hits)),
        "recovery_gen": first(hits, 1), "recovery_s": first(hits, 2),
        "tied": tie.get("tied", ""), "undecided": tie.get("undecided", ""),
        "fallbacks": tie.get("fallbacks", ""),
        "breach_cpu_s": calls.get("cpu_s", ""),
        "breach_timeouts": calls.get("timeouts", "")}


def cmd_score(args) -> int:
    import run_experiments as rx  # noqa: PLC0415
    language = {n: lang for n, lang, _ in rx.REGISTRY_ROLES}
    clusters = rx.seeded_clusters()
    # harness.json is written when a run ends, so its absence marks a run
    # still going or one the runner was stopped in.
    runs = sorted(d for d in args.tree.iterdir()
                  if RUN_DIR.match(d.name) and (d / "harness.json").exists())
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(score_run, runs))
    for row in rows:
        row["language"] = language[row["spec"]]
        row["cluster"] = clusters[row["spec"]]
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with open(args.out, "w", newline="") as handle:
        writer = csv.DictWriter(handle, FIELDS)
        writer.writeheader()
        writer.writerows(rows)
    unknown = [r for r in rows if r["recovered"] == ""]
    print(f"{args.out}: {len(rows)} runs, {len(unknown)} not compared")
    return 1 if unknown or not rows else 0


def number(text):
    return None if text in ("", None) else float(text)


def measures(cap_s: float) -> dict:
    """Each outcome's value for one run; None where it is unknown."""
    def restricted(row, flag, column, bound):
        if row[flag] == "":
            return None
        return min(number(row[column]), bound) if int(row[flag]) else bound
    return {
        "recovered": lambda r: number(r["recovered"]),
        "found": lambda r: number(r["found"]),
        "recovery_gen": lambda r: restricted(r, "recovered", "recovery_gen",
                                             MAX_GEN),
        "first_gen": lambda r: restricted(r, "found", "first_gen", MAX_GEN),
        "recovery_s": lambda r: restricted(r, "recovered", "recovery_s",
                                           cap_s),
        "log_accumulated": lambda r: math.log1p(number(r["n_accumulated"])),
        "log_wall_s": lambda r: math.log(max(number(r["wall_s"]), 0.01)),
    }


def pairs(rows: list[dict], value) -> tuple[dict, int]:
    """{(spec, seed, search): breach minus off}, and the pairs left out."""
    by_key: dict = {}
    for r in rows:
        if r["outcome"] in ("exited", "timeout"):
            by_key.setdefault((r["spec"], r["seed"], r["search"]), {})[
                r["tiebreak"]] = value(r)
        else:
            by_key.setdefault((r["spec"], r["seed"], r["search"]), {})
    out = {k: v["breach"] - v["off"] for k, v in by_key.items()
           if v.get("breach") is not None and v.get("off") is not None}
    return out, len(by_key) - len(out)


def by_mutant(diffs: dict) -> dict:
    groups: dict = {}
    for (spec, _, _), d in diffs.items():
        groups.setdefault(spec, []).append(d)
    return {spec: statistics.fmean(ds) for spec, ds in groups.items()}


def effect(mutants: dict, cluster_of: dict, seed: int = 0) -> dict:
    """The mean over mutants, its cluster sign-flip p and bootstrap 95% CI."""
    sums: dict = {}
    for spec, d in mutants.items():
        total, n = sums.get(cluster_of[spec], (0.0, 0))
        sums[cluster_of[spec]] = (total + d, n + 1)
    cells = [sums[c] for c in sorted(sums)]
    count = len(mutants)
    estimate = sum(t for t, _ in cells) / count
    rng = random.Random(seed)
    totals = [t for t, _ in cells if t != 0]
    observed = abs(sum(totals)) - 1e-12
    extreme = 0
    if totals:
        for _ in range(FLIPS):
            bits = rng.getrandbits(len(totals))
            s = 0.0
            for i, t in enumerate(totals):
                s += t if bits >> i & 1 else -t
            extreme += abs(s) >= observed
    draws = []
    for _ in range(RESAMPLES):
        pick = rng.choices(cells, k=len(cells))
        draws.append(sum(t for t, _ in pick) / sum(n for _, n in pick))
    draws.sort()
    return {"mutants": count, "clusters": len(cells), "estimate": estimate,
            "lo": draws[int(0.025 * RESAMPLES)],
            "hi": draws[int(0.975 * RESAMPLES) - 1],
            "p": (extreme + 1) / (FLIPS + 1) if totals else 1.0}


def variance(diffs: dict) -> dict:
    """The paired difference's spread, with a pair's searches averaged:
    between seeds of one mutant, and between mutants beyond that."""
    cells: dict = {}
    for (spec, seed, _), d in diffs.items():
        cells.setdefault(spec, {}).setdefault(seed, []).append(d)
    by_seed = [[statistics.fmean(v) for v in seeds.values()]
               for seeds in cells.values()]
    repeated = [v for v in by_seed if len(v) > 1]
    if not repeated or len(by_seed) < 2:
        return {}
    within = statistics.fmean(statistics.variance(v) for v in repeated)
    n = statistics.fmean(len(v) for v in by_seed)
    between = max(0.0, statistics.variance(
        [statistics.fmean(v) for v in by_seed]) - within / n)
    return {"seed_variance": within, "mutant_variance": between}


def cmd_report(args) -> int:
    rows = []
    for path in args.runs:
        with open(path, newline="") as handle:
            rows += list(csv.DictReader(handle))
    cluster_of = {r["spec"]: r["cluster"] for r in rows}
    language = {r["spec"]: r["language"] for r in rows}
    args.out.mkdir(parents=True, exist_ok=True)
    effects, spread = [], []
    first_gen = measures(args.cap)["first_gen"]
    late = {(r["spec"], r["seed"], r["search"]) for r in rows
            if first_gen(r) is not None and first_gen(r) > 1}
    subsets = {"all": lambda k: True,
               # Either arm's first repair came after generation 1. The
               # condition treats the arms alike, so it favours neither.
               "late": lambda k: k in late,
               "base": lambda k: k[2] == "base",
               "full": lambda k: k[2] == "full",
               **{lang: (lambda k, lang=lang: language[k[0]] == lang)
                  for lang in sorted(set(language.values()))}}
    for name, value in measures(args.cap).items():
        diffs, left_out = pairs(rows, value)
        for label, keep in subsets.items():
            chosen = {k: d for k, d in diffs.items() if keep(k)}
            if not chosen:
                continue
            level = {t: [value(r) for r in rows if r["tiebreak"] == t
                         and (r["spec"], r["seed"], r["search"]) in chosen]
                     for t in ("off", "breach")}
            effects.append({
                "measure": name, "subset": label,
                "off": statistics.fmean(level["off"]),
                "breach": statistics.fmean(level["breach"]),
                **effect(by_mutant(chosen), cluster_of),
                "pairs": len(chosen), "left_out": left_out,
                "up": sum(d > 0 for d in chosen.values()),
                "down": sum(d < 0 for d in chosen.values())})
        # breach-on-full minus breach-on-base, per (mutant, seed).
        cross = {(s, e, "x"): diffs[s, e, "full"] - diffs[s, e, "base"]
                 for s, e, search in diffs
                 if search == "base" and (s, e, "full") in diffs}
        if cross:
            effects.append({"measure": name, "subset": "interaction",
                            "off": "", "breach": "",
                            **effect(by_mutant(cross), cluster_of),
                            "pairs": len(cross), "left_out": left_out,
                            "up": sum(d > 0 for d in cross.values()),
                            "down": sum(d < 0 for d in cross.values())})
        spread.append({"measure": name, **variance(diffs)})
    for name, table in (("effects.csv", effects), ("variance.csv", spread)):
        with open(args.out / name, "w", newline="") as handle:
            writer = csv.DictWriter(handle, list(max(table, key=len)))
            writer.writeheader()
            writer.writerows(table)
    for e in effects:
        levels = (f"{e['off']:8.3f} {e['breach']:8.3f}"
                  if e["off"] != "" else " " * 17)
        print(f"{e['measure']:16} {e['subset']:12} {levels} "
              f"{e['estimate']:+8.4f} [{e['lo']:+.4f}, {e['hi']:+.4f}] "
              f"p={e['p']:.4f} n={e['mutants']} up={e['up']} "
              f"down={e['down']} left_out={e['left_out']}")
    return 0


def predicted_se(cluster_sizes: list[int], seeds: int, spread: dict,
                 correlation: float) -> float:
    """The standard error of the mean over mutants. `correlation` is that of
    two mutants of one cluster, which the smoke test is too small to estimate:
    at 1 a second mutant of a cluster adds nothing but seeds."""
    n = sum(cluster_sizes)
    shared = sum(c + correlation * c * (c - 1) for c in cluster_sizes)
    return math.sqrt(spread["mutant_variance"] * shared / n ** 2
                     + spread["seed_variance"] / (n * seeds))


def cmd_size(args) -> int:
    import run_experiments as rx  # noqa: PLC0415
    rows = []
    for path in args.runs:
        with open(path, newline="") as handle:
            rows += list(csv.DictReader(handle))
    spread = variance(pairs(rows, measures(args.cap)[args.measure])[0])
    print("spread", {k: round(v, 4) for k, v in spread.items()})
    seconds = {lang: statistics.fmean(number(r["wall_s"]) for r in rows
                                      if r["language"] == lang)
               for lang in rx.JOURNAL_LANGUAGES}
    print("mean wall_s", {k: round(v, 1) for k, v in seconds.items()})
    clusters = rx.seeded_clusters()
    language = {n: lang for n, lang, _ in rx.REGISTRY_ROLES}
    table = []
    for per_cluster in (1, 2, 3, 99):
        specs = rx.breach_mutants(per_cluster)
        sizes: dict = {}
        for s in specs:
            sizes[clusters[s]] = sizes.get(clusters[s], 0) + 1
        slot_s = 4 * sum(seconds[language[s]] for s in specs)
        for seeds in range(2, 13, 2):
            hours = (slot_s * seeds * args.overhead
                     / (args.hosts * args.jobs * 3600))
            table.append((predicted_se(list(sizes.values()), seeds, spread,
                                       args.correlation),
                          per_cluster, len(specs), seeds, hours))
    for se, per_cluster, n, seeds, hours in sorted(table):
        fits = "fits" if hours <= args.budget_hours else "    "
        name = "all" if per_cluster == 99 else per_cluster
        print(f"{fits} per_cluster={name:<3} mutants={n:<4} seeds={seeds:<3} "
              f"runs={4 * n * seeds:<6} hours/host={hours:5.2f} "
              f"se={se:.4f} ci=+-{1.96 * se:.4f}")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="verb", required=True)
    s = sub.add_parser("score")
    s.add_argument("tree", type=Path)
    s.add_argument("--out", type=Path, required=True)
    s.add_argument("--jobs", type=int, default=1)
    s.set_defaults(run=cmd_score)
    r = sub.add_parser("report")
    r.add_argument("runs", type=Path, nargs="+")
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("--cap", type=float, required=True,
                   help="the runs' wall cap in seconds")
    r.set_defaults(run=cmd_report)
    z = sub.add_parser("size")
    z.add_argument("runs", type=Path, nargs="+")
    z.add_argument("--measure", default="recovered",
                   choices=["recovered", "first_gen"])
    z.add_argument("--cap", type=float, required=True)
    z.add_argument("--correlation", type=float, default=0.5)
    z.add_argument("--overhead", type=float, default=1.0,
                   help="a run phase's slot time over its runs' wall time")
    z.add_argument("--hosts", type=int, default=2)
    z.add_argument("--jobs", type=int, default=8)
    z.add_argument("--budget-hours", type=float, default=6.5)
    z.set_defaults(run=cmd_size)
    args = ap.parse_args(argv)
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
