#!/usr/bin/env python3
"""Lifted syntactic and semantic similarity of each returned repair to its original.

usage: closeness.py OUT.csv RUN_DIR... [--keep FILE] [--jobs N] [--timeout S]
                    [--mtcount PATH] [--fresh]

An argument @FILE stands for the arguments FILE lists, one a line, so a
campaign phase can pass thousands of run directories.

Each run directory holds `original.slots.tsv` and, for each repair to score, a
`<name>.slots.tsv` sidecar: PEREDUR writes them on every language's path
("Run output" in docs/dev/algorithm.md), and AuRUS on its branch
feat/slot-output. Formulae are read in Spot's syntax, every atom quoted, and
scored with Spot's ltlf2dfa from PATH (similarity.py). Which repairs are scored is read from the
directory: PEREDUR's `accumulated/maximal.tsv` (the run's maximal set), and
AuRUS's `spec<i>.slots.tsv` files, filtered by `--keep <file>` when given (one
path per line, the well-separated solutions). A kept path and a run directory
are compared resolved, since aurus_screen.py writes absolute paths and the
campaign passes run directories relative to the checkout.

Scores follow the paper, not either engine: Eq. (lift) over slots, with
Eq. (synsim) and Eq. (semsim) from similarity.py. Both sidecar formats reduce
to rows (section, slot, removed, formula); a slot of the repair that the
original does not have is a new slot, and a removed or missing one is empty.
AuRUS's crossover can leave two formulae descended from one slot, and its
sidecar then lists both under that slot: the slot is scored by whichever is
closer to the original, under each measure separately.

--timeout bounds each ltlf2dfa translation. A repair whose count needs a
formula that ran out is written with error TimeoutExpired and no scores, as
a Spot failure is, and closeness_tables.py counts it in \\CloseErrors.

--mtcount names PEREDUR's mtcount (tools/mtcount, built beside peredur),
which counts on Spot's automaton in process; the default reads ltlf2dfa's
--mtdfa-dot output in Python. The counts are the same; mtcount skips an
output that reaches gigabytes on the smart-home specifications. The MTCOUNT
environment variable sets the same path. Each worker keeps one mtcount
server, which caches the automata it has translated and counts semsim's
conjunction (phi) & (psi) on the product of phi's and psi's automata. A
worker scores up to eight of one run's repairs together, so the run's
original is translated once for them. --timeout then bounds each translation and each product.

A repair's scores depend only on its sidecar and its run's original, so a
pass keeps the row of each repair that OUT.csv already holds, keyed by tool,
run directory and repair, and scores only the others. A row whose repair the
runs no longer list is dropped. So a rerun after a few run directories
changed, such as a climb-free rebuild, scores only what changed. --fresh
scores every repair again. OUT.csv is written beside its place and renamed
into it, so a killed pass leaves the previous one whole.
"""
from __future__ import annotations

import argparse
import csv
import os
import re
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import similarity as sim  # noqa: E402

_KEYWORDS = {"G", "F", "X", "U", "R", "W", "M", "true", "false"}


def to_spot(expr: str) -> str:
    """A TLSF expression in Spot's syntax, every signal double-quoted.

    Quoting keeps a signal such as `Fa` or `X1` from reading as an operator.
    """
    out, i = [], 0
    for m in re.finditer(r"[A-Za-z_][A-Za-z0-9_.']*", expr):
        out.append(expr[i:m.start()])
        word = m.group(0)
        out.append(word if word in _KEYWORDS else f'"{word}"')
        i = m.end()
    out.append(expr[i:])
    return "".join(out)


def read_slots(path: Path) -> dict[tuple[str, str], list[str]]:
    """Live slots of one sidecar, as (section, slot) -> Spot formulae."""
    slots: dict[tuple[str, str], list[str]] = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            slot = row.get("index", row.get("slot"))
            if row.get("removed", "0") == "1":
                continue
            slots.setdefault((row["section"], slot), []).append(
                to_spot(row["formula"]))
    return slots


def pairs(original, repair):
    keys = sorted(set(original) | set(repair))
    return [((original.get(k) or [None])[0], repair.get(k, [])) for k in keys]


def lifted(measure, ps):
    """Eq. (lift), each slot scored by its candidate closest to the original."""
    return sim.lift(measure, [
        (o, max(cands, key=lambda c: measure(o, c)) if o is not None and cands
         else (cands[0] if cands else None))
        for o, cands in ps])


def score(job):
    tool, run, name, orig_path, rep_path = job
    o, r = read_slots(orig_path), read_slots(rep_path)
    ps = pairs(o, r)
    try:
        return [tool, run, name, len(ps),
                round(lifted(sim.synsim, ps), 6),
                round(lifted(sim.semsim, ps), 6), ""]
    except Exception as exc:  # a Spot failure on one formula
        return [tool, run, name, len(ps), "", "", type(exc).__name__]


def score_chunk(jobs):
    """score each of a few of one run's jobs in turn, so that one worker, and
    its mtcount server's cache, sees the run's original throughout."""
    return [score(job) for job in jobs]


# Jobs per task. A run's repairs are split so that its slow ones, which can
# each run out at the timeout, spread over the workers.
CHUNK = 8


def chunks(runs):
    """Each run's jobs in order, CHUNK at a time, no chunk spanning two runs."""
    for jobs in runs:
        for i in range(0, len(jobs), CHUNK):
            yield jobs[i:i + CHUNK]


def setup(seconds, mtcount):
    sim.TIMEOUT = seconds
    if mtcount:
        sim.MTCOUNT = mtcount


def jobs_for(run: Path, keep: set[str] | None):
    original = run / "original.slots.tsv"
    if not original.exists():
        return
    maximal = run / "accumulated" / "maximal.tsv"
    if maximal.exists():
        with open(maximal, newline="") as f:
            for row in csv.DictReader(f, delimiter="\t"):
                stem = Path(row["file"]).with_suffix("")
                yield ("peredur", str(run), stem.name, original,
                       run / "accumulated" / f"{stem.name}.slots.tsv")
        return
    for side in sorted(run.glob("spec*.slots.tsv")):
        tlsf = str(side.resolve()).replace(".slots.tsv", ".tlsf")
        if keep is None or tlsf in keep:
            yield ("aurus", str(run), side.name.split(".")[0], original, side)


HEADER = ["tool", "run", "repair", "slots", "f_synsim", "f_semsim", "error"]


def previous_rows(path: str) -> dict[tuple[str, str, str], list[str]]:
    """The rows of an earlier pass's OUT.csv by (tool, run, repair); none
    when it is missing or has another header."""
    try:
        with open(path, newline="") as f:
            rows = list(csv.reader(f))
    except FileNotFoundError:
        return {}
    if not rows or rows[0] != HEADER:
        return {}
    return {(r[0], r[1], r[2]): r for r in rows[1:] if len(r) == len(HEADER)}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0],
                                 fromfile_prefix_chars="@")
    ap.add_argument("out")
    ap.add_argument("runs", nargs="+", type=Path)
    ap.add_argument("--keep", type=Path)
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    ap.add_argument("--timeout", type=float,
                    help="seconds per ltlf2dfa translation; a repair with a "
                    "formula that runs out is reported with error "
                    "TimeoutExpired (default: no limit)")
    ap.add_argument("--mtcount",
                    help="path of PEREDUR's mtcount, to count in process "
                    "(default: $MTCOUNT, else ltlf2dfa's DOT output)")
    ap.add_argument("--fresh", action="store_true",
                    help="score every repair, keeping no row of OUT.csv")
    a = ap.parse_args(argv)
    keep = ({str(Path(p).resolve()) for p in a.keep.read_text().split()}
            if a.keep else None)
    runs = [list(jobs_for(run, keep)) for run in a.runs]
    previous = {} if a.fresh else previous_rows(a.out)
    key = lambda job: (job[0], job[1], job[2])  # noqa: E731
    todo = [[job for job in jobs if key(job) not in previous] for jobs in runs]
    scored = {}
    if any(todo):
        with ProcessPoolExecutor(a.jobs, initializer=setup,
                                 initargs=(a.timeout, a.mtcount)) as pool:
            for rows in pool.map(score_chunk, chunks(todo)):
                scored.update(((r[0], r[1], r[2]), r) for r in rows)
    kept = sum(key(job) in previous for jobs in runs for job in jobs)
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    part = a.out + ".part"
    with open(part, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(HEADER)
        for jobs in runs:
            for job in jobs:
                w.writerow(previous.get(key(job)) or scored[key(job)])
    os.replace(part, a.out)
    print(f"{a.out}: {kept} repair(s) kept, {len(scored)} scored",
          file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
