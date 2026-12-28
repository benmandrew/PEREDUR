#!/usr/bin/env python3
"""Run AuRUS over a list of TLSF subjects, once per (subject, seed).

What a `kind = "aurus"` campaign phase runs on a host. AuRUS takes no seed
(its RNG comes from Math.random() with no CLI override), so a seed here is a
repeat index: it names the run and splits the work between hosts, and two
runs of one subject differ only by chance.

    python3 scripts/aurus_campaign.py --subjects experiments/x/subjects.txt \\
        --out experiments/x-aurus --seeds 0 1 2 --gato 7200 --jobs 10

`--subjects` is a committed file of TLSF paths, one per line, relative to the
checkout; blank lines and `#` comments are skipped. A subject is named by its
directory when the file is `spec.tlsf` (the seeded corpora's layout), and by
its stem otherwise.

The AuRUS input rewrite (`ASSERT φ` to `GUARANTEE G (φ)`, `REQUIRE ψ` to
`ASSUME G (ψ)`) is applied only where scripts/aurus_rewrite.py recorded it as
exact: its `aurus.tsv`, found in the subject's directory or a parent of it,
has a row for the subject with verdict `exact`, and `aurus.tlsf` sits beside
the spec. A subject the rewrite leaves unchanged, whose rewrite differs from
it, or that `aurus.tsv` does not list runs as written, and its row says which
(`rewrite` is `applied`, `unchanged`, `differs`, `timeout`, `error` or
`unchecked`).

AuRUS is the checkout `--aurus-root` names, or else `$PEREDUR_AURUS_ROOT`.
Its version is the first word of its `COMMIT.txt`, or else its git head. The
script refuses to start when it cannot determine either, when
`--aurus-commit` is given and the checkout reports another, and when the
checkout's Strix (`lib/new_strix/strix`) does not run on this host: AuRUS
ships a macOS build, and with it every check fails and every run reports no
solution. A run whose log shows a solver under `lib/` failing to run is
recorded as `solver-error`, and the script then exits 1 once every run is done.

Each run writes AuRUS's own output into `<out>/<subject>/seed-NN/` and is kept
whole. A row of `<out>/aurus_results.csv` follows each finished run: the
subject, the seed, the AuRUS commit, the rewrite, the input it ran, the
outcome, the solution count, AuRUS's own and the external wall time, the
exit, the peak resident set, the output directory and AuRUS's settings
string. The run resumes by (subject, seed): a pair with a row is not run
again, and a pair whose directory exists without a row was cut short, so its
directory is kept as `seed-NN.partial-K` and the run starts over.

The manifest, `<out>/aurus-manifest-<hostname>.json`, records the AuRUS path
and commit, the flags, the subjects with their rewrites, the seeds and the
counts. `--manifest` writes a copy where `campaign.py status` reads it.

The flags are the 2026-09 head-to-head's (BASE_FLAGS below, with their
rationale), plus `-GATO=<gato>`, and `-onlyInputsA` with `--only-inputs-a`.
Whether to restrict generated assumptions to inputs is the campaign's
decision, so a phase must state it. A run that outlives GATO by 300 s is
taken to be wedged and its process group is killed.

PEREDUR_AURUS_CMD replaces this script in campaign.py's tests.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import json
import os
import re
import signal
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

# GA parameters, from the AuRUS authors' drivers under scripts/legacy/, which
# record how the paper's numbers were produced. `-k=20` is the model-counter
# bound PEREDUR also uses. `-geneNUM=0` restates the shipped default.
# `-factors=0.7,0.1,0.2` (status, syntactic, semantic) is the shipped default
# stated outright, so the archived settings string records it; one legacy
# driver passes `1,0,0`, which would tell AuRUS to ignore similarity.
# `-removeGuarantees` is in none of the drivers and is not passed.
BASE_FLAGS = [
    "-Max=1000", "-Gen=1000", "-Pop=100", "-k=20", "-addA", "-geneNUM=0",
    "-factors=0.7,0.1,0.2",
]
ONLY_INPUTS_FLAG = "-onlyInputsA"
# AuRUS's GA timeout is internal to its loop, so a wedged JVM or a straggling
# child can outlive it.
KILL_GRACE_S = 300
# The commits this script will measure. A checkout states which it is in
# COMMIT.txt, written when it is staged.
KNOWN_COMMITS = {
    "3f6f01f": "upstream AuRUS as published",
    "e1cfadf": "output-on-timeout: solutions written and dated as found",
    "d06f654": ("slot-output: e1cfadf plus a .slots.tsv sidecar per "
                "solution, output-equivalent to e1cfadf"),
}
COMMIT_FILE = "COMMIT.txt"
ROOT_ENV = "PEREDUR_AURUS_ROOT"
RESULTS_CSV = "aurus_results.csv"
MANIFEST_STEM = "aurus-manifest"
REWRITE_TSV = "aurus.tsv"
REWRITE_TLSF = "aurus.tlsf"
FIELDS = ["subject", "seed", "aurus_commit", "rewrite", "input", "outcome",
          "n_solutions", "aurus_time_s", "wall_time_s", "killed", "exit_code",
          "peak_rss_mb", "out_dir", "settings"]
RSS_SAMPLE_S = 5.0

N_SOLUTIONS_RE = re.compile(r"Num\. of Solutions:\s*(\d+)")
# Anchored so "GA Time:" does not match.
TIME_RE = re.compile(r"^Time:\s*(\d+)", re.MULTILINE)
SETTINGS_RE = re.compile(r"Settings\{(.*)\}")


# AuRUS's own Strix, which it calls for each realisability check, and the
# line its Java side writes to the log when a solver under lib/ fails to run.
STRIX = Path("lib/new_strix/strix")
SOLVER_ERROR_RE = re.compile(r"^ERR: lib/\S+: ", re.MULTILINE)


class Refused(Exception):
    """A reason not to start, printed as it is."""


def parse_out_txt(out_txt: Path) -> dict:
    """n_solutions, aurus_time_s and settings from AuRUS's out.txt. A field
    the file lacks stays blank: a killed run records what it got to."""
    row = {"n_solutions": "", "aurus_time_s": "", "settings": ""}
    try:
        text = out_txt.read_text(errors="replace")
    except OSError:
        return row
    if m := N_SOLUTIONS_RE.search(text):
        row["n_solutions"] = str(int(m.group(1)))
    if m := TIME_RE.search(text):
        row["aurus_time_s"] = str(int(m.group(1)))
    if m := SETTINGS_RE.search(text):
        row["settings"] = m.group(1)
    return row


def solver_errors(run_log: Path) -> int:
    """The lines of run.log in which a solver AuRUS calls failed to run."""
    try:
        text = run_log.read_text(errors="replace")
    except OSError:
        return 0
    return len(SOLVER_ERROR_RE.findall(text))


def outcome(parsed: dict, killed: int, exit_code, solver_errors=0) -> str:
    """One word for a run: killed, solver-error, failed, repaired, none or
    no-output. A run in which a solver failed to run is solver-error even when
    AuRUS reported solutions, since its fitness read the failures."""
    if killed:
        return "killed"
    if solver_errors:
        return "solver-error"
    if parsed["n_solutions"] == "":
        return "failed" if exit_code != 0 else "no-output"
    return "repaired" if int(parsed["n_solutions"]) > 0 else "none"


def subject_name(path: Path) -> str:
    return path.parent.name if path.name == "spec.tlsf" else path.stem


def read_subjects(listing: Path, base: Path) -> list:
    """(name, absolute path) per line of the subject list, in its order."""
    try:
        lines = listing.read_text().splitlines()
    except OSError as exc:
        raise Refused(f"cannot read the subject list {listing}: {exc}")
    out, seen = [], {}
    for number, line in enumerate(lines, 1):
        text = line.split("#", 1)[0].strip()
        if not text:
            continue
        path = Path(text)
        path = path if path.is_absolute() else base / path
        if not path.is_file():
            raise Refused(f"{listing}:{number}: no TLSF file at {path}")
        name = subject_name(path)
        if name in seen:
            raise Refused(f"{listing}:{number}: subject {name} is also line "
                          f"{seen[name]}; a subject runs once per seed")
        seen[name] = number
        out.append((name, path))
    if not out:
        raise Refused(f"{listing} names no subject")
    return out


def rewrite_rows(directory: Path, cache: dict) -> dict:
    """subject -> aurus.tsv row, from the nearest aurus.tsv at or above
    ``directory``; empty when there is none."""
    for folder in (directory, *directory.parents):
        if folder in cache:
            return cache[folder]
        tsv = folder / REWRITE_TSV
        if tsv.is_file():
            with tsv.open(newline="") as handle:
                rows = {r["subject"]: r
                        for r in csv.DictReader(handle, delimiter="\t")}
            cache[folder] = rows
            return rows
    return {}


def rewrite_decision(name: str, path: Path, cache: dict) -> tuple:
    """(rewrite, input path) for one subject: the rewrite only where
    aurus_rewrite.py found it exact, the subject as written otherwise."""
    row = rewrite_rows(path.parent, cache).get(name)
    if row is None:
        return "unchecked", path
    if row.get("rewritten") == "0":
        return "unchanged", path
    if row.get("verdict") != "exact":
        return row.get("verdict") or "unchecked", path
    rewritten = path.parent / REWRITE_TLSF
    if not rewritten.is_file():
        raise Refused(f"{REWRITE_TSV} records the rewrite of {name} as exact, "
                      f"but {rewritten} is missing; rerun aurus_rewrite.py")
    return "applied", rewritten


def aurus_root(given) -> Path:
    """The AuRUS checkout: --aurus-root, else $PEREDUR_AURUS_ROOT."""
    text = given or os.environ.get(ROOT_ENV)
    if not text:
        raise Refused(f"no AuRUS checkout: pass --aurus-root, set {ROOT_ENV}, "
                      f"or give the host `aurus = \"...\"` in the hosts file")
    root = Path(text).expanduser().resolve()
    if not (root / "unreal-repair.sh").is_file():
        raise Refused(f"not an AuRUS checkout: {root / 'unreal-repair.sh'} "
                      f"is missing")
    if not (root / "bin" / "main" / "Main.class").is_file():
        raise Refused(f"AuRUS is not built: run `ant compile` in {root}")
    check_strix(root)
    return root


def check_strix(root: Path) -> None:
    """Refuse a checkout whose Strix does not run on this host.

    AuRUS ships a macOS build of Strix. On Linux each realisability check
    then fails, AuRUS scores every candidate as unrealisable and reports no
    solution with exit code 0, so the run reads as a valid `none`."""
    strix = root / STRIX
    try:
        proc = subprocess.run([str(strix), "--help"], cwd=root,
                              capture_output=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise Refused(f"AuRUS's Strix does not run on this host: {strix}: "
                      f"{exc}")
    if proc.returncode != 0:
        raise Refused(f"AuRUS's Strix does not run on this host: {strix} "
                      f"--help exits {proc.returncode}")


def aurus_version(root: Path) -> tuple:
    """(commit, where it was read). COMMIT.txt first, then git."""
    try:
        words = (root / COMMIT_FILE).read_text().split()
    except OSError:
        words = []
    if words:
        return words[0], COMMIT_FILE
    try:
        head = subprocess.run(["git", "-C", str(root), "rev-parse", "--short",
                               "HEAD"], capture_output=True, text=True,
                              check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        head = ""
    if head:
        return head, "git"
    raise Refused(f"cannot tell which AuRUS {root} is: no {COMMIT_FILE} and "
                  f"no git head. Write the commit into {root / COMMIT_FILE}.")


def checkout_git() -> dict:
    """Branch and head of this PEREDUR checkout, as status reads them."""
    def ask(*command: str) -> str:
        try:
            return subprocess.run(command, check=True, capture_output=True,
                                  text=True, cwd=REPO).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            return "?"
    return {"branch": ask("git", "rev-parse", "--abbrev-ref", "HEAD"),
            "head": ask("git", "rev-parse", "HEAD")}


def peak_rss_mb(pid: int) -> float:
    """VmHWM of one process, in MB; 0.0 once it is gone."""
    try:
        with open(f"/proc/{pid}/status") as handle:
            for line in handle:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1]) / 1024.0
    except (OSError, ValueError, IndexError):
        pass
    return 0.0


def sample_rss(proc, stop: threading.Event, into: dict) -> None:
    while not stop.wait(RSS_SAMPLE_S):
        value = peak_rss_mb(proc.pid)
        if value:
            into["peak"] = max(into.get("peak", 0.0), value)


def run_one(root: Path, tlsf: Path, out_dir: Path, gato: int, env: dict,
            flags: list) -> tuple:
    """One AuRUS run: (exit code, killed, wall seconds, peak RSS MB).

    The JVM runs in its own session so a kill takes its whole process group.
    """
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd = [str(root / "unreal-repair.sh"), *flags, f"-GATO={gato}",
           f"-out={out_dir}", str(tlsf)]
    killed, rss, stop = 0, {}, threading.Event()
    start = time.monotonic()
    with open(out_dir / "run.log", "wb") as log:
        proc = subprocess.Popen(cmd, cwd=root, env=env, stdout=log,
                                stderr=subprocess.STDOUT,
                                start_new_session=True)
        watcher = threading.Thread(target=sample_rss, args=(proc, stop, rss),
                                   daemon=True)
        watcher.start()
        try:
            proc.wait(timeout=gato + KILL_GRACE_S)
        except subprocess.TimeoutExpired:
            killed = 1
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
    rss["peak"] = max(rss.get("peak", 0.0), peak_rss_mb(proc.pid))
    stop.set()
    return (proc.returncode, killed, round(time.monotonic() - start, 2),
            round(rss.get("peak", 0.0), 1))


def done_pairs(results: Path) -> set:
    if not results.exists():
        return set()
    with results.open(newline="") as handle:
        return {(r["subject"], int(r["seed"])) for r in csv.DictReader(handle)}


def set_aside(out_dir: Path) -> Path:
    """Keep a cut-short run's directory under a new name."""
    k = 1
    while (spare := out_dir.with_name(f"{out_dir.name}.partial-{k}")).exists():
        k += 1
    out_dir.rename(spare)
    return spare


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--subjects", type=Path, required=True,
                    help="file of TLSF paths, one per line, relative to the "
                         "checkout")
    ap.add_argument("--out", type=Path, required=True,
                    help="directory for <subject>/seed-NN/ and the CSV")
    ap.add_argument("--seeds", type=int, nargs="+", required=True,
                    help="repeat indices this host runs")
    ap.add_argument("--gato", type=int, default=7200,
                    help="AuRUS's GA timeout in seconds (default: 7200)")
    ap.add_argument("--jobs", type=int, default=10,
                    help="AuRUS runs at once, one JVM each (default: 10)")
    ap.add_argument("--only-inputs-a", action="store_true",
                    help=f"pass {ONLY_INPUTS_FLAG}: generated assumptions "
                         f"name inputs only")
    ap.add_argument("--aurus-root", help=f"AuRUS checkout (default: "
                                         f"${ROOT_ENV})")
    ap.add_argument("--aurus-commit",
                    help="commit the checkout must report: " + "; ".join(
                        f"{k} ({v})" for k, v in KNOWN_COMMITS.items()))
    ap.add_argument("--spot-bin", type=Path,
                    help="directory put first on PATH so AuRUS finds Spot")
    ap.add_argument("--manifest", type=Path,
                    help="also write the manifest here, for campaign.py "
                         "status")
    ap.add_argument("--dry-run", action="store_true",
                    help="print the plan and run nothing")
    args = ap.parse_args(argv)

    try:
        if args.jobs < 1 or args.gato < 1:
            raise Refused("--jobs and --gato must be positive")
        root = aurus_root(args.aurus_root)
        commit, source = aurus_version(root)
        if args.aurus_commit and commit != args.aurus_commit:
            raise Refused(f"{root} reports commit {commit} ({source}), and "
                          f"the campaign declares {args.aurus_commit}")
        subjects = read_subjects(args.subjects, REPO)
        cache: dict = {}
        plan = []
        for name, path in subjects:
            rewrite, given = rewrite_decision(name, path, cache)
            plan.append({"subject": name, "path": str(path),
                         "rewrite": rewrite, "input": str(given)})
    except Refused as exc:
        print(f"aurus_campaign.py: {exc}", file=sys.stderr)
        return 2

    out = args.out if args.out.is_absolute() else REPO / args.out
    results = out / RESULTS_CSV
    seeds = sorted(set(args.seeds))
    flags = BASE_FLAGS + ([ONLY_INPUTS_FLAG] if args.only_inputs_a else [])
    done = done_pairs(results)
    # Seed-major, so a campaign stopped at a deadline leaves every subject at
    # the same depth.
    tasks = [(seed, p) for seed in seeds for p in plan
             if (p["subject"], seed) not in done]
    rewrites: dict = {}
    for p in plan:
        rewrites[p["rewrite"]] = rewrites.get(p["rewrite"], 0) + 1
    print(f"AuRUS {commit} at {root}\n  {len(plan)} subjects x {len(seeds)} "
          f"seeds; {len(tasks)} to run, "
          f"{len(plan) * len(seeds) - len(tasks)} done\n  rewrite: "
          + ", ".join(f"{n} {k}" for k, n in sorted(rewrites.items()))
          + f"\n  flags: {' '.join(flags)} -GATO={args.gato}", flush=True)
    if args.dry_run:
        return 0

    out.mkdir(parents=True, exist_ok=True)
    host = os.uname().nodename
    manifest = {
        "written_by": "scripts/aurus_campaign.py", "kind": "aurus",
        "hostname": host, "git": checkout_git(),
        "aurus_root": str(root), "aurus_commit": commit,
        "aurus_commit_from": source,
        "declared_commit": args.aurus_commit or "",
        "out": str(results), "subjects_file": str(args.subjects),
        "gato": args.gato, "kill_grace_s": KILL_GRACE_S, "jobs": args.jobs,
        "flags": flags, "seeds": seeds,
        "subjects": [{k: p[k] for k in ("subject", "rewrite", "input")}
                     for p in plan],
        "planned": len(plan) * len(seeds),
        "started": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
        "finished": None,
        "counts": {"planned": len(plan) * len(seeds), "to_run": len(tasks),
                   "done": 0},
    }
    paths = [out / f"{MANIFEST_STEM}-{host}.json"]
    if args.manifest:
        paths.append(args.manifest if args.manifest.is_absolute()
                     else REPO / args.manifest)

    def write_manifest() -> None:
        for path in paths:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(manifest, indent=2) + "\n")

    write_manifest()
    env = os.environ.copy()
    if args.spot_bin is not None:
        env["PATH"] = f"{args.spot_bin.resolve()}{os.pathsep}{env['PATH']}"
    lock = threading.Lock()
    failed, broken = [], []

    def execute(task) -> None:
        seed, p = task
        out_dir = out / p["subject"] / f"seed-{seed:02d}"
        if out_dir.exists():
            spare = set_aside(out_dir)
            with lock:
                print(f"  {p['subject']} seed {seed}: kept a cut-short run "
                      f"as {spare.name}", flush=True)
        code, killed, wall, rss = run_one(root, Path(p["input"]), out_dir,
                                          args.gato, env, flags)
        parsed = parse_out_txt(out_dir / "out.txt")
        errors = solver_errors(out_dir / "run.log")
        row = {"subject": p["subject"], "seed": seed, "aurus_commit": commit,
               "rewrite": p["rewrite"], "input": p["input"],
               "outcome": outcome(parsed, killed, code, errors),
               "n_solutions": parsed["n_solutions"],
               "aurus_time_s": parsed["aurus_time_s"], "wall_time_s": wall,
               "killed": killed, "exit_code": code, "peak_rss_mb": rss,
               "out_dir": str(out_dir.relative_to(out)),
               "settings": parsed["settings"]}
        with lock:
            header = not results.exists() or results.stat().st_size == 0
            with results.open("a", newline="") as handle:
                writer = csv.DictWriter(handle, fieldnames=FIELDS)
                if header:
                    writer.writeheader()
                writer.writerow(row)
            manifest["counts"]["done"] += 1
            write_manifest()
            if row["outcome"] in ("failed", "no-output"):
                failed.append(f"{p['subject']}/{seed}")
            if row["outcome"] == "solver-error":
                broken.append(f"{p['subject']}/{seed}")
            print(f"  [{manifest['counts']['done']}/{len(tasks)}] "
                  f"{p['subject']} seed {seed}: {row['outcome']} in {wall}s",
                  flush=True)

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        list(pool.map(execute, tasks))
    manifest["finished"] = dt.datetime.now().astimezone().isoformat(
        timespec="seconds")
    write_manifest()
    print(f"Done: {len(tasks)} runs; results in {results}")
    # A run that failed outright still has its row and its output kept; the
    # phase finishes, and the rows say which ones to look at.
    if failed:
        print(f"  {len(failed)} run(s) exited without output: "
              f"{', '.join(failed[:10])}")
    # A solver that does not run is the host's fault, not the subject's, and
    # every later run would read it the same way: fail the phase.
    if broken:
        print(f"  {len(broken)} run(s) had a solver fail to run (see their "
              f"run.log): {', '.join(broken[:10])}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
