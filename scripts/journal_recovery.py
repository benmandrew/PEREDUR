#!/usr/bin/env python3
"""Score the journal campaign's seeded runs for recovery against time.

usage: journal_recovery.py --out recovery-curves.csv [options] TREE...

Each TREE is a collected results directory of a seeded corpus,
experiments/results-journal-<tag>/ as journal_reduce.py reads it. For each
run directory this calls score_curves.score_run, from the PEREDUR checkout
that --peredur names (default: this one), on the run's accumulated/index.tsv against the mutant's
target, and keeps summarise()'s time_to_first_ideal_repair: the elapsed
seconds at which the accumulator first held a repair that implies the target
(compare: equivalent or strictly stronger).

The target of a mutant, a path relative to the PEREDUR root:

  1. the registry row's base column (examples/registry/<language>.csv), as
     for the TLSF seeded mutants, whose base is the lowered SYNTCOMP file;
  2. else seed.json beside the input: its base_path, or its base looked up
     by id in the nearest bases.tsv above the input, as for the Spectra
     strata (examples/spectra-seeded).

A run whose target is missing or not a file stops the script before any
scoring. The target is copied into a scratch ideals directory of its own,
since score_curves passes compare a directory.

Each row reads a run twice. first_s is the run as it stands, climbed
repairs included. first_search_s is its climb-free reading: for a run with
the output climb on, the rebuild that the checkout's scripts/climb_free.py
writes into a scratch directory, never into the run. A run with the climb
off (ladder, scalarised, random) is its own climb-free reading, and so is a
run killed at the cap in its search, which never climbed. A run killed in its
climb is rebuilt too, by climb_free.py's reading of its stats-only run.json and
pre-climb listing. A run that accumulated nothing recovers in neither reading.

Columns (scripts/plot_recovery.py's, then provenance):

  language, arm, spec, seed   arm in plot_recovery.py's names (+novelty,
                              +remove); spec and seed from the directory name
  search_s, wall_s            the climb-free and the climbed wall time:
                              run.json's wall_s and the rebuild's; for a run
                              killed at the cap, the harness CSV's
                              wall_time_s or harness.json's wall_s for both,
                              but a search_s that is the rebuild's for one
                              killed in its climb
  first_search_s, first_s     the two readings; empty if no repair implies
                              the target
  corpus, run_dir, target
  input                       the mutant, relative to the PEREDUR root;
                              journal_rq1.py reads its seed.json

A run whose comparison fails (compare timed out or exited non-zero), or
whose rebuild fails, has no row: its recovery is unknown, not absent. Those
runs are listed on stderr and the script exits 1, so journal_reduce.py
--check-inputs reports recovery as partial.

Options: --registry DIR (default <peredur>/examples/registry), --results-csv
(default results-journal-<tag>.csv beside each tree), --jobs N (runs scored
at once), --scratch DIR (kept; default a temporary directory, removed),
--compare-timeout S (default score_curves's), --mutants-only (skip each run
whose subject has neither a registry base nor a seed.json, as on a tree that
mixes mutants with other subjects, such as the pilot's; a mutant whose target
is missing still stops the script).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import shutil
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_reduce as red  # noqa: E402
from common import finished_manifest, reached_climb  # noqa: E402

FIELDS = ["language", "arm", "spec", "seed", "search_s", "wall_s",
          "first_search_s", "first_s", "corpus", "run_dir", "target",
          "input"]
PLOT_ARMS = {v: k for k, v in red.CURVE_ARMS.items()}


class TargetError(Exception):
    """A mutant whose target cannot be found."""


def target_of(peredur, reg, input_path):
    """The target's path, relative to the PEREDUR root or absolute."""
    if reg is not None and reg.get("base"):
        found = reg["base"]
    else:
        if input_path is None:
            raise TargetError("no input path, so no seed.json, and no "
                              "registry row with a base")
        seed_json = peredur / Path(input_path).parent / "seed.json"
        if not seed_json.exists():
            raise TargetError(f"no registry base and no {seed_json}")
        seed = json.loads(seed_json.read_text())
        found = seed.get("base_path") or base_from_bases(
            peredur, Path(input_path), seed.get("base"))
    path = peredur / found
    if not path.is_file():
        raise TargetError(f"target {found} is not a file")
    return found


def is_mutant(peredur, reg, input_path):
    """Whether a run's subject has a target to look up: a registry base, or
    a seed.json beside its input."""
    return bool(reg is not None and reg.get("base")) or bool(
        input_path and (peredur / Path(input_path).parent / "seed.json")
        .exists())


def base_from_bases(peredur, input_path, base_id):
    if not base_id:
        raise TargetError(f"seed.json beside {input_path} names no base")
    for folder in (peredur / input_path).parents:
        tsv = folder / "bases.tsv"
        if tsv.exists():
            rows = [line.split("\t") for line in
                    tsv.read_text().splitlines()
                    if line and not line.startswith("#")]
            for row in rows[1:]:
                if row[0] == base_id:
                    return row[1]
            raise TargetError(f"{tsv} has no base {base_id}")
        if folder == peredur:
            break
    raise TargetError(f"no bases.tsv above {input_path} for base {base_id}")


def plan(trees, peredur, registry, harness, scratch, mutants_only=False):
    """One job per run directory; every target resolved before any runs."""
    jobs, missing = [], []
    ideals = {}
    for tree in trees:
        corpus = red.corpus_of(tree)
        for run in red.run_dirs(tree):
            m = red.RUN_DIR.match(run.name)
            arm, scheme, spec, seed = (m.group("arm"), m.group("scheme"),
                                       m.group("spec"), int(m.group("seed")))
            # Killed at the cap: read as no run.json.
            manifest = finished_manifest(run)
            reg, input_path = registry.lookup(
                spec, manifest.get("input") if manifest else None)
            language = reg["language"] if reg else (
                red.EXTENSIONS.get(Path(input_path).suffix, "")
                if input_path else "")
            if mutants_only and not is_mutant(peredur, reg, input_path):
                continue
            try:
                target = target_of(peredur, reg, input_path)
            except TargetError as exc:
                missing.append(f"{run}: {exc}")
                continue
            if target not in ideals:
                folder = scratch / "ideals" / hashlib.sha1(
                    target.encode()).hexdigest()[:12]
                folder.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(peredur / target, folder / Path(target).name)
                ideals[target] = folder
            hrow = harness.get((corpus, arm, scheme, spec, seed))
            hjson = (json.loads((run / "harness.json").read_text())
                     if (run / "harness.json").exists() else {})
            wall = (manifest["wall_s"] if manifest else
                    float(hrow["wall_time_s"]) if hrow and
                    hrow.get("wall_time_s") else hjson.get("wall_s"))
            jobs.append({
                "run": run, "corpus": corpus, "language": language,
                "arm": arm, "spec": spec, "seed": seed, "target": target,
                "input": input_path or "",
                "ideals": ideals[target], "wall": wall,
                # A run killed in its climb is rebuilt as a finished one is,
                # with the end of its search for its climb-free wall time.
                "climb": (bool(red.dig(manifest, "config", "filters",
                                       "climb_output")) if manifest else
                          reached_climb(run)),
                "rebuild": scratch / "rebuilds" / corpus / run.name})
    return jobs, missing


class ScoreError(Exception):
    pass


def first_ideal(sc, run, job, timeout):
    args = argparse.Namespace(
        maximality=False, spec=job["spec"], ideals=str(job["ideals"]),
        compare_timeout=timeout, cuts=20, jobs=0, maximal_timeout=900,
        deadline_s=0, summary=True)
    summary = sc.summarise(sc.score_run(run, args, None))
    value = summary["time_to_first_ideal_repair"]
    if value == "" and summary["time_to_first_ideal_repair_censored"] == "":
        raise ScoreError(f"{run}: compare against {job['target']} failed")
    return float(value) if value != "" else None


def score(job, peredur, timeout):
    """(row, None) or (None, the reason the run has no row)."""
    scripts = str(peredur / "scripts")
    if scripts not in sys.path:
        sys.path.insert(0, scripts)
    import climb_free as cf  # noqa: E402
    import score_curves as sc  # noqa: E402
    run = job["run"]
    try:
        first = first_ideal(sc, run, job, timeout)
        index = red.read_index(run / "accumulated" / "index.tsv") or []
        search_wall = job["wall"]
        if job["climb"] and index:
            if job["rebuild"].exists():
                shutil.rmtree(job["rebuild"])
            job["rebuild"].parent.mkdir(parents=True, exist_ok=True)
            cf.rebuild(run, job["rebuild"])
            first_search = first_ideal(sc, job["rebuild"], job, timeout)
            search_wall = json.loads(
                (job["rebuild"] / "run.json").read_text())["wall_s"]
        else:
            first_search = first
    except (ScoreError, cf.RebuildError) as exc:
        return None, f"{run}: {exc}"
    return {"language": job["language"],
            "arm": PLOT_ARMS.get(job["arm"], job["arm"]),
            "spec": job["spec"], "seed": job["seed"],
            "search_s": search_wall, "wall_s": job["wall"],
            "first_search_s": first_search, "first_s": first,
            "corpus": job["corpus"], "run_dir": run.name,
            "target": job["target"], "input": job["input"]}, None


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trees", nargs="+", type=Path)
    ap.add_argument("--peredur", type=Path, default=HERE.parent,
                    help="the checkout the campaign ran (default: this one)")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--registry", type=Path)
    ap.add_argument("--results-csv", nargs="*", default=None)
    ap.add_argument("--jobs", type=int, default=1)
    ap.add_argument("--scratch", type=Path)
    ap.add_argument("--compare-timeout", type=int)
    ap.add_argument("--mutants-only", action="store_true")
    args = ap.parse_args(argv)
    peredur = args.peredur.resolve()
    registry = red.Registry(args.registry or peredur / "examples" /
                            "registry", peredur)
    harness = red.read_harness(red.harness_csvs(args.trees,
                                                args.results_csv))
    if args.compare_timeout is None:
        sys.path.insert(0, str(peredur / "scripts"))
        import run_experiments  # noqa: E402
        args.compare_timeout = run_experiments.COMPARE_TIMEOUT_S

    with tempfile.TemporaryDirectory() as tmp:
        scratch = args.scratch or Path(tmp)
        jobs, missing = plan(args.trees, peredur, registry, harness,
                             scratch, args.mutants_only)
        if missing:
            for line in missing:
                print(f"no target: {line}", file=sys.stderr)
            print(f"{len(missing)} run(s) have no target; nothing scored",
                  file=sys.stderr)
            return 2
        with ProcessPoolExecutor(max(args.jobs, 1)) as pool:
            results = list(pool.map(score, jobs, [peredur] * len(jobs),
                                    [args.compare_timeout] * len(jobs)))
    rows = [r for r, _ in results if r is not None]
    failed = [why for _, why in results if why is not None]
    rows.sort(key=lambda r: (r["corpus"], r["language"], r["spec"],
                             r["arm"], r["seed"]))
    red.write_csv(args.out, FIELDS, rows)
    print(f"{args.out}: {len(rows)} runs")
    for why in failed:
        print(f"unscored: {why}", file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
