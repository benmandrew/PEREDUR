#!/usr/bin/env python3
"""Fingerprint pooled FRETISH, PSP, TLSF or Spectra repairs on drawn lasso
words.

    python3 scripts/fingerprint_members.py SUBJECTS.txt MEMBERS_DIR WORK_DIR OUT_DIR \\
        [--words 32768] [--seed 3] [--workers 8] [--black-timeout 30] \\
        [--manifest experiments/compare-manifests/NAME.json] [--share K/N]

What a `kind = "fingerprint"` phase in campaign.toml runs. SUBJECTS.txt names
one subject a line. For each, MEMBERS_DIR/<subject>.jsonl.gz holds its pooled
nodes (scripts/pool_members.py), and the steps are those of the archive's
draw (the local attempt's draw.sh, after the frontier-approx batch5.sh):

1. Write each node to WORK_DIR/<subject>/nodes/<node>.json, or <node>.psp
   for a subject whose input is a .psp file, so that fpdraw reads it as PSP.
   A TLSF node (pool_members.py's text nodes, from TLSF and Spectra runs and
   from AuRUS) is written as its text under its own extension, `.tlsf`, and
   fpdraw reads it through PEREDUR's TLSF front end, a `.spectra` subject
   input through the native Spectra importer.
2. `fpdraw ltl <input>` over the members, each node listed once per member
   that holds it, so a word's target is drawn by member. <input> is the
   subject's input in run_experiments.SPECS, or examples/<subject>/spec.json
   for a subject it does not register.
3. scripts/draw_black.py: WORDS black lasso models at SEED, WORKERS in
   parallel.
4. `fpdraw eval` of every node on those words (FPDRAW_UNGLUE=1 on rad-core-*
   and mode-arbiter, as the archive), to OUT_DIR/<subject>/fp.tsv, which
   scripts/pooled_reduce.py reads for its ball radii.

OUT_DIR/<subject>/ keeps what the analysis reads and a collect should copy:
the words, their .meta, fp.tsv and the logs. WORK_DIR keeps the bulk: node
files, lists and the LTL dump.

A subject whose pool is empty (no run of any arm kept a repair) has nothing
to draw a word from or to fingerprint: it is done at once, with empty words
and fp.tsv, and pooled_reduce.py gives each of its arms an empty frontier.

Each step's output is written whole and renamed into place, and a subject is
done once its fp.tsv exists, so a killed pass resumes at the first missing
step. A finished subject appends one row to OUT_DIR/done-<SUBJECTS stem>.csv,
and writes OUT_DIR/<subject>/members.sha256, the SHA-256 of the pool file it
was drawn from. A subject whose pool has changed since is drawn again: its
LTL dump, words and fp.tsv are removed, and its progress row with them. A
subject finished before the stamp existed is drawn again when its pool file
is newer than its fp.tsv; pool_members.py leaves an unchanged pool file
untouched, and the campaign copies pools and fingerprints with rsync -a,
which keeps modification times.
The exit status is 0 only once every subject is done.

With --share K/N (0 <= K < N), the pass keeps only the subjects at positions
i with i % N == K of SUBJECTS.txt, counted in file order over the subject
lines (blank and `#` lines do not count). N hosts that run shares 0/N to
(N-1)/N of one list cover every subject once, each into its own OUT_DIR.

Stdlib only, on python 3.10: this runs on the lab hosts from a cron tick.
"""

import argparse
import csv
import hashlib
import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

from common import git_field, load_nodes, write_manifest

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD = REPO_ROOT / "build-release"
THIRD_PARTY = BUILD / "third_party"
# draw_black.py and fpdraw.cpp are the 2026-10-01-fretish-frontier-approx
# scripts (61e922f, 9aef80c on campaign/fretish-rerun-analysis), with the TLSF
# front end added since; their FRETISH and PSP paths are unchanged.
DRAW_SCRIPT = REPO_ROOT / "scripts" / "draw_black.py"

# The values a fingerprint phase takes when campaign.toml omits a key.
# campaign.py reads them from here, so the declaration and the CLI agree.
DEFAULTS = {
    "words": 32768,
    "seed": 3,
    "workers": 8,
    "black_timeout": 30,
}


def spec_path(subject: str) -> Path:
    """The specification a subject's members repair.

    A specification under examples/ by its own name (spec.json, spec.tlsf
    or spec.spectra); a mutant of the
    sideways seeded corpus by its id less the prefix "sw-", and one of the
    strengthening-only corpus by its id, under that campaign's subjects/
    (as scripts/run_experiments.py resolves them).
    """
    plain = REPO_ROOT / "examples" / subject / "spec.json"
    for name in ("spec.json", "spec.tlsf", "spec.spectra"):
        if (REPO_ROOT / "examples" / subject / name).is_file():
            return REPO_ROOT / "examples" / subject / name
    if subject.startswith("sw-"):
        return (REPO_ROOT / "experiments" / "2026-11-18-seeded-corpus-sideways"
                / "subjects" / subject[3:] / "spec.json")
    seeded = (REPO_ROOT / "experiments" / "2026-11-13-seeded-corpus"
              / "subjects" / subject / "spec.json")
    return seeded if seeded.is_file() else plain


def log(*parts) -> None:
    print(time.strftime("%H:%M:%S"), *parts, flush=True)


def subject_input(subject: str) -> Path:
    """The subject's specification: its run_experiments.SPECS input where it
    registers one (the PSP corpora live outside examples/<name>/), else
    spec_path's answer."""
    try:
        import run_experiments  # noqa: PLC0415
        spec = run_experiments.SPECS.get(subject)
    except Exception:  # noqa: BLE001 - a registry that fails to load is no registry
        spec = None
    return Path(spec["input"]) if spec else spec_path(subject)


def node_path(work: str, subject: str, node: int, ext: str = "") -> str:
    """A node's file: under @p ext, a text node's own extension, or else
    .psp or .json by the subject's input."""
    ext = ext or (".psp" if subject_input(subject).suffix == ".psp" else ".json")
    return os.path.join(work, subject, "nodes", f"{node:05d}{ext}")


def write_whole(path: str, text: str) -> None:
    tmp = path + ".part"
    with open(tmp, "w") as handle:
        handle.write(text)
    os.replace(tmp, path)


def run_to(path: str, argv: list, env: dict, err_path: str) -> None:
    """Run argv with stdout to path, renamed into place only on exit 0."""
    tmp = path + ".part"
    with open(tmp, "w") as out, open(err_path, "w") as err:
        proc = subprocess.run(argv, stdout=out, stderr=err, env=env)
    if proc.returncode != 0:
        raise RuntimeError(f"{' '.join(argv[:2])} exited {proc.returncode}; "
                           f"see {err_path}")
    os.replace(tmp, path)


def materialise(nodes: list, work: str, subject: str) -> list:
    os.makedirs(os.path.join(work, subject, "nodes"), exist_ok=True)
    paths = []
    for n in nodes:
        path = node_path(work, subject, n["node"], n.get("ext", ""))
        body = (n["spec"] if isinstance(n["spec"], str)
                else json.dumps(n["spec"], sort_keys=True) + "\n")
        if not (os.path.exists(path) and open(path).read() == body):
            write_whole(path, body)
        paths.append(path)
    return paths


def unglue(subject: str) -> str:
    return "1" if subject.startswith("rad-core-") or subject == "mode-arbiter" else "0"


STAMP = "members.sha256"


def pool_file(members_dir: str, subject: str) -> str:
    return os.path.join(members_dir, f"{subject}.jsonl.gz")


def stale(subject: str, args) -> bool:
    """Whether a subject with an fp.tsv was drawn from another pool than the
    one its members directory now holds."""
    sdir = os.path.join(args.out, subject)
    pool = pool_file(args.members, subject)
    stamp = os.path.join(sdir, STAMP)
    if os.path.exists(stamp):
        with open(stamp) as handle:
            return handle.read().strip() != file_sha256(pool)
    return os.path.getmtime(pool) > os.path.getmtime(os.path.join(sdir, "fp.tsv"))


def clear(subject: str, args) -> None:
    """Remove what a subject's draw left, so that it is drawn again."""
    sdir = os.path.join(args.out, subject)
    for path in (os.path.join(args.work, subject, "members.ltl"),
                 os.path.join(sdir, "words"), os.path.join(sdir, "words.meta"),
                 os.path.join(sdir, "fp.tsv"), os.path.join(sdir, STAMP)):
        if os.path.exists(path):
            os.remove(path)


def do_subject(subject: str, args, env: dict) -> dict:
    t0 = time.time()
    digest = file_sha256(pool_file(args.members, subject))
    sdir = os.path.join(args.out, subject)
    wdir = os.path.join(args.work, subject)
    os.makedirs(sdir, exist_ok=True)
    nodes = load_nodes(args.members, subject)
    if not nodes:
        os.makedirs(wdir, exist_ok=True)
        for path in (os.path.join(wdir, "nodes.list"),
                     os.path.join(sdir, "words"),
                     os.path.join(sdir, "words.meta"),
                     os.path.join(sdir, "fp.tsv")):
            write_whole(path, "")
        write_whole(os.path.join(sdir, STAMP), digest + "\n")
        return {"subject": subject, "nodes": 0, "words": 0,
                "secs": round(time.time() - t0, 1)}
    paths = materialise(nodes, args.work, subject)
    write_whole(os.path.join(wdir, "nodes.list"), "".join(p + "\n" for p in paths))

    ltl = os.path.join(wdir, "members.ltl")
    if not os.path.exists(ltl):
        # One line per member, so draw_black.py's uniform target is uniform
        # over members, as the archive's per-run member lists made it.
        draw_list = os.path.join(wdir, "members.list")
        lines = [paths[k] + "\n" for k, n in enumerate(nodes)
                 for _ in range(len(n["members"]))]
        write_whole(draw_list, "".join(lines))
        spec = str(subject_input(subject))
        run_to(ltl, [args.fpdraw, "ltl", spec, draw_list], env,
               os.path.join(sdir, "ltl.err"))
    words = os.path.join(sdir, "words")
    if not os.path.exists(words):
        tmp = words + ".part"
        with open(os.path.join(sdir, "draw.log"), "w") as err:
            proc = subprocess.run([sys.executable, args.draw_script, ltl,
                                   str(args.words), str(args.seed), tmp,
                                   str(args.workers)], stderr=err, env=env)
        if proc.returncode != 0:
            raise RuntimeError(f"{subject}: draw_black.py exited {proc.returncode}")
        # draw_black.py exits 0 whatever black said. An ERROR is a black that
        # did not run (a missing library reads the same), never a property of
        # the subject, so it fails the subject rather than thinning its words.
        with open(tmp + ".meta") as handle:
            results = [ln.split("\t")[3] for ln in handle if ln.strip()]
        errors = sum(r == "ERROR" for r in results)
        if errors or os.path.getsize(tmp) == 0:
            raise RuntimeError(f"{subject}: black answered ERROR on {errors} of "
                               f"{len(results)} draws; see draw.log")
        os.replace(tmp + ".meta", words + ".meta")
        os.replace(tmp, words)
    fp_path = os.path.join(sdir, "fp.tsv")
    if not os.path.exists(fp_path):
        run_to(fp_path, [args.fpdraw, "eval", words, os.path.join(wdir, "nodes.list"),
                         str(args.workers)],
               dict(env, FPDRAW_UNGLUE=unglue(subject)), os.path.join(sdir, "eval.err"))
    write_whole(os.path.join(sdir, STAMP), digest + "\n")
    with open(words) as handle:
        n_words = sum(1 for _ in handle)
    return {"subject": subject, "nodes": len(nodes), "words": n_words,
            "secs": round(time.time() - t0, 1)}


def file_sha256(path: str) -> str:
    try:
        with open(path, "rb") as handle:
            return hashlib.sha256(handle.read()).hexdigest()
    except OSError:
        return "?"


def version_of(binary: str) -> dict:
    try:
        proc = subprocess.run([binary, "--version"], capture_output=True,
                              text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return {}
    out = {}
    for line in proc.stdout.splitlines():
        key, sep, value = line.strip().partition("=")
        if sep:
            out[key.strip()] = value.strip()
    return out


def parse_args(argv=None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("subjects", help="text file, one subject a line")
    parser.add_argument("members", help="directory of <subject>.jsonl.gz")
    parser.add_argument("work", help="directory for node files and lists")
    parser.add_argument("out", help="output directory, one subdirectory a subject")
    parser.add_argument("--words", type=int, default=DEFAULTS["words"])
    parser.add_argument("--seed", type=int, default=DEFAULTS["seed"])
    parser.add_argument("--workers", type=int, default=DEFAULTS["workers"])
    parser.add_argument("--black-timeout", type=int,
                        default=DEFAULTS["black_timeout"],
                        help="black's -t per drawn word (s)")
    parser.add_argument("--fpdraw", default=os.environ.get(
        "FPDRAW", str(BUILD / "fpdraw")))
    parser.add_argument("--draw-script", default=str(DRAW_SCRIPT))
    parser.add_argument("--manifest", default=None)
    parser.add_argument("--share", type=parse_share, default=(0, 1),
                        metavar="K/N",
                        help="keep only the subjects at positions i with "
                             "i %% N == K (0-based); default: all")
    return parser.parse_args(argv)


def parse_share(text: str) -> tuple:
    """``"K/N"`` to (K, N), with 0 <= K < N."""
    k, sep, n = text.partition("/")
    try:
        share = (int(k), int(n))
    except ValueError:
        share = None
    if not sep or share is None or not 0 <= share[0] < share[1]:
        raise argparse.ArgumentTypeError(
            f"{text!r} is not K/N with 0 <= K < N")
    return share


def main(argv=None) -> int:
    args = parse_args(argv)
    with open(args.subjects) as handle:
        subjects = [ln.strip() for ln in handle if ln.strip() and not ln.startswith("#")]
    k, n = args.share
    subjects = subjects[k::n]
    env = dict(os.environ, BLACK_TIMEOUT=str(args.black_timeout))
    # The checkout's black: the build's wrapper, which sets the library path
    # a source-built black needs, as draw_black.py's own default does.
    for path in (THIRD_PARTY / "black" / "black",
                 THIRD_PARTY / "black" / "install" / "bin" / "black"):
        if path.exists():
            env.setdefault("BLACK", str(path))
            break
    os.makedirs(args.out, exist_ok=True)
    progress = os.path.join(args.out, f"done-{Path(args.subjects).stem}.csv")
    done = set()
    if os.path.exists(progress):
        with open(progress, newline="") as handle:
            done = {r["subject"] for r in csv.DictReader(handle)}
    done &= {s for s in subjects
             if os.path.exists(os.path.join(args.out, s, "fp.tsv"))}
    redrawn = sorted(s for s in done if stale(s, args))
    if redrawn:
        for s in redrawn:
            log(f"{s}: its pool has changed; drawing it again")
            clear(s, args)
        done -= set(redrawn)
        with open(progress, newline="") as handle:
            reader = csv.DictReader(handle)
            fields, kept = reader.fieldnames, [r for r in reader
                                               if r["subject"] not in redrawn]
        tmp = progress + ".part"
        with open(tmp, "w", newline="") as handle:
            w = csv.DictWriter(handle, fields)
            w.writeheader()
            w.writerows(kept)
        os.replace(tmp, progress)

    manifest = None
    if args.manifest:
        manifest = {
            "kind": "fingerprint",
            "hostname": socket.gethostname(),
            "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "finished": None,
            "subjects": args.subjects,
            "subject_list": subjects,
            "share": f"{k}/{n}",
            "members": args.members,
            "work": args.work,
            "out_dir": args.out,
            # status counts this file's rows against `planned`.
            "out": progress,
            "planned": len(subjects),
            "done_at_start": len(done),
            "words": args.words, "seed": args.seed, "workers": args.workers,
            "black_timeout": args.black_timeout,
            "binaries": {
                "fpdraw": {"path": args.fpdraw, "sha256": file_sha256(args.fpdraw)},
                "peredur": {"path": str(BUILD / "peredur"),
                            **version_of(str(BUILD / "peredur"))},
                "black": env.get("BLACK", "draw_black.py default"),
            },
            "draw_script": {"path": args.draw_script,
                            "sha256": file_sha256(args.draw_script)},
            "git": {"branch": git_field("rev-parse", "--abbrev-ref", "HEAD"),
                    "head": git_field("rev-parse", "HEAD")},
        }
        write_manifest(args.manifest, manifest)

    failed = []
    for s in subjects:
        if s in done:
            continue
        log(f"{s}: start")
        try:
            row = do_subject(s, args, env)
        except Exception as exc:  # noqa: BLE001 -- one subject's failure
            failed.append(s)      # must not stop the others
            log(f"{s}: FAILED {exc}")
            continue
        new = not os.path.exists(progress)
        with open(progress, "a", newline="") as handle:
            w = csv.DictWriter(handle, list(row))
            if new:
                w.writeheader()
            w.writerow(row)
        done.add(s)
        log(f"{s}: {row['nodes']} nodes, {row['words']} words, "
            f"{row['secs']}s")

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
