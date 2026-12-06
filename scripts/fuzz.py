#!/usr/bin/env python3
"""Run PEREDUR's fuzzers for a fixed time, on one host, and report crashes.

    fuzz.py run --out DIR (--until 2026-12-07T09:00 | --seconds N) [--cores N]
    fuzz.py report --out DIR

`run` expects the fuzz preset's build (`cmake --preset fuzz && cmake --build
build-fuzz`). It first runs `fretish_sweep`, sharded over
every core, which checks the finite FRETISH lowering space against FRET and
ends. It then shares the cores between the libFuzzer targets by weight and runs one
long-lived worker per core on each target's shared corpus until the deadline,
restarting a worker after a crash. Under DIR:

    corpus/<target>/   the corpus, kept between runs, so a second run resumes
    crashes/<target>/  crash-*, timeout-* and oom-* inputs
    logs/<target>-<i>.log  worker i's output; logs/sweep-<i>.log the sweep's

`report` prints, per target, executions, coverage and the crash inputs found.
Replay one with `build-fuzz/fuzz/<target>_fuzzer <file>`; "Fuzzing" in
docs/dev/testing.md says what each target checks.
"""

from __future__ import annotations

import argparse
import datetime as dt
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Share of the cores, by target. The FRETISH equivalence target gets the least:
# fretish_sweep has already checked its finite structure space, so it only
# varies formula content. The content-driven targets get the most.
WEIGHTS = {
    "parser": 2,
    "symgame": 3,
    "implication": 3,
    "formula": 2,
    "counting": 2,
    "operators": 3,
    "ltl_equivalence": 1,
}

# Per-target libFuzzer flags. The parser needs a large -max_len to nest a
# formula deep enough for the #276 stack overflows.
EXTRA_FLAGS = {
    "parser": ["-max_len=65536"],
}

# Checks that fail on a defect already reported, turned off so that a long run
# looks past them instead of stopping on the same input again. Remove an entry
# once its defect is fixed. The operators keys are the four reported with that
# target; the counting two are count_traces summing runs over a
# nondeterministic automaton, and a Buchi conjunct counting fewer prefixes
# than its conjunction with a safety formula.
KNOWN_DEFECTS = {
    "PEREDUR_FUZZ_SKIP": "tlsf-initial,zero-tick,psp-min-duration,slot-merge",
    "PEREDUR_FUZZ_COUNTING_SKIP_NONDET": "1",
    "PEREDUR_FUZZ_COUNTING_SKIP_CONJUNCTION": "1",
}

# Parser seeds: the first byte picks the parser (see fuzz/parser_fuzzer.cpp).
SEED_SELECTORS = {".tlsf": 1, ".psp": 2, ".json": 3}
MAX_SEED_BYTES = 65535


def fuzzer_binary(build: Path, target: str) -> Path:
    return build / "fuzz" / f"{target}_fuzzer"


def write_parser_seeds(seed_dir: Path) -> int:
    """Writes every tracked example in a format the parser reads, prefixed
    with its selector byte. Returns how many were written."""
    listing = subprocess.run(
        ["git", "ls-files", "examples", "test"],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    if listing.returncode == 0:
        tracked = listing.stdout.split()
    else:
        # Not a git checkout, such as a copied tree: every file will do.
        tracked = [
            str(p.relative_to(ROOT))
            for top in ("examples", "test")
            for p in sorted((ROOT / top).rglob("*"))
            if p.is_file()
        ]
    seed_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for name in tracked:
        selector = SEED_SELECTORS.get(Path(name).suffix)
        if selector is None:
            continue
        data = (ROOT / name).read_bytes()
        if len(data) > MAX_SEED_BYTES:
            continue
        (seed_dir / f"seed-{count:05d}").write_bytes(bytes([selector]) + data)
        count += 1
    return count


def share_cores(targets: list[str], cores: int) -> dict[str, int]:
    """At least one core each, the rest in proportion to WEIGHTS."""
    if cores < len(targets):
        sys.exit(f"fuzz.py: {len(targets)} targets need at least that many cores")
    total = sum(WEIGHTS[t] for t in targets)
    share = {t: max(1, cores * WEIGHTS[t] // total) for t in targets}
    spare = cores - sum(share.values())
    for target in sorted(targets, key=lambda t: -WEIGHTS[t]):
        if spare <= 0:
            break
        share[target] += 1
        spare -= 1
    return share


def run_sweep(build: Path, logs: Path, cores: int) -> bool:
    sweep = build / "fuzz" / "fretish_sweep"
    if not sweep.exists():
        print(f"fuzz.py: no {sweep}; skipping the sweep")
        return True
    print(f"fuzz.py: fretish_sweep over {cores} shards")
    procs = []
    for shard in range(cores):
        log = open(logs / f"sweep-{shard}.log", "w")
        procs.append(
            subprocess.Popen(
                ["nice", str(sweep), str(shard), str(cores)],
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        )
    failed = [i for i, p in enumerate(procs) if p.wait() != 0]
    if failed:
        print(f"fuzz.py: fretish_sweep failed on shards {failed}; see logs/")
    return not failed


def cmd_run(args: argparse.Namespace) -> int:
    build = Path(args.build).resolve()
    out = Path(args.out).resolve()
    logs = out / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    if args.until:
        deadline = dt.datetime.fromisoformat(args.until)
        seconds = int((deadline - dt.datetime.now()).total_seconds())
    else:
        seconds = args.seconds
    if seconds <= 0:
        sys.exit("fuzz.py: the deadline has passed")
    cores = args.cores or os.cpu_count() or 1

    sweep_ok = args.no_sweep or run_sweep(build, logs, cores)
    started = time.monotonic()

    targets = [t for t in WEIGHTS if fuzzer_binary(build, t).exists()]
    if args.only:
        targets = [t for t in targets if t in args.only.split(",")]
    missing = sorted(set(WEIGHTS) - set(targets))
    if missing:
        print(f"fuzz.py: not running {', '.join(missing)}")
    share = share_cores(targets, cores)
    remaining = seconds - int(time.monotonic() - started)

    deadline = time.monotonic() + remaining
    threads = []
    for target in targets:
        corpus = out / "corpus" / target
        crashes = out / "crashes" / target
        corpus.mkdir(parents=True, exist_ok=True)
        crashes.mkdir(parents=True, exist_ok=True)
        command = [
            "nice",
            str(fuzzer_binary(build, target)),
            "-timeout=60",
            "-rss_limit_mb=4096",
            f"-artifact_prefix={crashes}/",
            *EXTRA_FLAGS.get(target, []),
        ]
        dictionary = ROOT / "fuzz" / "dict" / f"{target}.dict"
        if dictionary.exists():
            command.append(f"-dict={dictionary}")
        corpora = [str(corpus)]
        if target == "parser":
            seeds = out / "seeds" / "parser"
            if not seeds.exists():
                print(f"fuzz.py: {write_parser_seeds(seeds)} parser seeds")
            corpora.append(str(seeds))
        print(f"fuzz.py: {target} on {share[target]} cores for {remaining} s")
        work = out / "work" / target
        work.mkdir(parents=True, exist_ok=True)
        for index in range(share[target]):
            thread = threading.Thread(
                target=run_worker,
                args=(
                    command,
                    corpora,
                    deadline,
                    logs / f"{target}-{index}.log",
                    work,
                ),
            )
            thread.start()
            threads.append(thread)
    for thread in threads:
        thread.join()
    report(out)
    return 0 if sweep_ok else 1


def run_worker(
    command: list[str],
    corpora: list[str],
    deadline: float,
    log_path: Path,
    work: Path,
) -> None:
    """One long-lived fuzzer process on the shared corpus, restarted after
    each crash until the deadline. Fork mode would restart its jobs every few
    seconds, losing the warm fork server, formaliser and Spot caches, which
    cost symgame about two thirds of its speed. Workers see each other's finds
    through libFuzzer's periodic corpus reload."""
    fast_failures = 0
    with open(log_path, "a") as log:
        while (left := int(deadline - time.monotonic())) > 5:
            began = time.monotonic()
            proc = subprocess.run(
                [*command, f"-max_total_time={left}", *corpora],
                stdout=log,
                stderr=subprocess.STDOUT,
                cwd=work,
                env={**KNOWN_DEFECTS, **os.environ},
            )
            if proc.returncode == 0:
                return
            # A process that dies at once, again and again, is not finding
            # bugs: the binary or its tools are broken.
            fast_failures = fast_failures + 1 if time.monotonic() - began < 10 else 0
            if fast_failures >= 5:
                print(f"fuzz.py: giving up on {log_path.name}: five fast failures")
                return


# libFuzzer prints `#N  NEW  cov: ...`, and `#N: cov: ...` in fork mode.
STAT = re.compile(r"#(\d+):?\s+(?:[A-Z]+\s+)?cov: (\d+) ft: (\d+)")
# Each start of a worker's process prints this once.
RUN_START = "INFO: Seed:"


def target_stats(logs: list[Path]) -> tuple[int, int, int] | None:
    """Executions summed over every process of every worker, and the largest
    coverage and feature counts any of them reached."""
    execs = cov = ft = 0
    seen = False
    for log in logs:
        for run in log.read_text(errors="replace").split(RUN_START):
            stats = STAT.findall(run)
            if not stats:
                continue
            seen = True
            execs += int(stats[-1][0])
            cov = max(cov, max(int(c) for _, c, _ in stats))
            ft = max(ft, max(int(f) for _, _, f in stats))
    return (execs, cov, ft) if seen else None


def report(out: Path) -> None:
    sweeps = sorted((out / "logs").glob("sweep-*.log"))
    if sweeps:
        passed = sum("all equivalent" in p.read_text() for p in sweeps)
        print(f"fretish_sweep: {passed} of {len(sweeps)} shards passed")
    for target in WEIGHTS:
        logs = sorted((out / "logs").glob(f"{target}-*.log"))
        if not logs:
            continue
        stats = target_stats(logs)
        crashes = sorted((out / "crashes" / target).glob("*-*"))
        line = f"{target}: {len(logs)} worker(s), "
        if stats:
            execs, cov, ft = stats
            line += f"{execs:,} execs, cov {cov}, ft {ft}"
        else:
            line += "no progress lines"
        line += f", {len(crashes)} crash input(s)"
        print(line)
        for crash in crashes:
            print(f"    {crash}")


def cmd_report(args: argparse.Namespace) -> int:
    report(Path(args.out).resolve())
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Run the fuzzers to a deadline and report crashes."
    )
    sub = parser.add_subparsers(dest="command", required=True)
    run = sub.add_parser("run", help="run the sweep, then every fuzzer")
    run.add_argument("--out", required=True, help="corpus, crash and log root")
    run.add_argument("--build", default=str(ROOT / "build-fuzz"))
    when = run.add_mutually_exclusive_group(required=True)
    when.add_argument("--until", help="local ISO time to stop, e.g. 2026-12-07T09:00")
    when.add_argument("--seconds", type=int)
    run.add_argument("--cores", type=int, help="default: every core")
    run.add_argument("--only", help="comma-separated targets")
    run.add_argument("--no-sweep", action="store_true")
    run.set_defaults(func=cmd_run)
    rep = sub.add_parser("report", help="summarise a run directory")
    rep.add_argument("--out", required=True)
    rep.set_defaults(func=cmd_report)
    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
