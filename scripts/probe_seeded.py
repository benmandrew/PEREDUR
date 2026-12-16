#!/usr/bin/env python3
"""Estimate the trivial-reversion probability of each subject of a TLSF,
FRETISH, PSP or Spectra seeded corpus.

For a mutant O with base B, ``sample-mutants`` draws chains of one and two
undirected mutations from O with the search's own operator (the config's
mutation keys, no parent context) and writes each distinct result with its
draw count per depth. A result counts as a reversion when it is realisable
and implies B. ``compare`` decides the implication under the pair order
(forward direction only); a result that also implies O is unrealisable and
skips ``realize``. This is the probe of the FRETISH seeded corpus
(``experiments/2026-11-13-seeded-corpus/scripts/probe.py``) for the corpora
under ``examples/``.

``p1`` and ``p2`` are the shares of the draws at depth 1 and depth 2 that are
reversions. Writes ``<corpus>/probe.csv`` a row at a time, as subjects
finish. Each finished subject leaves ``<work>/<subject>/row.json``, and a
rerun reuses it. Each subject runs its tools pinned to one CPU
(``scripts/tool_runner.py``). ``--budget`` bounds each subject's wall time: a
subject that runs out has ``unfinished`` set and no p1 or p2, and the seeding
script reads it as unprobed.

    python3 scripts/probe_seeded.py --corpus examples/tlsf-seeded \\
        --config example-config.toml --jobs 8
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import shutil
import sys
import time
from pathlib import Path

from tool_runner import (CpuPool, ToolMissing, Tools, parse_compare,
                         realize_verdict, run)

REPO = Path(__file__).resolve().parents[1]
FIELDS = ("subject", "distinct", "implies_base", "implies_mutant",
          "reversions", "p1", "p2", "unfinished")


class OutOfTime(Exception):
    """A subject's --budget ran out."""


class Budget:
    """The seconds each tool run of one subject may take: the per-run
    timeout, cut to what is left of the subject's budget when it has one."""

    def __init__(self, seconds: float, timeout: float):
        self.end = time.monotonic() + seconds if seconds else None
        self.timeout = timeout

    def take(self) -> float:
        if self.end is None:
            return self.timeout
        left = self.end - time.monotonic()
        if left <= 0:
            raise OutOfTime
        return min(self.timeout, left)

    def spent(self) -> None:
        """Raises OutOfTime when the budget ran out during the last run, whose
        answer may then be a timeout the budget caused."""
        if self.end is not None and time.monotonic() >= self.end:
            raise OutOfTime


def implies(tools: Tools, samples: Path, ideal: Path, work: Path,
            budget: Budget, pin: list[str]) -> set[str]:
    """The sample files that compare proves imply @p ideal. Raises
    OutOfTime when compare does not finish, since its answer is then
    unknown rather than empty."""
    idir = work / ("ideal-" + ideal.stem)
    shutil.rmtree(idir, ignore_errors=True)
    idir.mkdir(parents=True)
    shutil.copy(ideal, idir / ideal.name)
    env = {**os.environ, "COMPARE_DIRECTIONS": "fwd"}
    out = run([tools.driver("compare"), "--repairs", samples, "--ideals",
               idir, "--timeout", "30"], budget.take(), pin=pin, env=env)
    budget.spent()
    if out is None:
        raise OutOfTime
    found = parse_compare(out.stdout)
    return {name for name, (rel, named) in found.items()
            if named == ideal.name
            and rel in ("equivalent to", "strictly stronger than")}


def realizable(tools: Tools, paths: list[Path], budget: Budget,
               pin: list[str]) -> set[str]:
    """The files of @p paths that realize decides realisable, one run per
    file: realize's multi-file mode stops at the first undecided file and
    has no per-file timeout."""
    realize = tools.driver("realize")
    found = set()
    for p in paths:
        verdict = realize_verdict(realize, p, budget.take(), pin)
        budget.spent()
        if verdict == "REALIZABLE":
            found.add(p.name)
    return found


def spec_extension(subject: Path) -> str:
    """The extension of @p subject's spec and base. A Spectra subject's
    samples are TLSF, and compare reads both, so only the inputs differ."""
    for ext in (".tlsf", ".spectra", ".json"):
        if (subject / f"spec{ext}").is_file():
            return ext
    return ".psp"


def probe(task, pin: list[str]):
    """Probes one subject with its tools pinned to one CPU. A tool that
    sizes its thread pool by affinity (compare, realize) then starts one
    worker: with --jobs subjects each starting a worker per CPU, the threads
    of one process queue on its memory-map lock and the host spends most of
    its time in the kernel."""
    tools, subject, ext, work_root, draws, timeout, config, seconds = task
    work = work_root / subject.name
    done = work / "row.json"
    if done.exists():
        return json.loads(done.read_text())
    shutil.rmtree(work, ignore_errors=True)
    try:
        row = probe_subject(tools, subject, ext, work, draws,
                            Budget(seconds, timeout), config, pin)
    except OutOfTime:
        row = {f: "" for f in FIELDS}
        row["subject"], row["unfinished"] = subject.name, 1
    shutil.rmtree(work / "samples", ignore_errors=True)
    done.write_text(json.dumps(row) + "\n")
    return row


def probe_subject(tools: Tools, subject: Path, ext: str, work: Path,
                  draws: int, budget: Budget, config: Path,
                  pin: list[str]) -> dict:
    """One subject's row; raises OutOfTime when @p budget runs out."""
    samples = work / "samples"
    out = run([tools.driver("sample-mutants"), subject / f"spec{ext}",
               "--config", config, "--out", samples, "--draws", str(draws),
               "--depth", "2", "--seed", "1"], budget.take(), pin=pin)
    budget.spent()
    if out is None or out.returncode != 0:
        raise RuntimeError(f"{subject.name}: sample-mutants failed")
    index = list(csv.DictReader((samples / "index.tsv").open(),
                                delimiter="\t"))
    b = work / f"b{ext}"
    o = work / f"o{ext}"
    shutil.copy(subject / "fixes" / f"base{ext}", b)
    shutil.copy(subject / f"spec{ext}", o)
    above_b = implies(tools, samples, b, work, budget, pin)
    subset = work / "above-base"
    subset.mkdir()
    for f in above_b:
        shutil.copy(samples / f, subset / f)
    above_o = implies(tools, subset, o, work, budget, pin) if above_b \
        else set()
    real = realizable(tools, [samples / f for f in sorted(above_b - above_o)],
                      budget, pin)
    row = {"subject": subject.name,
           "distinct": len({r["file"] for r in index}),
           "implies_base": len(above_b), "implies_mutant": len(above_o),
           "reversions": len(real), "unfinished": 0}
    for d in ("1", "2"):
        total = sum(int(r["count"]) for r in index if r["depth"] == d)
        hit = sum(int(r["count"]) for r in index
                  if r["depth"] == d and r["file"] in real)
        row[f"p{d}"] = hit / total if total else 0.0
    return row


def add_probe_arguments(ap: argparse.ArgumentParser, when: str) -> None:
    """The flags of a seeding script that read this script's results;
    @p when prefixes the help of ``--probe``."""
    ap.add_argument("--probe", type=Path, nargs="+", default=None,
                    metavar="CSV",
                    help=f"{when}probe_seeded.py results covering every "
                         "kept subject")
    ap.add_argument("--max-reversion", type=float, default=0.01,
                    help="with --probe, the p1 or p2 at which a kept subject "
                         "is dropped as trivially reverted")
    ap.add_argument("--unfinished", type=Path, default=None, metavar="FILE",
                    help="with --probe, kept subjects (one id per line) "
                         "whose probe did not finish; they become unprobed")


def apply_probe(rows: list[dict], paths: list[Path], limit: float,
                unfinished: Path | None) -> bool:
    """Records p1 and p2 on each kept row and moves a row with either at or
    above @p limit to the stage ``reverts``, and a row whose probe ran out of
    budget or that @p unfinished lists to ``unprobed``; false when any other
    kept row has no probe."""
    probe = {}
    for path in paths:
        with path.open(newline="") as fh:
            probe.update({r["subject"]: r for r in csv.DictReader(fh)})
    stopped = set(unfinished.read_text().split()) if unfinished else set()
    missing = [r["id"] for r in rows if r["stage"] == "kept"
               and r["id"] not in probe and r["id"] not in stopped]
    if missing:
        print(f"{len(missing)} kept subjects have no probe, "
              f"e.g. {missing[0]}", file=sys.stderr)
        return False
    for r in rows:
        if r["stage"] != "kept":
            continue
        if r["id"] not in probe or \
                str(probe[r["id"]].get("unfinished")) == "1":
            r["stage"], r["p1"], r["p2"] = "unprobed", "", ""
            continue
        p = probe[r["id"]]
        r["p1"], r["p2"] = p["p1"], p["p2"]
        # A subject with no sample implying its base is kept: one or two
        # mutations cannot undo three or four composed edits.
        if max(float(p["p1"]), float(p["p2"])) >= limit:
            r["stage"] = "reverts"
    print(f"{sum(r['stage'] == 'reverts' for r in rows)} kept subjects "
          f"revert with p1 or p2 >= {limit}, "
          f"{sum(r['stage'] == 'unprobed' for r in rows)} unprobed",
          file=sys.stderr)
    return True


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--corpus", type=Path, required=True)
    ap.add_argument("--config", type=Path, required=True,
                    help="config whose mutation keys drive the chains")
    ap.add_argument("--bin", type=Path, default=REPO / "build-release",
                    help="build directory holding sample-mutants, compare "
                         "and realize")
    ap.add_argument("--draws", type=int, default=5000)
    ap.add_argument("--jobs", type=int, default=6,
                    help="subjects probed at once, each pinned to one CPU")
    ap.add_argument("--timeout", type=int, default=3600,
                    help="seconds for each tool run")
    ap.add_argument("--budget", type=int, default=0,
                    help="wall seconds for each subject; 0 for none")
    ap.add_argument("--work", type=Path, default=None,
                    help="scratch directory (default build-probe-<corpus>)")
    ap.add_argument("--only-selected", action="store_true",
                    help="probe only the subjects in selected.txt")
    ap.add_argument("--shard", default="0/1", metavar="K/N",
                    help="probe every N-th subject from the K-th, for "
                    "splitting the corpus across hosts; the CSV then holds "
                    "only this shard")
    args = ap.parse_args()
    subjects = sorted(p for p in (args.corpus / "subjects").iterdir()
                      if p.is_dir())
    if args.only_selected:
        keep = {ln.strip() for ln in
                (args.corpus / "selected.txt").read_text().splitlines()
                if ln.strip() and not ln.startswith("#")}
        subjects = [p for p in subjects if p.name in keep]
    shard, shards = (int(x) for x in args.shard.split("/"))
    subjects = subjects[shard::shards]
    ext = spec_extension(subjects[0])
    work = args.work or REPO / f"build-probe-{args.corpus.name}"
    try:
        tools = Tools(args.bin)
        for name in ("sample-mutants", "compare", "realize"):
            tools.driver(name)
        pool = CpuPool(args.jobs)
    except (ToolMissing, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    tasks = [(tools, s, ext, work, args.draws, args.timeout, args.config,
              args.budget) for s in subjects]
    with (args.corpus / "probe.csv").open("w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=FIELDS, extrasaction="ignore")
        w.writeheader()
        for row in pool.imap(probe, tasks):
            w.writerow(row)
            fh.flush()
            if row.get("unfinished") == 1:
                print(f"{row['subject']}: out of budget", file=sys.stderr)
                continue
            print(f"{row['subject']}: p1={row['p1']:.4f} "
                  f"p2={row['p2']:.4f} ({row['reversions']} of "
                  f"{row['distinct']})", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
