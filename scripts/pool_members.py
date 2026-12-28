#!/usr/bin/env python3
"""Pool each subject's members over its seeds and arms into nodes.

    python3 scripts/pool_members.py DESIGN.toml OUT_DIR [--root . ...] \\
        [--subjects SUBJECT... | --subjects-file FILE] [--copy-from DIR] \\
        [--allow-missing] [--manifest experiments/compare-manifests/NAME.json]

A pool needs every seed of a subject. `--root` may name several
directories, such as the checkout and the copies of other hosts' trees that
a cross analysis phase gathers: each run directory is read from the first
root that holds it, so a subject whose seeds the hosts split pools whole. Where the hosts split a subject's seeds,
run this locally after `campaign.py collect` and commit the output. Where one
host runs every seed of a subject, a `kind = "pool"` campaign phase runs it
there, with --copy-from naming the committed pool: a subject already in
that directory is copied byte for byte with its index rows, and only the
others are pooled from results. The phase writes under an ignored directory,
so the checkout stays clean for the next stage.

DESIGN.toml is read by scripts/pooled_design.py. For each subject, every arm
its contrasts name is read at every seed declared for it, from
`<root>/<results>/<run_dir>` (the group's, or the arm's `sources` entry). A member is a file named in the run's
`accumulated/maximal.tsv` (`members = "maximal"`, the default) or one of its
`repair_N.json` (or a PSP run's `repair_N.psp`, a TLSF or Spectra run's
`repair_N.tlsf`) with the fitness record dropped (`members = "output"`). An
AuRUS run (`members = "aurus"`, arm `aurus`, run_dir
`{subject}/seed-{seed:02d}` under the aurus phase's output) holds its
solutions as `spec<i>.tlsf`; its members are the files named in the
`maximal.tsv` that scripts/aurus_maximal.py writes beside them, the run's
maximal set under PEREDUR's implication filter.

A FRETISH or PSP member is JSON, and members whose JSON is identical once its
keys are sorted are one node, as in the 2026-10-08 FRETISH pass. A TLSF member
(`.tlsf`, or `.spectra`) is text, kept whole as the node's `spec` with its
extension as `ext`; members are one node when their text is identical once
`//` comments are dropped and each run of whitespace is one space, so an AuRUS
solution's trailing fitness comments do not split a node. That is identity of
the text, not of the formulae: a PEREDUR repair and an AuRUS solution of the
same specification, written by different printers, stay two nodes. No measure
reads across arms within a node, so this changes node counts only. Nodes are numbered in order of first appearance,
walking arms in design order, seeds in ascending order, and each run's members
in their own order.

A missing run directory fails the subject unless --allow-missing is given,
since a pool built from half the seeds reads as a complete one. A run
directory counts when it holds a finished run.json, which the search writes
last, or when its harness.json says the harness killed it at the time cap
(outcome `timeout`); a stats-only run.json, whose stopped_by is `killed`, is
a capped run's. A capped run is a run of the design like any other: its members
are what its accumulator held when it was killed, the files named in
accumulated/maximal.tsv whatever `members` says, as journal_reduce.py counts
its output and as AuRUS's killed runs are counted. A directory with neither,
such as a crash or a run still going, fails the subject as a missing one
does. An AuRUS run is finished once aurus_maximal.py has written its
maximal.tsv, which it does only for runs with a row in aurus_results.csv. A
finished run directory with no members (no maximal.tsv, or no repair)
contributes nothing and is counted.

Writes OUT_DIR/<subject>.jsonl.gz, one node a line:

    {"node": 0, "arms": ["nsga2-apportion/base"], "n": {"nsga2-apportion/base": 2},
     "members": [["nsga2-apportion/base", 0, "accumulated/gen03_0011.json"], ...],
     "spec": {...}}

`members` lists every (arm, seed, file) holding the node, the file relative
to its run directory. The gzip header carries no name or mtime, so the same
inputs give the same bytes. Also writes OUT_DIR/index.csv with one row per
subject and arm, rewritten after each subject (runs counts the capped ones,
which runs_capped also counts), and one progress row per
finished subject to OUT_DIR/done-<subjects file stem>.csv (done.csv with
--subjects), which a --manifest names for `campaign.py status`. Exits 0 only
when every subject is pooled or copied.
"""

import argparse
import csv
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time

import pooled_design as D
from common import finished_manifest, write_manifest

# A FRETISH repair is repair_N.json; a PSP one is repair_N.psp (JSON too),
# beside a repair_N.fitness.json sidecar the pattern leaves out. A TLSF or
# Spectra run writes repair_N.tlsf, Spectra lowered to TLSF.
REPAIR = re.compile(r"^repair_(\d+)\.(?:json|psp|tlsf)$")
# The files read as TLSF text rather than JSON.
TEXT_EXTS = (".tlsf", ".spectra")
AURUS_LISTING = "maximal.tsv"
COMMENT = re.compile(r"//[^\n]*")


def is_text(rel: str) -> bool:
    return os.path.splitext(rel)[1] in TEXT_EXTS


def read_member(path: str):
    """A member's spec: parsed JSON, or a TLSF file's text."""
    with open(path) as handle:
        return handle.read() if is_text(path) else json.load(handle)


def node_key(rel: str, spec) -> str:
    """The identity two members share when they are one node."""
    if isinstance(spec, str):
        return os.path.splitext(rel)[1] + "\0" + " ".join(
            COMMENT.sub(" ", spec).split())
    return json.dumps(spec, sort_keys=True)


def listed(tsv: str) -> list:
    """The first column of a maximal.tsv below its header, blanks dropped."""
    with open(tsv) as handle:
        lines = handle.read().splitlines()[1:]
    return [n for n in (line.split("\t")[0].strip() for line in lines) if n]


def capped(run: str) -> bool:
    """Whether the harness killed the run at the time cap: no finished
    run.json (none, or a stats-only one whose stopped_by is `killed`), and
    harness.json (scripts/run_experiments.py) records outcome `timeout`."""
    if finished_manifest(run) is not None:
        return False
    try:
        with open(os.path.join(run, "harness.json")) as handle:
            record = json.load(handle)
    except (OSError, ValueError):
        return False
    return isinstance(record, dict) and record.get("outcome") == "timeout"


def run_state(run: str, source: str):
    """"done", "capped", or None for a run that does not count (missing,
    crashed or unfinished)."""
    if source == "aurus":
        return ("done" if os.path.isfile(os.path.join(run, AURUS_LISTING))
                else None)
    if finished_manifest(run) is not None:
        return "done"
    return "capped" if capped(run) else None


def run_members(run: str, source: str, state: str = "done") -> list:
    """(file relative to the run directory, spec) for each member of a run.

    A capped run wrote no output, so its members are its accumulator's
    maximal set whatever ``source`` says."""
    if source == "aurus":
        return [(name, read_member(os.path.join(run, name)))
                for name in listed(os.path.join(run, AURUS_LISTING))]
    if source == "maximal" or state == "capped":
        tsv = os.path.join(run, "accumulated", "maximal.tsv")
        if not os.path.exists(tsv):
            return []
        rels = [os.path.join("accumulated", name) for name in listed(tsv)]
        return [(rel, read_member(os.path.join(run, rel))) for rel in rels]
    out = []
    names = sorted((f for f in os.listdir(run) if REPAIR.match(f)),
                   key=lambda f: int(REPAIR.match(f).group(1)))
    for name in names:
        spec = read_member(os.path.join(run, name))
        if isinstance(spec, dict):
            spec.pop("fitness", None)
        out.append((name, spec))
    return out


def run_path(roots, results: str, name: str) -> str:
    """The run directory under the first root that holds it, else under the
    first root, where its absence is reported."""
    roots = [roots] if isinstance(roots, str) else list(roots)
    for root in roots:
        path = os.path.join(root, results, name)
        if os.path.isdir(path):
            return path
    return os.path.join(roots[0], results, name)


def pool(root, subject: dict, allow_missing: bool) -> tuple:
    nodes: dict = {}
    stats = {arm: {"runs": 0, "missing": 0, "empty": 0, "capped": 0,
                   "members": 0}
             for arm in subject["arms"]}
    missing = []
    for arm in subject["arms"]:
        source = subject["sources"][arm]
        for seed in source["seeds"]:
            run = run_path(root, source["results"],
                           D.run_dir_name(subject, arm, seed))
            state = run_state(run, source["members"])
            if state is None:
                stats[arm]["missing"] += 1
                missing.append(run)
                continue
            stats[arm]["runs"] += 1
            if state == "capped":
                stats[arm]["capped"] += 1
            members = run_members(run, source["members"], state)
            if not members:
                stats[arm]["empty"] += 1
            for rel, spec in members:
                key = node_key(rel, spec)
                node = nodes.get(key)
                if node is None:
                    node = nodes[key] = {"node": len(nodes), "arms": [],
                                         "n": {}, "members": [], "spec": spec}
                    if isinstance(spec, str):
                        node["ext"] = os.path.splitext(rel)[1]
                if arm not in node["arms"]:
                    node["arms"].append(arm)
                    node["arms"].sort()
                node["n"][arm] = node["n"].get(arm, 0) + 1
                node["members"].append([arm, seed, rel])
                stats[arm]["members"] += 1
    if missing and not allow_missing:
        raise D.DesignError(
            f"{subject['name']}: {len(missing)} run director(ies) missing or "
            f"unfinished (no run.json and no capped harness.json, or for "
            f"AuRUS no {AURUS_LISTING}), "
            f"first {missing[0]}. Finish or collect "
            f"every seed first, or pass --allow-missing to pool what is there.")
    return list(nodes.values()), stats


def write_jsonl_gz(path: str, nodes: list) -> str:
    """Write the pool, leaving a file that already holds the same bytes
    untouched: its modification time then says the pool has not changed,
    which fingerprint_members.py reads (gzip's own mtime is 0, so equal
    nodes give equal bytes)."""
    body = "".join(json.dumps(n, sort_keys=True) + "\n" for n in nodes).encode()
    raw = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as gz:
        gz.write(body)
    data = raw.getvalue()
    try:
        with open(path, "rb") as handle:
            same = handle.read() == data
    except FileNotFoundError:
        same = False
    if not same:
        tmp = path + ".part"
        with open(tmp, "wb") as handle:
            handle.write(data)
        os.replace(tmp, path)
    return hashlib.sha256(body).hexdigest()


INDEX_HEADER = ["subject", "arm", "runs", "runs_missing", "runs_empty",
                "members", "nodes", "nodes_total", "sha256_jsonl",
                "runs_capped"]


def read_index(path: str) -> list:
    if not os.path.exists(path):
        return []
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def write_index(path: str, rows: list) -> None:
    rows = sorted(rows, key=lambda r: (r["subject"], r["arm"]))
    tmp = path + ".part"
    with open(tmp, "w", newline="") as handle:
        w = csv.DictWriter(handle, INDEX_HEADER, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)
    os.replace(tmp, path)


def copy_pool(subject: dict, src_dir: str, out: str) -> tuple:
    """A committed pool, copied byte for byte, and its index rows.

    Refused unless the source index has one row for each of the subject's
    design arms and no other, and its checksum matches the copied body, so a
    pool built under another design, or a truncated file, never passes as
    this one.
    """
    name = subject["name"]
    src = os.path.join(src_dir, f"{name}.jsonl.gz")
    rows = [r for r in read_index(os.path.join(src_dir, "index.csv"))
            if r["subject"] == name]
    if sorted(r["arm"] for r in rows) != sorted(subject["arms"]):
        raise D.DesignError(
            f"{name}: {src_dir}/index.csv lists arms "
            f"{sorted(r['arm'] for r in rows)}, the design "
            f"{sorted(subject['arms'])}")
    with gzip.open(src, "rb") as handle:
        sha = hashlib.sha256(handle.read()).hexdigest()
    if any(r["sha256_jsonl"] != sha for r in rows):
        raise D.DesignError(f"{name}: {src} does not match the checksum "
                            f"{src_dir}/index.csv records")
    dest = os.path.join(out, f"{name}.jsonl.gz")
    shutil.copyfile(src, dest + ".part")
    os.replace(dest + ".part", dest)
    return rows, int(rows[0]["nodes_total"]), sha


def checkout_head() -> dict:
    """The checkout's branch and commit, for status's provenance columns."""
    out = {}
    for key, argv in (("branch", ["rev-parse", "--abbrev-ref", "HEAD"]),
                      ("head", ["rev-parse", "HEAD"])):
        try:
            proc = subprocess.run(["git", *argv], capture_output=True,
                                  text=True, timeout=30)
            out[key] = proc.stdout.strip() or "?"
        except (OSError, subprocess.SubprocessError):
            out[key] = "?"
    return out


def subject_names(args, design: dict) -> tuple:
    """The subjects to pool, and the progress file's stem."""
    if args.subjects_file:
        with open(args.subjects_file) as handle:
            names = [ln.strip() for ln in handle
                     if ln.strip() and not ln.startswith("#")]
        stem = os.path.splitext(os.path.basename(args.subjects_file))[0]
        return names, f"done-{stem}"
    return args.subjects or list(design["subjects"]), "done"


def pool_one(args, subject: dict) -> tuple:
    """(index rows, nodes, members, sha, source) for one subject."""
    name = subject["name"]
    source = (args.copy_from if args.copy_from and os.path.exists(
        os.path.join(args.copy_from, f"{name}.jsonl.gz")) else None)
    if source:
        rows, n_nodes, sha = copy_pool(subject, source, args.out)
        return rows, n_nodes, sum(int(r["members"]) for r in rows), sha, source
    nodes, stats = pool(args.root, subject, args.allow_missing)
    sha = write_jsonl_gz(os.path.join(args.out, f"{name}.jsonl.gz"), nodes)
    rows = []
    for arm in subject["arms"]:
        s = stats[arm]
        rows.append({"subject": name, "arm": arm, "runs": s["runs"],
                     "runs_missing": s["missing"], "runs_empty": s["empty"],
                     "runs_capped": s["capped"],
                     "members": s["members"],
                     "nodes": sum(arm in n["arms"] for n in nodes),
                     "nodes_total": len(nodes), "sha256_jsonl": sha})
    return (rows, len(nodes), sum(s["members"] for s in stats.values()), sha,
            None)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("design")
    ap.add_argument("out")
    ap.add_argument("--root", nargs="+", action="extend", default=None,
                    help="directories the design's results paths are "
                         "under, searched in order (default: .)")
    pick = ap.add_mutually_exclusive_group()
    pick.add_argument("--subjects", nargs="*", default=None)
    pick.add_argument("--subjects-file", default=None,
                      help="text file, one subject a line")
    ap.add_argument("--copy-from", default=None,
                    help="committed pool directory; a subject found there is "
                         "copied rather than pooled")
    ap.add_argument("--allow-missing", action="store_true")
    ap.add_argument("--manifest", default=None)
    args = ap.parse_args(argv)
    args.root = args.root or ["."]
    try:
        design = D.load_design(args.design)
        names, stem = subject_names(args, design)
    except (OSError, D.DesignError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    unknown = [s for s in names if s not in design["subjects"]]
    if unknown:
        print(f"error: the design has no subject {', '.join(unknown)}",
              file=sys.stderr)
        return 2
    if args.copy_from and (os.path.abspath(args.copy_from)
                           == os.path.abspath(args.out)):
        print("error: --copy-from and OUT_DIR are one directory",
              file=sys.stderr)
        return 2
    os.makedirs(args.out, exist_ok=True)
    index_path = os.path.join(args.out, "index.csv")
    progress = os.path.join(args.out, f"{stem}.csv")
    rows = [r for r in read_index(index_path) if r["subject"] not in names]
    manifest = None
    if args.manifest:
        manifest = {
            "kind": "pool", "hostname": socket.gethostname(),
            "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "finished": None,
            "design": args.design, "subjects": args.subjects_file,
            "subject_list": names, "copy_from": args.copy_from,
            "out_dir": args.out,
            # status counts this file's rows against `planned`.
            "out": progress, "planned": len(names), "git": checkout_head()}
        write_manifest(args.manifest, manifest)
    # Pooling is cheap and deterministic, so a rerun redoes every subject
    # rather than trusting what a killed pass left.
    if os.path.exists(progress):
        os.remove(progress)
    failed = []
    for name in names:
        try:
            new_rows, n_nodes, n_members, sha, source = pool_one(
                args, design["subjects"][name])
        except (OSError, ValueError, D.DesignError) as exc:
            print(f"error: {exc}", file=sys.stderr, flush=True)
            failed.append(name)
            continue
        rows += new_rows
        write_index(index_path, rows)
        new = not os.path.exists(progress)
        with open(progress, "a", newline="") as handle:
            w = csv.writer(handle)
            if new:
                w.writerow(["subject", "source", "nodes", "members",
                            "sha256_jsonl"])
            w.writerow([name, "copied" if source else "pooled", n_nodes,
                        n_members, sha])
        print(f"{name}: {n_nodes} nodes from {n_members} members"
              + (f" (copied from {source})" if source else ""), flush=True)
    write_index(index_path, rows)
    if manifest is not None:
        manifest["finished"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
        manifest["missing"] = len(failed)
        write_manifest(args.manifest, manifest)
    if failed:
        print(f"incomplete: {', '.join(failed)}", file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
