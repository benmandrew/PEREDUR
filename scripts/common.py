"""Helpers that several scripts here share.

Each one had a copy in every script that used it. A difference between the
copies is a parameter here, so a caller states it.

Campaign archives vendor their scripts verbatim, so a script copied into
`experiments/<campaign>/scripts/` must take this file with it.
"""

import argparse
import datetime
import gzip
import json
import os
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

# run.json's `stopped_by` for a run SIGTERM stopped at the harness cap
# (src/repair/termination.hpp). Its manifest holds the counters only: no
# repairs, final front or final-gate fields. Readers count such a run as
# capped, as they do one with no run.json.
KILLED = "killed"


def finished(manifest) -> bool:
    """Whether `manifest`, a parsed run.json or None, is a finished run's:
    present, and not the stats-only manifest of a run killed at the cap."""
    return isinstance(manifest, dict) and manifest.get("stopped_by") != KILLED


def finished_manifest(run_dir: str | Path) -> dict | None:
    """A run directory's run.json when the run finished; None when it has
    none, or only the stats-only one of a run killed at the harness cap."""
    path = Path(run_dir) / "run.json"
    if not path.exists():
        return None
    manifest = json.loads(path.read_text())
    return manifest if finished(manifest) else None


def killed_manifest(run_dir: str | Path) -> dict | None:
    """A run directory's stats-only run.json, written when the harness killed
    the run at the cap; None when the run finished or left no run.json."""
    path = Path(run_dir) / "run.json"
    if not path.exists():
        return None
    manifest = json.loads(path.read_text())
    return None if finished(manifest) else manifest


# The pre-climb listing and the index under a run's accumulated/, as
# src/filter/streaming_maximal.hpp and the accumulator name them.
PRECLIMB_LISTING = "maximal-preclimb.tsv"
ACCUMULATED_INDEX = "index.tsv"


def reached_climb(run_dir: str | Path) -> bool:
    """Whether a run killed at the cap was killed in its output climb: it
    left a stats-only run.json and wrote its pre-climb listing. One killed
    in its search, or with no run.json, has no listing to read as the
    climb-free output."""
    return (killed_manifest(run_dir) is not None
            and (Path(run_dir) / "accumulated" / PRECLIMB_LISTING).exists())


def search_end_s(run_dir: str | Path) -> float | None:
    """When a run killed at the cap after its search ended that search, in
    seconds from the run's start; None when that cannot be read.

    A run killed in its output climb has a stats-only run.json, which keeps
    no split of its wall time. The output gate writes
    accumulated/maximal-preclimb.tsv when the search has ended and the
    stream has merged it, just before the climb starts
    (src/genetic/output_gate.cpp). So the file's modification time, less the
    run's start (finished_utc less wall_s, both from that run.json), is the
    point that a finished run's wall_s - climb.wall_s -
    finish_wait_post_climb_s marks. finished_utc is to the second, and so is
    the reading. rsync -a and shutil.copytree keep modification times, so a
    gathered or copied run reads as the original does.

    None when the run finished, wrote no run.json, holds no pre-climb listing
    (it was killed in its search), or the reading falls before the search's
    last index row or after the kill, as a copy that did not keep
    modification times would read."""
    manifest = killed_manifest(run_dir)
    listing = Path(run_dir) / "accumulated" / PRECLIMB_LISTING
    if manifest is None or not listing.exists():
        return None
    try:
        finished_at = datetime.datetime.strptime(
            manifest["finished_utc"], "%Y-%m-%dT%H:%M:%SZ").replace(
                tzinfo=datetime.timezone.utc).timestamp()
        start = finished_at - float(manifest["wall_s"])
        generations = int(manifest["generations_run"])
    except (KeyError, TypeError, ValueError):
        return None
    end = listing.stat().st_mtime - start
    last = 0.0
    index = Path(run_dir) / "accumulated" / ACCUMULATED_INDEX
    if index.exists():
        for line in index.read_text().splitlines():
            fields = line.split("\t")
            if len(fields) == 3 and fields[0] != "file" \
                    and int(fields[1]) <= generations:
                last = max(last, float(fields[2]))
    # A second's slack on each side, for finished_utc's truncation.
    if end < last - 1.0 or end > float(manifest["wall_s"]) + 1.0:
        return None
    return end


def write_manifest(path: str | Path, manifest: dict, *,
                   make_parents: bool = True) -> None:
    """Write `manifest` as JSON to `path` through a rename, so a reader never
    sees half of it. `make_parents` creates the directory first."""
    path = str(path)
    if make_parents:
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w") as handle:
        handle.write(json.dumps(manifest, indent=2) + "\n")
    os.replace(tmp, path)


def cmake_cache_entry(build: Path, name: str) -> str | None:
    """The value of `name` in `build`/CMakeCache.txt, or None when the build or
    the entry is absent. Tool paths are read this way rather than rebuilt from
    PEREDUR_THIRD_PARTY_DIR, since cmake/spot.cmake names its directory for
    the version it builds."""
    cache = Path(build) / "CMakeCache.txt"
    if not cache.exists():
        return None
    prefix = name + ":"
    for line in cache.read_text().splitlines():
        if line.startswith(prefix) and "=" in line:
            return line.split("=", 1)[1]
    return None


def git_field(*argv: str) -> str:
    """One line of git output about this checkout, or "?" when git fails."""
    try:
        proc = subprocess.run(["git", "-C", str(REPO_ROOT), *argv],
                              capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return "?"
    return proc.stdout.strip() or "?"


def load_nodes(members_dir: str, subject: str) -> list:
    """The pooled nodes of `subject`, one JSON object a line of
    `<members_dir>/<subject>.jsonl.gz` (scripts/pool_members.py)."""
    with gzip.open(os.path.join(members_dir, f"{subject}.jsonl.gz"),
                   "rt") as handle:
        return [json.loads(line) for line in handle if line.strip()]


def lean_output(args: argparse.Namespace, lean_file: str) -> str:
    """The output of `lean_file` in proofs/, from `args.lean_output` when
    given, else from `lake env lean --run`, which needs Lean."""
    if args.lean_output is not None:
        return args.lean_output.read_text()
    return subprocess.run(
        ["lake", "env", "lean", "--run", lean_file],
        cwd=REPO_ROOT / "proofs",
        capture_output=True,
        text=True,
        check=True,
        timeout=1800,
    ).stdout
