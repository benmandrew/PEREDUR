#!/usr/bin/env python3
"""Back up a live campaign's raw outputs, and close a finished one.

Usage:
    python scripts/archive_campaign.py backup experiments/<campaign> \\
        --from av2:projects/counter/experiments/results-x \\
        --from av2:projects/counter/experiments/results-x.csv --store /data/backups
    python scripts/archive_campaign.py backup --verify /data/backups/<campaign>/<stamp>
    python scripts/archive_campaign.py close experiments/<campaign> \\
        --collected experiments/results-x.csv --collected experiments/results-x \\
        [--plan PLAN.csv|dry-run.txt | --planned N] [--allow-mixed-commits] [--force]
    python scripts/archive_campaign.py close --check experiments/<campaign>

`backup` copies each source into a new dated snapshot under
`<store>/<campaign>/`, hard-linking every file unchanged since the previous
snapshot (`rsync -a --link-dest`), and writes `SHA256SUMS` in the snapshot. It
never touches an earlier snapshot, so it is safe to run from cron while the
campaign runs: a file half-written in one snapshot is whole in the next.

`close` vendors the scripts that ran the campaign at the commit its rows name,
records their blob shas, and writes `PROVENANCE.json` with `status: closed`,
the run window, row counts and plan coverage, the binary commit, the
declaration's sha and the SHA-256 of every untracked output. It leaves
`decision` null: a person writes it against the rule PLAN.md pre-registered. It
refuses a commit that neither `main` nor a `provenance/*` tag holds, and prints
the tag command instead of creating the tag.

Neither verb reaches a lab host except through rsync on a `host:path` source.
"""

from __future__ import annotations

import argparse
import ast
import csv
import datetime as dt
import fcntl
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import merge_experiments as merge

# tomllib arrived in Python 3.11, which the lab hosts have. tomli is the same
# parser under its old name, for a workstation still on 3.10.
try:
    import tomllib
except ModuleNotFoundError:
    import tomli as tomllib  # type: ignore[no-redef]

SUMS = "SHA256SUMS"
SNAPSHOT_META = "SNAPSHOT.json"
OUTPUT_SUMS = "OUTPUTS.sha256"
PROVENANCE = "PROVENANCE.json"
STAMP_RE = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{6}Z(-\d+)?$")
# rsync's own rule: a colon before any slash makes the source remote.
REMOTE_RE = re.compile(r"^([^/:]+):(.+)$")
# rsync exit 24: files vanished between listing and transfer, which a live
# campaign does all the time (a run directory renamed, a .part file replaced).
RSYNC_VANISHED = 24
DEFAULT_RSH = "ssh -o BatchMode=yes -o ConnectTimeout=20"

# Every campaign vendors these: the runner, the config writer, the merge and
# the tool that read the declaration.
BASE_SCRIPTS = ("arm_configs.py", "run_experiments.py", "merge_experiments.py",
                "campaign.py")
# The script each phase kind launches (campaign.py's *_CMD constants), plus the
# files those run by path rather than import. Imports are followed separately.
PHASE_SCRIPTS = {
    "run": ("run_experiments.py",),
    "fingerprint": ("fingerprint_members.py", "draw_black.py", "fpdraw.cpp"),
    "pool": ("pool_members.py",),
    "reduce": ("pooled_reduce.py",),
    # aurus_rewrite.py writes the aurus.tsv verdicts the phase reads.
    "aurus": ("aurus_campaign.py", "aurus_rewrite.py"),
    # An analysis phase names its own script, added by wanted_scripts.
    "analysis": (),
}
# Files an analysis script runs by path rather than imports.
ANALYSIS_EXTRAS = {
    "gr1_screen.py": ("gr1_vacuity.cpp",),
}

DECISION_NOTE = ("A person writes the decision against the decision rule "
                 "PLAN.md pre-registered. archive_campaign.py never writes one.")


class ArchiveError(Exception):
    pass


# ── Shared helpers ───────────────────────────────────────────────────────────

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def git(repo: Path, *args: str, check: bool = True) -> str:
    proc = subprocess.run(["git", "-C", str(repo), *args],
                          check=False, capture_output=True, text=True)
    if check and proc.returncode != 0:
        raise ArchiveError(f"git {' '.join(args)}: {proc.stderr.strip()}")
    return proc.stdout.strip() if proc.returncode == 0 else ""


def git_ok(repo: Path, *args: str) -> bool:
    return subprocess.run(["git", "-C", str(repo), *args],
                          check=False, capture_output=True).returncode == 0


def load_declaration(campaign_dir: Path) -> dict:
    path = campaign_dir / "campaign.toml"
    if not path.is_file():
        raise ArchiveError(f"{path}: no campaign.toml; is this a campaign "
                           f"directory?")
    with open(path, "rb") as fh:
        decl = tomllib.load(fh)
    if not isinstance(decl.get("name"), str):
        raise ArchiveError(f"{path}: no name")
    return decl


def format_seeds(seeds) -> str:
    """0,1,2,5 -> '0-2,5'."""
    out, run = [], []
    for s in sorted(set(seeds)):
        if run and s == run[-1] + 1:
            run.append(s)
            continue
        if run:
            out.append(f"{run[0]}-{run[-1]}" if len(run) > 1 else str(run[0]))
        run = [s]
    if run:
        out.append(f"{run[0]}-{run[-1]}" if len(run) > 1 else str(run[0]))
    return ",".join(out)


def read_sums(path: Path) -> dict:
    """{relative path: sha256} from a sha256sum-format file."""
    sums = {}
    for line in path.read_text().splitlines():
        if not line.strip():
            continue
        digest, _, name = line.partition("  ")
        sums[name] = digest
    return sums


def write_sums(path: Path, sums: dict) -> None:
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text("".join(f"{sums[k]}  {k}\n" for k in sorted(sums)))
    os.replace(tmp, path)


# ── backup ───────────────────────────────────────────────────────────────────

def parse_source(text: str) -> dict:
    """A --from argument: {'source', 'host', 'path', 'label'}.

    The snapshot holds it at <host or 'local'>/<basename>, so the hosts never
    collide and one host may give several sources.
    """
    m = REMOTE_RE.match(text)
    host, path = (m.group(1), m.group(2)) if m else (None, text)
    path = path.rstrip("/") or "/"
    base = os.path.basename(path)
    if not base or base in (".", ".."):
        raise ArchiveError(f"--from {text}: name a file or directory, not "
                           f"'{path}'")
    if host is None:
        path = str(Path(path).resolve())
    return {"source": text, "host": host, "path": path,
            "rsync_src": f"{host}:{path}" if host else path,
            "group": host or "local", "label": f"{host or 'local'}/{base}"}


def completed_snapshots(root: Path) -> list:
    if not root.is_dir():
        return []
    return sorted(p for p in root.iterdir()
                  if p.is_dir() and STAMP_RE.match(p.name)
                  and (p / SUMS).is_file())


def new_stamp(root: Path) -> str:
    stamp = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H%M%SZ")
    name, n = stamp, 1
    while (root / name).exists() or (root / (name + ".partial")).exists():
        name = f"{stamp}-{n}"
        n += 1
    return name


def snapshot_sums(snap: Path, previous: list) -> dict:
    """SHA-256 of every file in the snapshot, reusing a previous snapshot's sum
    for a file hard-linked to it (unchanged, so the same bytes)."""
    old = [(p, read_sums(p / SUMS)) for p in reversed(previous)]
    sums = {}
    for dirpath, _, files in os.walk(snap):
        for f in files:
            full = Path(dirpath) / f
            rel = full.relative_to(snap).as_posix()
            if rel in (SUMS, SNAPSHOT_META):
                continue
            st = full.stat()
            for prev, prev_sums in old:
                if rel in prev_sums:
                    try:
                        pst = (prev / rel).stat()
                    except FileNotFoundError:
                        continue
                    if (pst.st_ino, pst.st_dev) == (st.st_ino, st.st_dev):
                        sums[rel] = prev_sums[rel]
                    break
            if rel not in sums:
                sums[rel] = sha256_file(full)
    return sums


def cmd_backup(args) -> int:
    if args.verify:
        return verify_snapshot(Path(args.verify))
    if not args.campaign_dir or not args.sources or not args.store:
        raise ArchiveError("backup needs <campaign-dir>, --from and --store "
                           "(or --verify <snapshot>)")
    name = load_declaration(Path(args.campaign_dir))["name"]
    sources = [parse_source(s) for s in args.sources]
    labels = Counter(s["label"] for s in sources)
    clash = [label for label, n in labels.items() if n > 1]
    if clash:
        raise ArchiveError(f"two sources would land at {', '.join(clash)} in "
                           f"the snapshot; give each a distinct basename")
    root = Path(args.store).resolve() / name
    root.mkdir(parents=True, exist_ok=True)
    lock = open(root / ".lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print(f"backup: another backup of {name} holds {root}/.lock; "
              f"leaving this round to it")
        return 0
    # A .partial directory is a backup that died before its sums: never a
    # snapshot, never a --link-dest base.
    for stale in root.glob("*.partial"):
        shutil.rmtree(stale)
    previous = completed_snapshots(root)
    stamp = new_stamp(root)
    work = root / (stamp + ".partial")
    work.mkdir()
    started = dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")
    results = []
    for src in sources:
        dest = work / src["group"]
        dest.mkdir(exist_ok=True)
        cmd = ["rsync", "-a", "-e", args.rsh]
        base = next((p for p in reversed(previous)
                     if (p / src["group"]).is_dir()), None)
        if base is not None:
            cmd.append(f"--link-dest={base / src['group']}")
        cmd += [src["rsync_src"], f"{dest}/"]
        proc = subprocess.run(cmd, check=False, capture_output=True,
                              text=True)
        ok = proc.returncode in (0, RSYNC_VANISHED)
        tail = [ln for ln in proc.stderr.splitlines() if ln.strip()]
        results.append({"source": src["source"], "label": src["label"],
                        "link_dest": base.name if base else None,
                        "rsync_exit": proc.returncode, "ok": ok,
                        "error": None if ok else (tail[-1] if tail else "")})
        state = "ok" if ok else f"FAILED (rsync exit {proc.returncode})"
        if proc.returncode == RSYNC_VANISHED:
            state = "ok (some files vanished mid-transfer)"
        print(f"  {src['source']} -> {src['label']}: {state}")
        if not ok and tail:
            print(f"    {tail[-1]}")
    if not any(r["ok"] for r in results):
        shutil.rmtree(work)
        print(f"backup: every source failed; no snapshot of {name} written")
        return 1
    sums = snapshot_sums(work, previous)
    meta = {"campaign": name, "started": started,
            "finished": dt.datetime.now(dt.timezone.utc).isoformat(
                timespec="seconds"),
            "previous": previous[-1].name if previous else None,
            "files": len(sums), "sources": results}
    (work / SNAPSHOT_META).write_text(json.dumps(meta, indent=2) + "\n")
    # The sums file is written last: a snapshot without one is incomplete.
    write_sums(work / SUMS, sums)
    final = root / stamp
    os.rename(work, final)
    failed = [r for r in results if not r["ok"]]
    print(f"backup: {final} ({len(sums)} files"
          + (f", {len(failed)} source(s) FAILED" if failed else "") + ")")
    return 1 if failed else 0


def verify_snapshot(snap: Path) -> int:
    sums_path = snap / SUMS
    if not sums_path.is_file():
        print(f"verify: {sums_path} missing; not a completed snapshot")
        return 1
    sums = read_sums(sums_path)
    problems = []
    seen = set()
    for dirpath, _, files in os.walk(snap):
        for f in files:
            rel = (Path(dirpath) / f).relative_to(snap).as_posix()
            if rel in (SUMS, SNAPSHOT_META):
                continue
            seen.add(rel)
            if rel not in sums:
                problems.append(f"UNLISTED {rel}")
            elif sha256_file(snap / rel) != sums[rel]:
                problems.append(f"MISMATCH {rel}")
    problems += [f"MISSING {rel}" for rel in sorted(set(sums) - seen)]
    for p in problems:
        print(p)
    print(f"verify: {snap}: {len(sums)} listed, "
          + (f"{len(problems)} problem(s)" if problems else "all match"))
    return 1 if problems else 0


# ── close: reading the collected outputs ─────────────────────────────────────

def walk_files(paths: list) -> list:
    out = []
    for p in paths:
        if p.is_file():
            out.append(p)
        elif p.is_dir():
            out += sorted(Path(d) / f for d, _, fs in os.walk(p) for f in fs)
        else:
            raise ArchiveError(f"--collected {p}: no such file or directory")
    return out


def read_json(path: Path):
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return None


def is_results_csv(path: Path) -> bool:
    if path.suffix != ".csv":
        return False
    with open(path, newline="") as fh:
        header = next(csv.reader(fh), [])
    return {"spec", "seed", "commit", "dirty", "sweep"} <= set(header)


def parse_stamp(text) -> dt.datetime | None:
    if not isinstance(text, str) or not text:
        return None
    for fmt in ("%Y-%m-%dT%H:%M:%S%z", "%Y-%m-%dT%H:%M:%SZ"):
        try:
            stamp = dt.datetime.strptime(text, fmt)
        except ValueError:
            continue
        if stamp.tzinfo is None:
            stamp = stamp.replace(tzinfo=dt.timezone.utc)
        return stamp.astimezone(dt.timezone.utc)
    return None


def iso(stamp: dt.datetime) -> str:
    return stamp.strftime("%Y-%m-%dT%H:%M:%SZ")


def truthy_dirty(value) -> bool:
    return value in (True, 1, "1", "true")


def gather(files: list) -> dict:
    """Sort the collected files into results CSVs, launch manifests, run.json
    manifests and run logs."""
    found = {"csvs": [], "manifests": [], "runs": [], "logs": []}
    for f in files:
        if f.name == "run.json":
            data = read_json(f)
            if isinstance(data, dict):
                found["runs"].append((f, data))
        elif f.name == "run.log":
            found["logs"].append(f)
        elif f.suffix == ".json" and "-manifest-" in f.name:
            data = read_json(f)
            if isinstance(data, dict) and "binaries" in data \
                    and "sweep" in data:
                found["manifests"].append((f, data))
        elif is_results_csv(f):
            found["csvs"].append(f)
    return found


def run_window(found: dict) -> dict:
    starts, ends = [], []
    for path, m in found["manifests"]:
        s = parse_stamp(m.get("started"))
        if s:
            starts.append((s, f"started in {path.name}"))
    for path, r in found["runs"]:
        end = parse_stamp(r.get("finished_utc"))
        if end is None:
            continue
        ends.append((end, f"finished_utc of {path.parent.name}/run.json"))
        wall = r.get("wall_s")
        if isinstance(wall, (int, float)):
            starts.append((end - dt.timedelta(seconds=wall),
                           (f"finished_utc - wall_s of "
                            f"{path.parent.name}/run.json")))
    if not ends:
        for log in found["logs"]:
            end = dt.datetime.fromtimestamp(log.stat().st_mtime,
                                            dt.timezone.utc)
            ends.append((end, f"mtime of {log.parent.name}/run.log"))
    window: dict = {"started": None, "finished": None}
    if starts:
        s = min(starts)
        window["started"], window["started_source"] = iso(s[0]), s[1]
    if ends:
        e = max(ends)
        window["finished"], window["finished_source"] = iso(e[0]), e[1]
    return window


class Commits:
    """Resolves abbreviated shas against the repository, once each."""

    def __init__(self, repo: Path):
        self.repo = repo
        self.cache: dict = {}

    def full(self, sha: str) -> str | None:
        if sha not in self.cache:
            out = git(self.repo, "rev-parse", "--verify", "--quiet",
                      f"{sha}^{{commit}}", check=False) \
                if re.fullmatch(r"[0-9a-f]{4,40}", sha or "") else ""
            self.cache[sha] = out or None
        return self.cache[sha]


def binary_commits(found: dict, commits: Commits) -> dict:
    """{full sha or raw value: {'rows', 'dirty_rows', 'sources'}} across the
    CSV rows, run.json manifests and launch manifests."""
    table: dict = defaultdict(lambda: {"rows": 0, "dirty_rows": 0,
                                       "run_manifests": 0,
                                       "launch_manifests": 0})

    def entry(sha):
        return table[commits.full(sha) or f"unresolved:{sha or '(blank)'}"]

    for path in found["csvs"]:
        _, rows = merge.read_rows(path)
        for row in rows:
            e = entry(row.get("commit", ""))
            e["rows"] += 1
            e["dirty_rows"] += truthy_dirty(row.get("dirty"))
    for _, r in found["runs"]:
        e = entry(r.get("commit", ""))
        e["run_manifests"] += 1
        e["dirty_rows"] += truthy_dirty(r.get("dirty"))
    for _, m in found["manifests"]:
        for b in (m.get("binaries") or {}).values():
            e = entry(b.get("commit", ""))
            e["launch_manifests"] += 1
            e["dirty_rows"] += truthy_dirty(b.get("dirty"))
    return dict(table)


# ── close: coverage against the plan ─────────────────────────────────────────

PLAN_LINE = re.compile(r"^\s+(\S+)/sweep_([^_\s]+)_(\S+)\s+spec=(\S+)\s+"
                       r"seed=(\d+)")


PLAN_CSV_FACTORS = ("selection", "weakening", "metric", "repair_mode")


def parse_plan(text: str) -> list:
    """A plan -> [(factors, sweep, level, spec, seed)], one per planned result
    row (an aliased row is a row).

    Reads either the `<stem>-plan-<host>.csv` a launch writes beside its
    manifest or `run_experiments.py --dry-run` output. The plan CSV names
    every factor, so its rows match on all four.
    """
    if text.startswith("sweep,level_name,"):
        rows = csv.DictReader(io.StringIO(text))
        return list(dict.fromkeys(
            (tuple(r[c] for c in PLAN_CSV_FACTORS), r["sweep"],
             r["level_name"], r["spec"], int(r["seed"])) for r in rows))
    plan = []
    for line in text.splitlines():
        m = PLAN_LINE.match(line)
        if m:
            factors = tuple(m.group(1).split("/"))
            plan.append((factors, m.group(2), m.group(3), m.group(4),
                         int(m.group(5))))
    return plan


def row_matches_plan(row: dict, item: tuple) -> bool:
    factors, sweep, level, spec, seed = item
    if (row.get("sweep"), row.get("level_name"), row.get("spec")) != \
            (sweep, level, spec) or int(row.get("seed", -1)) != seed:
        return False
    values = {row.get("selection"), row.get("weakening"), row.get("metric"),
              row.get("repair_mode")}
    return all(f in values for f in factors)


FACTOR_COLUMNS = ("selection", "weakening", "metric", "repair_mode")


def coverage(path: Path, profile: str | None, plan: list | None,
             planned: int | None) -> dict:
    _, rows = merge.read_rows(path)
    keys = Counter(merge.key_of(r) for r in rows)
    varying = [c for c in FACTOR_COLUMNS
               if len({r.get(c, "") for r in rows}) > 1]
    cells: dict = defaultdict(lambda: defaultdict(list))
    for r in rows:
        arm = "/".join([*(r.get(c, "") for c in varying),
                        f"sweep_{r.get('sweep')}_{r.get('level_name')}"])
        cells[arm][r.get("spec", "")].append(int(r.get("seed", -1)))
    out: dict = {
        "profile": profile,
        "rows": len(rows),
        "distinct_keys": len(keys),
        "duplicate_keys": sum(1 for n in keys.values() if n > 1),
        "tooling_error_rows": sum(1 for r in rows
                                  if r.get("tooling_error") == "1"),
        "arm_is": "/".join([*varying, "sweep_<sweep>_<level_name>"]),
        "cells": {arm: {spec: {"rows": len(seeds),
                               "seeds": format_seeds(seeds)}
                        for spec, seeds in sorted(specs.items())}
                  for arm, specs in sorted(cells.items())},
    }
    if plan is not None:
        index: dict = defaultdict(list)
        for r in rows:
            index[(r.get("sweep"), r.get("level_name"), r.get("spec"),
                   int(r.get("seed", -1)))].append(r)
        missing = [item for item in plan
                   if not any(row_matches_plan(r, item)
                              for r in index[item[1:]])]
        out["planned"] = len(plan)
        out["planned_from"] = "run_experiments.py --dry-run output (--plan)"
        out["missing"] = len(missing)
        out["missing_first"] = [
            f"{'/'.join(f)}/sweep_{s}_{lv} spec={sp} seed={sd}"
            for f, s, lv, sp, sd in missing[:20]]
        by_cell: dict = defaultdict(list)
        for item in plan:
            by_cell[item[1:]].append(item)
        out["unplanned_rows"] = sum(
            1 for r in rows
            if not any(row_matches_plan(r, item) for item in by_cell[
                (r.get("sweep"), r.get("level_name"), r.get("spec"),
                 int(r.get("seed", -1)))]))
    elif planned is not None:
        out["planned"] = planned
        out["planned_from"] = "--planned"
        out["missing"] = max(planned - len(keys), 0)
    else:
        out["planned"] = None
        out["planned_from"] = "not given (neither --plan nor --planned)"
    return out


def parse_plan_args(values: list, csv_names: list) -> dict:
    """[CSV=]VALUE arguments -> {csv name: [value, ...]}. A bare value needs
    exactly one results CSV."""
    out: dict = defaultdict(list)
    for v in values or []:
        name, sep, value = v.partition("=")
        if not sep:
            name, value = None, v
        if name is None:
            if len(csv_names) != 1:
                raise ArchiveError(f"{v}: several results CSVs were "
                                   f"collected; write it as <csv name>=...")
            name = csv_names[0]
        if name not in csv_names:
            raise ArchiveError(f"{v}: no collected results CSV is named "
                               f"{name}")
        out[name].append(value)
    return out


# ── close: vendoring ─────────────────────────────────────────────────────────

def phase_kinds(decl: dict) -> list:
    return [(p.get("name") or p.get("profile") or f"phase{i}",
             p.get("kind", "run"))
            for i, p in enumerate(decl.get("phases") or [])]


def wanted_scripts(decl: dict) -> list:
    names = list(BASE_SCRIPTS)
    for _, kind in phase_kinds(decl):
        if kind not in PHASE_SCRIPTS:
            raise ArchiveError(f"campaign.toml: unknown phase kind {kind!r}")
        names += PHASE_SCRIPTS[kind]
    for p in decl.get("phases") or []:
        if p.get("kind") == "analysis" and p.get("script"):
            name = Path(p["script"]).name
            names += [name, *ANALYSIS_EXTRAS.get(name, ())]
    return list(dict.fromkeys(names))


def local_imports(source: str, available: set) -> set:
    """Modules imported by `source` that are files in scripts/."""
    try:
        tree = ast.parse(source)
    except SyntaxError:
        return set()
    names = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names |= {a.name.split(".")[0] for a in node.names}
        elif isinstance(node, ast.ImportFrom) and node.module \
                and not node.level:
            names.add(node.module.split(".")[0])
    return {f"{n}.py" for n in names} & available


def scripts_at(repo: Path, commit: str, wanted: list) -> dict:
    """{file name: (blob sha, bytes)} for the wanted scripts and every
    scripts/ module they import, as they stood at `commit`."""
    listing = git(repo, "ls-tree", f"{commit}:scripts")
    available = {line.split("\t", 1)[1]: line.split()[2]
                 for line in listing.splitlines() if "\t" in line}
    missing = [w for w in wanted if w not in available]
    if missing:
        raise ArchiveError(f"scripts/{', scripts/'.join(missing)} not at "
                           f"{commit[:9]}")
    out: dict = {}
    todo = list(wanted)
    while todo:
        name = todo.pop(0)
        if name in out:
            continue
        data = subprocess.run(["git", "-C", str(repo), "cat-file", "blob",
                               available[name]],
                              capture_output=True, check=True).stdout
        out[name] = (available[name], data)
        if name.endswith(".py"):
            todo += sorted(local_imports(data.decode(errors="replace"),
                                         set(available)) - set(out))
    return out


# ── close: outputs and reachability ──────────────────────────────────────────

def display_path(path: Path, repo: Path) -> str:
    path = path.resolve()
    try:
        return path.relative_to(repo).as_posix()
    except ValueError:
        return str(path)


def untracked_in(campaign_dir: Path, repo: Path) -> list:
    """Ignored, untracked files of the campaign directory: its large outputs.
    PROVENANCE.json, the declaration and the vendored scripts are tracked or
    about to be, so they are not outputs."""
    out = git(repo, "ls-files", "--others", "--ignored", "--exclude-standard",
              "-z", "--", display_path(campaign_dir, repo))
    skip = {PROVENANCE, OUTPUT_SUMS, "campaign.toml", "PLAN.md"}
    files = []
    for rel in filter(None, out.split("\0")):
        p = repo / rel
        inner = p.relative_to(campaign_dir.resolve())
        if inner.as_posix() in skip or inner.parts[0] == "scripts":
            continue
        files.append(p)
    return files


def holding(repo: Path, sha: str, main: str) -> dict:
    tags = git(repo, "tag", "--contains", sha, "-l", "provenance/*",
               check=False).split()
    return {"reachable_from_main": git_ok(repo, "merge-base",
                                          "--is-ancestor", sha, main),
            "held_by_tags": tags}


def tag_commands(repo: Path, name: str, loose: list) -> list:
    """The `git tag` lines that would hold every loose commit: one tag on a
    commit that contains the rest if there is one, else one per commit."""
    tip = next((t for t in loose
                if all(git_ok(repo, "merge-base", "--is-ancestor", o, t)
                       for o in loose)), None)
    msg = (f"Hold the commits {name}'s PROVENANCE.json records "
           f"(scripts/archive_campaign.py close)")
    if tip:
        return [f"git tag -a provenance/{name} {tip} -m '{msg}'"]
    return [f"git tag -a provenance/{name}-{s[:7]} {s} -m '{msg}'"
            for s in loose]


def main_ref(repo: Path, wanted: str) -> str:
    for ref in (wanted, f"origin/{wanted}"):
        if git_ok(repo, "rev-parse", "--verify", "--quiet", ref):
            return ref
    raise ArchiveError(f"neither {wanted} nor origin/{wanted} exists")


# ── close ────────────────────────────────────────────────────────────────────

def cmd_close(args) -> int:
    campaign_dir = Path(args.campaign_dir).resolve()
    decl = load_declaration(campaign_dir)
    name = decl["name"]
    repo = Path(git(campaign_dir, "rev-parse", "--show-toplevel"))
    main = main_ref(repo, args.main)
    if args.check:
        return check_archive(campaign_dir, repo, main, args.no_outputs)
    if not args.collected:
        raise ArchiveError("close needs at least one --collected")

    prov_path = campaign_dir / PROVENANCE
    existing = read_json(prov_path) if prov_path.exists() else None
    if prov_path.exists() and not isinstance(existing, dict):
        raise ArchiveError(f"{prov_path} is not a JSON object; fix it by hand")
    if existing and existing.get("status") == "closed" and not args.force:
        raise ArchiveError(f"{prov_path} is already closed; --force rewrites "
                           f"its generated fields and keeps the rest")

    collected = [Path(c).resolve() for c in args.collected]
    files = walk_files(collected)
    found = gather(files)
    if not found["csvs"]:
        raise ArchiveError("no results CSV (a header with spec, seed, sweep, "
                           "commit and dirty) among the collected files")
    commits = Commits(repo)

    # Which binary made the rows.
    table = binary_commits(found, commits)
    unresolved = [k for k in table if k.startswith("unresolved:")]
    dirty = {k: v["dirty_rows"] for k, v in table.items() if v["dirty_rows"]}
    if len(table) > 1 or dirty or unresolved:
        lines = [f"  {k[:12] if not k.startswith('unresolved:') else k}: "
                 f"{v['rows']} rows, {v['run_manifests']} run.json, "
                 f"{v['launch_manifests']} launch-manifest binaries, "
                 f"{v['dirty_rows']} dirty" for k, v in table.items()]
        print("The collected outputs name these binary commits:")
        print("\n".join(lines))
        if not args.allow_mixed_commits:
            raise ArchiveError("more than one commit, a dirty build or an "
                               "unknown commit; --allow-mixed-commits records "
                               "them all and vendors from the commit with "
                               "the most rows")
    resolved = {k: v for k, v in table.items()
                if not k.startswith("unresolved:")}
    if not resolved:
        raise ArchiveError("no collected commit resolves in this repository; "
                           "fetch the campaign branch or its provenance tag")
    vendor_commit = max(resolved, key=lambda k: (resolved[k]["rows"],
                                                 resolved[k]["run_manifests"]))

    profile_heads = sorted({commits.full(m["git"].get("head", "")) or
                            m["git"].get("head", "")
                            for _, m in found["manifests"]
                            if isinstance(m.get("git"), dict)})
    recorded = sorted(set(resolved) | {h for h in profile_heads
                                       if commits.full(h)})

    # Every recorded commit must survive git gc.
    reach = {sha: holding(repo, sha, main) for sha in recorded}
    loose = [s for s, r in reach.items()
             if not r["reachable_from_main"] and not r["held_by_tags"]]
    if loose:
        print(f"Neither {main} nor a provenance/* tag holds "
              f"{', '.join(s[:9] for s in loose)}. Cut the tag, push it, and "
              f"run close again:")
        commands = tag_commands(repo, name, loose)
        for c in commands:
            print(f"  {c}")
        print(f"  git push origin {' '.join(c.split()[3] for c in commands)}")
        return 1

    # The scripts, checked against anything already vendored.
    scripts = scripts_at(repo, vendor_commit, wanted_scripts(decl))
    vend_dir = campaign_dir / "scripts"
    for fname, (blob, data) in scripts.items():
        target = vend_dir / fname
        if target.exists() and target.read_bytes() != data and not args.force:
            raise ArchiveError(f"{target} exists and differs from "
                               f"scripts/{fname} at {vendor_commit[:9]}; "
                               f"--force replaces it")

    # Coverage per results CSV.
    csv_names = [p.name for p in found["csvs"]]
    if len(set(csv_names)) != len(csv_names):
        raise ArchiveError("two collected results CSVs share a name; collect "
                           "one merged CSV per profile")
    # One plan file per host and launch. A relaunch after a reassignment
    # plans some rows on two hosts, so the union drops repeats.
    plans = {k: list(dict.fromkeys(item for f in v
                                   for item in parse_plan(Path(f).read_text())))
             for k, v in parse_plan_args(args.plan, csv_names).items()}
    planned = {k: sum(int(n) for n in v)
               for k, v in parse_plan_args(args.planned, csv_names).items()}
    profiles = {}
    for _, m in found["manifests"]:
        csv_name = Path(str(m["sweep"].get("results_csv", ""))).name
        profiles.setdefault(csv_name, m.get("profile"))
    results = {p.name: {"path": display_path(p, repo),
                        **coverage(p, profiles.get(p.name),
                                   plans.get(p.name), planned.get(p.name))}
               for p in found["csvs"]}

    # Every output, summed.
    output_files = sorted({f.resolve() for f in files}
                          | set(untracked_in(campaign_dir, repo)))
    output_files = [f for f in output_files
                    if f.parent != vend_dir and f != prov_path
                    and f != campaign_dir / OUTPUT_SUMS]
    sums = {}
    for f in output_files:
        sums[display_path(f, repo)] = sha256_file(f)
    individual = [f for f in output_files
                  if f.parent in collected or f in collected
                  or campaign_dir in f.parents]
    trees = []
    for c in collected:
        if c.is_dir():
            inside = [f for f in output_files if c in f.parents]
            listing = "".join(f"{sums[k]}  {k}\n" for k in
                              sorted(display_path(f, repo) for f in inside))
            trees.append({"path": display_path(c, repo), "files": len(inside),
                          "bytes": sum(f.stat().st_size for f in inside),
                          "sha256_of_sums": hashlib.sha256(
                              listing.encode()).hexdigest()})

    # Nothing has been written yet: write it all.
    vend_dir.mkdir(exist_ok=True)
    for fname, (blob, data) in scripts.items():
        (vend_dir / fname).write_bytes(data)
        got = git(repo, "hash-object", str(vend_dir / fname))
        if got != blob:
            raise ArchiveError(f"{vend_dir / fname}: hash-object {got} is "
                               f"not the blob {blob}")
    write_sums(campaign_dir / OUTPUT_SUMS, sums)

    window = run_window(found)
    toml_path = campaign_dir / "campaign.toml"
    generated = {
        "campaign": name,
        "status": "closed",
        "attribution": "recorded",
        "generated_on": dt.date.today().isoformat(),
        "generated_by": "scripts/archive_campaign.py close",
        "decision": None,
        "decision_note": DECISION_NOTE,
        "campaign_toml": {"path": "campaign.toml",
                          "sha256": sha256_file(toml_path),
                          "git_blob": git(repo, "hash-object",
                                          str(toml_path))},
        "phases": [{"name": n, "kind": k} for n, k in phase_kinds(decl)],
        "run_window": {**window,
                       "note": "UTC. Start: the earliest launch manifest's "
                               "started or run.json finished_utc - wall_s; "
                               "finish: the latest run.json finished_utc "
                               "(run.log mtimes where no run.json exists)."},
        "binary_commit": {
            "sha": vendor_commit, "short": vendor_commit[:7],
            "dirty": ("0 on every row and manifest" if not dirty
                      else f"dirty on {sum(dirty.values())} rows/manifests"),
            "commits": {k: v for k, v in table.items()},
            "source": "the commit and dirty columns of the results CSVs, "
                      "every run.json and the binaries block of every launch "
                      "manifest",
        },
        "profile_commit": {
            "heads": profile_heads,
            "branch": sorted({m["git"].get("branch") for _, m in
                              found["manifests"]
                              if isinstance(m.get("git"), dict)}
                             - {None}),
            "source": "git.head of the launch manifests",
        },
        "reachability": {"main_ref": main, "commits": reach},
        "results": results,
        "vendored_scripts": {
            "commit": vendor_commit,
            "files": {f: blob for f, (blob, _) in sorted(scripts.items())},
            "check": "git hash-object on each copy equals git rev-parse "
                     "<commit>:scripts/<file>; close --check does both",
        },
        "untracked_outputs": {
            "note": "Untracked under docs/dev/campaigns.md \"Large outputs\". "
                    "Paths are relative to the repository root unless "
                    "absolute. OUTPUTS.sha256 beside this file lists every "
                    "output file; each tree's sha256_of_sums is the SHA-256 "
                    "of its lines of that file.",
            "recipe": "sha256sum <path>",
            "sums_file": {"path": OUTPUT_SUMS,
                          "sha256": sha256_file(campaign_dir / OUTPUT_SUMS),
                          "files": len(sums)},
            "files": [{"path": display_path(f, repo),
                       "sha256": sums[display_path(f, repo)],
                       "bytes": f.stat().st_size} for f in individual],
            "trees": trees,
        },
    }
    merged = dict(existing or {})
    for key, value in generated.items():
        # A decision a person wrote survives a --force rewrite.
        if key in ("decision", "decision_note") and merged.get("decision"):
            continue
        merged[key] = value
    merged["status"] = "closed"
    prov_path.write_text(json.dumps(merged, indent=2) + "\n")

    print(f"close: {prov_path}")
    print(f"  vendored {len(scripts)} scripts at {vendor_commit[:9]} into "
          f"{display_path(vend_dir, repo)}/")
    for csv_name, r in results.items():
        cov = (f", {r['missing']} of {r['planned']} planned missing"
               if r.get("planned") is not None else ", no plan given")
        print(f"  {csv_name}: {r['rows']} rows, {r['distinct_keys']} keys"
              f"{cov}")
    print(f"  {len(sums)} output files summed into {OUTPUT_SUMS}")
    print("  decision: null. Write it against PLAN.md's decision rule; add "
          "any maximality_pass block and hand-written context, then commit "
          "PROVENANCE.json, campaign.toml and scripts/.")
    return 0


def check_archive(campaign_dir: Path, repo: Path, main: str,
                  no_outputs: bool) -> int:
    prov = read_json(campaign_dir / PROVENANCE)
    problems = []
    if not isinstance(prov, dict):
        print(f"check: no readable {campaign_dir / PROVENANCE}")
        return 1
    if prov.get("status") != "closed":
        problems.append(f"status is {prov.get('status')!r}, not closed")
    vend = prov.get("vendored_scripts") or {}
    commit = vend.get("commit")
    if commit and not git_ok(repo, "cat-file", "-e", f"{commit}^{{commit}}"):
        problems.append(f"vendored commit {commit} is not in this repository")
        commit = None
    for fname, blob in (vend.get("files") or {}).items():
        copy = campaign_dir / "scripts" / fname
        if not copy.is_file():
            problems.append(f"MISSING scripts/{fname}")
            continue
        got = git(repo, "hash-object", str(copy))
        if got != blob:
            problems.append(f"MISMATCH scripts/{fname}: {got} != {blob}")
        if commit:
            at = git(repo, "rev-parse", f"{commit}:scripts/{fname}",
                     check=False)
            if at != blob:
                problems.append(f"scripts/{fname} at {commit[:9]} is {at}, "
                                f"not the recorded {blob}")
    toml = prov.get("campaign_toml") or {}
    if toml.get("sha256") and \
            sha256_file(campaign_dir / "campaign.toml") != toml["sha256"]:
        problems.append("campaign.toml differs from its recorded sha256")
    reach = (prov.get("reachability") or {}).get("commits") or {}
    for sha in reach:
        if not git_ok(repo, "cat-file", "-e", f"{sha}^{{commit}}"):
            problems.append(f"recorded commit {sha} is not in this repository")
            continue
        h = holding(repo, sha, main)
        if not h["reachable_from_main"] and not h["held_by_tags"]:
            problems.append(f"neither {main} nor a provenance/* tag holds "
                            f"{sha}")
    n_checked = 0
    if not no_outputs:
        outputs = prov.get("untracked_outputs") or {}

        def resolve(p: str) -> Path:
            return Path(p) if p.startswith("/") else repo / p

        for entry in outputs.get("files") or []:
            p = resolve(entry["path"])
            if not p.is_file():
                problems.append(f"MISSING {entry['path']}")
            elif sha256_file(p) != entry["sha256"]:
                problems.append(f"MISMATCH {entry['path']}")
        sums_entry = outputs.get("sums_file")
        if sums_entry:
            sums_path = campaign_dir / sums_entry["path"]
            if not sums_path.is_file():
                problems.append(f"MISSING {sums_entry['path']}")
            elif sha256_file(sums_path) != sums_entry["sha256"]:
                problems.append(f"MISMATCH {sums_entry['path']}")
            else:
                for rel, digest in read_sums(sums_path).items():
                    p = resolve(rel)
                    n_checked += 1
                    if not p.is_file():
                        problems.append(f"MISSING {rel}")
                    elif sha256_file(p) != digest:
                        problems.append(f"MISMATCH {rel}")
    for p in problems:
        print(p)
    print(f"check: {campaign_dir.name}: "
          f"{len(vend.get('files') or {})} vendored scripts, "
          f"{len(reach)} commits, "
          + ("outputs skipped" if no_outputs else f"{n_checked} outputs")
          + (f"; {len(problems)} problem(s)" if problems else "; all match"))
    return 1 if problems else 0


# ── CLI ──────────────────────────────────────────────────────────────────────

def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="verb", required=True)

    b = sub.add_parser("backup", help="snapshot a campaign's raw outputs")
    b.add_argument("campaign_dir", nargs="?",
                   help="experiments/<campaign>, holding campaign.toml")
    b.add_argument("--from", dest="sources", action="append", metavar="SRC",
                   help="a local path or host:path to copy; repeatable")
    b.add_argument("--store", help="the backup root; snapshots go under "
                                   "<store>/<campaign>/<UTC stamp>/")
    b.add_argument("--rsh", default=DEFAULT_RSH,
                   help=f"rsync's remote shell (default: {DEFAULT_RSH})")
    b.add_argument("--verify", metavar="SNAPSHOT",
                   help="recheck a snapshot's SHA256SUMS and exit")
    b.set_defaults(func=cmd_backup)

    c = sub.add_parser("close", help="vendor scripts and write "
                                     "PROVENANCE.json")
    c.add_argument("campaign_dir")
    c.add_argument("--collected", action="append", metavar="PATH",
                   help="a collected results CSV, results directory, "
                        "manifest or output directory; repeatable")
    c.add_argument("--plan", action="append", metavar="[CSV=]FILE",
                   help="saved run_experiments.py --dry-run output, one per "
                        "host; checks coverage cell by cell")
    c.add_argument("--planned", action="append", metavar="[CSV=]N",
                   help="the planned row count, where no plan file exists")
    c.add_argument("--allow-mixed-commits", action="store_true",
                   help="record several binary commits or dirty builds "
                        "instead of refusing")
    c.add_argument("--force", action="store_true",
                   help="rewrite a closed PROVENANCE.json's generated fields "
                        "and replace differing vendored scripts")
    c.add_argument("--main", default="main",
                   help="the branch whose ancestry holds a commit (default "
                        "main, else origin/main)")
    c.add_argument("--check", action="store_true",
                   help="re-verify a closed archive and exit")
    c.add_argument("--no-outputs", action="store_true",
                   help="with --check, skip the output sums (on a machine "
                        "without the outputs)")
    c.set_defaults(func=cmd_close)
    return parser


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except ArchiveError as e:
        print(f"{args.verb}: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
