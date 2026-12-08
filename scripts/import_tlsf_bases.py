#!/usr/bin/env python3
"""Import realisable SYNTCOMP TLSF instances as bases of the TLSF seeded
corpus.

Each ``<src>/<id>/<name>.tlsf`` is lowered with ``syfco -f basic -m fully``,
since the parser rejects the PARAMETERS and GLOBAL sections. Where a signal
holds an uppercase letter every declared signal is lower-cased, because
``ltlsynt --ins`` never matches an uppercase input (``src/runner/atom_names.hpp``);
a file whose lower-cased signals would collide is left out. ``realize`` then
decides each file within ``--timeout`` seconds, and a base is kept when it is
realisable within ``--max-seconds``. From each parameterised family the
``--per-family`` smallest instances are kept, and from each numbered
collection of unrelated formulas (``ltl2dba``, ``ltl2dpa``, ``lilydemo``)
every ``--stride``-th. The kept files go to ``<dest>/<name>.tlsf`` and their
``bases.tsv`` lines to stdout, with the family as the cluster; the corpus's
``bases.tsv`` then folds the variants of one system into one cluster (its
header lists the rules).

The 2026-12-04 corpus took its 129 SYNTCOMP bases from AuRUS's copy of the
SYNTCOMP 2019 LTL-Real set (``experiments/examples/syntcomp2019/LTL-Real``):

    python3 scripts/import_tlsf_bases.py LTL-Real \\
        --syfco /nix/store/...-syfco-1.1.0.0/bin/syfco \\
        --dest examples/tlsf-seeded/bases/sc19 >> examples/tlsf-seeded/bases.tsv

``--release CSV`` instead reads a release table that is already lowered and
decided (``examples/syntcomp26/release.csv``, described by the
``PROVENANCE.txt`` beside it) and prints, solving nothing, the ``bases.tsv``
line of each file tagged realizable, found REALIZABLE within ``--max-seconds``
and with ``--min-live`` to ``--max-live`` live guarantee-side conjuncts. The
cluster is the release's source directory, except in the two TSL directories
of ``PREFIXES``, which mix unrelated systems: there it is the longest listed
prefix of the stem, after a leading ``check``, ``all``, ``moddified`` or
``lazy-`` is removed (``lampcontroller`` counts as ``light``), and a stem with
no listed prefix is its own cluster. The 2026-12-07 corpus took its 236 bases
in 47 clusters from the SYNTCOMP 2026 v2 release:

    python3 scripts/import_tlsf_bases.py --release \\
        examples/syntcomp26/release.csv --max-seconds 10 --prefix sc26 \\
        >> examples/tlsf-seeded/bases.tsv
"""

from __future__ import annotations

import argparse
import collections
import csv
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
COLLECTIONS = {"ltl2dba", "ltl2dpa", "lilydemo"}
# The release directories that hold unrelated systems, with the stem prefixes
# that name a system in each.
PREFIXES = {
    "tsl_smart_home_jarvis": (
        "alarm coff heating light shades window door morning warnlight time "
        "room felixspec core test jarvis").split(),
    "tsl_paper": (
        "automata escalator game kitchentimer ledmatrix musicapp onecounter "
        "sensor slider spi torcs twocounters underapprox zoo").split(),
}
STEM_ALIASES = {"lampcontroller": "light"}


def lower_signals(text: str) -> str | None:
    """@p text with every declared signal lower-cased, or None on a
    collision."""
    names = []
    for block in ("INPUTS", "OUTPUTS"):
        m = re.search(block + r"\s*\{(.*?)\}", text, re.S)
        if m:
            names += [n.strip() for n in m.group(1).split(";") if n.strip()]
    if all(n == n.lower() for n in names):
        return text
    lowered = {n: n.lower() for n in names}
    if len(set(lowered.values())) != len(names):
        return None
    pat = re.compile(r"\b(" + "|".join(
        map(re.escape, sorted(names, key=len, reverse=True))) + r")\b")
    head, sep, body = text.partition("MAIN")
    return head + sep + pat.sub(lambda m: lowered[m.group(1)], body)


def realise_seconds(binary: Path, path: Path, timeout: int) -> float | None:
    start = time.monotonic()
    try:
        out = subprocess.run([str(binary / "realize"), str(path)],
                             capture_output=True, text=True, timeout=timeout,
                             check=False)
    except subprocess.TimeoutExpired:
        return None
    words = out.stdout.split()
    if out.returncode != 0 or not words or words[-1] != "REALIZABLE":
        return None
    return time.monotonic() - start


def release_cluster(row: dict[str, str]) -> str:
    """The cluster of a release.csv row: its source directory, or in a
    directory of PREFIXES the system its stem names."""
    top = row["family"].split("/")[0]
    if top not in PREFIXES:
        return row["family"]
    stem = re.sub(r"^(check|all|moddified|lazy-)", "", row["stem"])
    stem = STEM_ALIASES.get(stem, stem)
    hits = [p for p in PREFIXES[top] if stem.startswith(p)]
    return top + "/" + (max(hits, key=len) if hits else row["stem"])


def from_release(args) -> int:
    """Prints the bases.tsv line of each base in the release table."""
    with args.release.open(newline="") as fh:
        rows = list(csv.DictReader(fh))
    kept = [r for r in rows
            if r["status_tag"] == "realizable"
            and r["verdict"] == "REALIZABLE"
            and float(r["seconds"]) <= args.max_seconds
            and args.min_live <= int(r["live_guarantee_conjuncts"] or 0)
            <= args.max_live]
    for r in kept:
        print(f"{args.prefix}-{r['id']}\t{r['lowered_path']}\t"
              f"{release_cluster(r)}\t{args.source}")
    print(f"{len(kept)} bases in {len(set(map(release_cluster, kept)))} "
          "clusters", file=sys.stderr)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("src", type=Path, nargs="?")
    ap.add_argument("--release", type=Path, default=None,
                    help="select from this release.csv; lowers and solves "
                         "nothing")
    ap.add_argument("--min-live", type=int, default=2,
                    help="with --release, the fewest live guarantee-side "
                         "conjuncts")
    ap.add_argument("--max-live", type=int, default=20)
    ap.add_argument("--source", default=None,
                    help="the source column (default: syntcomp2019, or "
                         "syntcomp2026 with --release)")
    ap.add_argument("--syfco", default="syfco")
    ap.add_argument("--dest", type=Path, default=None)
    ap.add_argument("--bin", type=Path, default=REPO / "build-release")
    ap.add_argument("--timeout", type=int, default=10)
    ap.add_argument("--max-seconds", type=float, default=3.0)
    ap.add_argument("--per-family", type=int, default=2)
    ap.add_argument("--stride", type=int, default=4)
    ap.add_argument("--prefix", default="sc19")
    ap.add_argument("--jobs", type=int, default=8)
    args = ap.parse_args()

    if args.release:
        args.source = args.source or "syntcomp2026"
        return from_release(args)
    if args.src is None or args.dest is None:
        ap.error("give SRC and --dest, or --release")
    args.source = args.source or "syntcomp2019"
    args.dest.mkdir(parents=True, exist_ok=True)
    lowered: dict[str, Path] = {}
    for f in sorted(args.src.glob("*/*.tlsf")):
        out = subprocess.run([args.syfco, "-f", "basic", "-m", "fully",
                              str(f)], capture_output=True, text=True,
                             check=False)
        text = lower_signals(out.stdout) if out.returncode == 0 else None
        if text is None:
            print(f"{f.name}: not lowered", file=sys.stderr)
            continue
        p = args.dest / f.name
        p.write_text(text)
        lowered[f.stem] = p

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        seconds = dict(zip(lowered, pool.map(
            lambda p: realise_seconds(args.bin, p, args.timeout),
            lowered.values())))

    families = collections.defaultdict(list)
    for name, t in seconds.items():
        if t is None or t > args.max_seconds:
            continue
        m = re.match(r"(.*?)[_-]?(\d+)$", name)
        family, number = (m.group(1), int(m.group(2))) if m else (name, 0)
        families[family].append((number, name))
    kept = set()
    for family in sorted(families):
        members = sorted(families[family])
        pick = (members[::args.stride] if family in COLLECTIONS
                else members[:args.per_family])
        for _, name in pick:
            kept.add(name)
            label = name if family in COLLECTIONS else family
            path = (args.dest / f"{name}.tlsf").relative_to(REPO) \
                if args.dest.resolve().is_relative_to(REPO) \
                else args.dest / f"{name}.tlsf"
            print(f"{args.prefix}-{name}\t{path}\t{args.prefix}-{label}\t"
                  f"{args.source}")
    for name, p in lowered.items():
        if name not in kept:
            p.unlink()
    print(f"{len(kept)} bases from {len(families)} families",
          file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
