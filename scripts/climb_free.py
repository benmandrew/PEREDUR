#!/usr/bin/env python3
"""Rebuild the climb-free run from a run made with the output climb on.

The output climb runs after the search, once the implication stream has merged
every queued batch, and draws no random number, so a run with
`[filters] climb_output` on searches exactly as the same run with it off. Only
the tail differs, and the run records what the tail started from (schema 88
and later):

- `accumulated/maximal-preclimb.tsv` names the maximal set the climb started
  from, the stream's snapshot just before the climb. That is the output a run
  without the climb writes. It is the run's own set rather than one recomputed
  offline, which can differ where an implication check timed out.
- `accumulated/index.tsv` stamps each climbed result with the generation after
  `generations_run`, so the rows up to `generations_run` are the search's own,
  and they are the index, and so the anytime curves, of a climb-free run.
- `run.json` splits the tail's wait for the stream into
  `finish_wait_pre_climb_s` and `finish_wait_post_climb_s`. The second is a
  cost of the climb, so a climb-free run's wall time is
  `wall_s - climb.wall_s - finish_wait_post_climb_s`, and its `ltlsynt` execs
  are `tool_calls.ltlsynt.calls - climb.ltlsynt_execs`.

From these this writes a run directory as the climb-free run would have left
it: `repair_N` files, `accumulated/` with the search's files, `index.tsv`,
`maximal.tsv` and `maximal-preclimb.tsv`, and `run.json` with the derived
wall time and execs. `score_curves.py` reads the result as it reads any run.

What cannot be rebuilt: the `repair_N` files are numbered in listing order,
not in the order a run sorts its repairs, and carry no fitness record; the
index's `elapsed_s` are the climbed run's clock readings; the derived wall time
is an estimate; and the counters in `run.json` other than the derived ones are
the climbed run's.

Usage:
    python scripts/climb_free.py <climbed-run> --out <dir>
    python scripts/climb_free.py <climbed-run> --out <dir> --against <run>
    python scripts/climb_free.py --out-root <dir> <tree>...

With `--out-root`, each argument is a results tree, and every run in it that
climbed is rebuilt into `<dir>/<tree name>/<run name>`, the layout a campaign
phase reads the rebuilds in. A run already rebuilt there and a run that did
not climb are skipped, except a whole copy of a run killed in its climb that
a pass before such runs were rebuilt made (its run.json has no `climb_free`
record), which is rebuilt in its place. A run of a climbing arm that the harness killed at the
cap (no finished `run.json`, `harness.json` outcome `timeout`) in its search
never reached the climb, so it is its own climb-free run and is copied whole,
for the pooled `-preclimb` arms and the climb-free closeness to count it as
the climbed reading does. One killed in its climb, which wrote
`accumulated/maximal-preclimb.tsv` and a stats-only `run.json`, is rebuilt as
a finished one is, its wall time the end of its search
(`common.search_end_s`). Its `run.json` stays stats-only, so that readers
still count it as capped. A run of a climbing arm that accumulated no repair
(`n_accumulated_repairs` 0 in `run.json`, no `accumulated/`) had nothing to
climb, so it too is its own climb-free run: it is copied whole, and its
`run.json` marked climb-free as a rebuild's is. Any other run with no
`run.json` is skipped. A rebuild or copy
is written beside its place and renamed into it, so a killed pass leaves no
half-written run. It exits 1 if any run that climbed cannot be rebuilt, after
trying every other.

With `--against`, the rebuild is compared with a real climb-free run of the
same input and seed: the repair set, the index rows and the listings must be
equal, and the script exits 1 where they are not. The wall time and the
`ltlsynt` execs are printed beside the real run's, and not compared.
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

from common import finished, finished_manifest, reached_climb, search_end_s

# tomllib arrived in Python 3.11, which the lab hosts have; tomli is the same
# parser for a workstation on 3.10.
try:
    import tomllib
except ModuleNotFoundError:
    import tomli as tomllib  # type: ignore[no-redef]

ACCUMULATED = "accumulated"
INDEX = "index.tsv"
MAXIMAL = "maximal.tsv"
PRECLIMB = "maximal-preclimb.tsv"
MANIFEST = "run.json"
SCHEMA_FIRST = 88

# The extension each front end gives its specification files, and the
# sidecars an accumulated file can have beside it under the same stem.
EXTENSIONS = (".json", ".tlsf", ".psp")
SIDECARS = (".slots.tsv",)
# Files outside accumulated/ a run writes that the rebuild carries over as
# they are.
CARRIED = ("config.toml", "original.slots.tsv")
# And those it carries over for a run killed in its climb.
KILLED_CARRIED = ("harness.json",)


class RebuildError(Exception):
    """The run cannot be rebuilt: too old, no climb, or records disagree."""


def read_index(run: Path) -> list[tuple[str, int, str]]:
    """Return (file, generation, elapsed_s) rows, elapsed_s kept as written."""
    rows = []
    for line in (run / ACCUMULATED / INDEX).read_text().splitlines():
        fields = line.split("\t")
        if len(fields) != 3 or fields[0] == "file":
            continue
        rows.append((fields[0], int(fields[1]), fields[2]))
    return rows


def read_listing(path: Path) -> list[str]:
    """The file names a maximal listing holds, in its order."""
    return [line for line in path.read_text().splitlines()
            if line and line != "file"]


def extension_of(name: str) -> str:
    for ext in EXTENSIONS:
        if name.endswith(ext):
            return ext
    raise RebuildError(f"{name}: not a specification file")


def derived_costs(manifest: dict, run: Path) -> dict:
    """The climb-free run's wall time and ltlsynt execs, from the climbed run.

    The climb and the wait for the stream to merge its results are the tail's
    only extra work; the climb's own ltlsynt execs are counted apart. A run
    killed in its climb recorded neither wait, so its climb-free wall time is
    when its search ended, read by common.search_end_s.
    """
    climb = manifest["climb"]
    if finished(manifest):
        wall = (manifest["wall_s"] - climb["wall_s"]
                - manifest["finish_wait_post_climb_s"])
    else:
        wall = search_end_s(run)
        if wall is None:
            raise RebuildError("killed in its climb, and when its search "
                               "ended cannot be read")
    return {
        "wall_s": wall,
        "ltlsynt_calls": manifest["tool_calls"]["ltlsynt"]["calls"]
        - climb["ltlsynt_execs"],
        "climb_queries": climb["queries"],
    }


def check_run(run: Path, manifest: dict) -> None:
    version = manifest.get("schema_version", 0)
    if version < SCHEMA_FIRST:
        raise RebuildError(f"schema_version {version} records no pre-climb "
                           f"set; {SCHEMA_FIRST} is the first that does")
    if not manifest.get("config", {}).get("filters", {}) \
            .get("climb_output", False):
        raise RebuildError("the run did not climb, so it is already the "
                           "climb-free run")
    if not (run / ACCUMULATED / PRECLIMB).exists():
        raise RebuildError(f"no {ACCUMULATED}/{PRECLIMB}: the run kept no "
                           f"implication stream, or nothing was accumulated")


def rebuild(run: Path, out: Path) -> dict:
    """Write the climb-free run directory for `run` into `out`.

    Returns a summary of what was rebuilt.
    """
    manifest = json.loads((run / MANIFEST).read_text())
    check_run(run, manifest)
    names = read_listing(run / ACCUMULATED / PRECLIMB)
    generations = manifest["generations_run"]
    rows = read_index(run)
    search = [row for row in rows if row[1] <= generations]
    climbed = [row for row in rows if row[1] > generations]
    # The climb's rows follow the search's: they are written after it ends.
    if rows[:len(search)] != search:
        raise RebuildError("a search row follows a climb row in index.tsv")
    held = {row[0] for row in search}
    missing = [name for name in names if name not in held]
    if missing:
        raise RebuildError(f"pre-climb repairs not among the search's "
                           f"files: {missing}")

    if out.exists():
        raise RebuildError(f"{out} exists; give a new directory")
    (out / ACCUMULATED).mkdir(parents=True)
    for name, _, _ in search:
        shutil.copyfile(run / ACCUMULATED / name, out / ACCUMULATED / name)
        stem = name[:-len(extension_of(name))]
        for sidecar in SIDECARS:
            side = run / ACCUMULATED / (stem + sidecar)
            if side.exists():
                shutil.copyfile(side, out / ACCUMULATED / (stem + sidecar))
    with open(out / ACCUMULATED / INDEX, "w") as handle:
        handle.write("file\tgeneration\telapsed_s\n")
        for name, generation, elapsed in search:
            handle.write(f"{name}\t{generation}\t{elapsed}\n")
    # Without the climb, the stream finishes on the set it snapshotted.
    for listing in (MAXIMAL, PRECLIMB):
        shutil.copyfile(run / ACCUMULATED / PRECLIMB,
                        out / ACCUMULATED / listing)
    for idx, name in enumerate(names):
        shutil.copyfile(run / ACCUMULATED / name,
                        out / f"repair_{idx}{extension_of(name)}")
    # A killed run's harness.json is what tells its readers, such as
    # pool_members.py, that it was capped rather than unfinished.
    for carried in CARRIED + (() if finished(manifest) else KILLED_CARRIED):
        if (run / carried).exists():
            shutil.copyfile(run / carried, out / carried)

    costs = derived_costs(manifest, run)
    manifest["climb_free"] = {"rebuilt_from": str(run),
                              "climbed_rows_dropped": len(climbed),
                              "climbed_wall_s": manifest["wall_s"]}
    manifest["config"]["filters"]["climb_output"] = False
    manifest["wall_s"] = costs["wall_s"]
    manifest["tool_calls"]["ltlsynt"]["calls"] = costs["ltlsynt_calls"]
    (out / MANIFEST).write_text(json.dumps(manifest, indent=2) + "\n")
    return {"repairs": len(names), "search_rows": len(search),
            "climbed_rows": len(climbed)}


def repair_files(run: Path) -> list[Path]:
    """The run's repair_N specification files, in N order."""
    found = []
    for ext in EXTENSIONS:
        for path in run.glob(f"repair_*{ext}"):
            stem = path.name[len("repair_"):-len(ext)]
            if stem.isdigit():
                found.append((int(stem), path))
    return [path for _, path in sorted(found)]


def spec_text(path: Path) -> str:
    """A specification file's content without repair_N's fitness record."""
    if path.suffix != ".json":
        return path.read_text()
    document = json.loads(path.read_text())
    document.pop("fitness", None)
    return json.dumps(document, sort_keys=True)


def compare(rebuilt: Path, real: Path) -> list[str]:
    """Every difference in output and records between rebuilt and real.

    The repairs are compared as a set, since the rebuild does not sort them,
    and elapsed_s, a clock reading, is not compared.
    """
    problems = []
    got = sorted(map(spec_text, repair_files(rebuilt)))
    want = sorted(map(spec_text, repair_files(real)))
    if got != want:
        problems.append(f"repair sets differ: {len(got)} rebuilt, "
                        f"{len(want)} real")
    got_rows = [row[:2] for row in read_index(rebuilt)]
    want_rows = [row[:2] for row in read_index(real)]
    if got_rows != want_rows:
        problems.append(f"index rows differ: {len(got_rows)} rebuilt, "
                        f"{len(want_rows)} real")
    for name, _ in want_rows:
        mine = rebuilt / ACCUMULATED / name
        if mine.exists() and spec_text(mine) != \
                spec_text(real / ACCUMULATED / name):
            problems.append(f"{ACCUMULATED}/{name}: content differs")
    for listing in (MAXIMAL, PRECLIMB):
        theirs = real / ACCUMULATED / listing
        if theirs.exists() and \
                (rebuilt / ACCUMULATED / listing).read_text() != \
                theirs.read_text():
            problems.append(f"{ACCUMULATED}/{listing} differs")
    return problems


def cost_line(rebuilt: Path, real: Path) -> str:
    """The derived wall time and ltlsynt execs beside the real run's."""
    mine = json.loads((rebuilt / MANIFEST).read_text())
    theirs = json.loads((real / MANIFEST).read_text())
    wall, real_wall = mine["wall_s"], theirs["wall_s"]
    calls = mine["tool_calls"]["ltlsynt"]["calls"]
    real_calls = theirs["tool_calls"]["ltlsynt"]["calls"]
    ratio = wall / real_wall if real_wall else float("nan")
    return (f"wall_s derived {wall:.2f} real {real_wall:.2f} "
            f"(ratio {ratio:.3f}); ltlsynt calls derived {calls} "
            f"real {real_calls}")


def climbed(run: Path) -> bool:
    """Whether a finished run directory ran with the output climb on. A run
    killed at the cap, whose run.json is stats-only, is capped_climber's."""
    try:
        manifest = json.loads((run / MANIFEST).read_text())
    except (OSError, ValueError):
        return False
    return finished(manifest) and bool(manifest.get("config", {}).get("filters", {})
                .get("climb_output", False))


def capped_climber(run: Path) -> bool:
    """Whether a run with the climb on was killed at the cap.

    Such a run has no finished run.json (none, or a stats-only one whose
    stopped_by is `killed`), so its climb is read from the config.toml the
    harness wrote beside it, and its end from harness.json."""
    if finished_manifest(run) is not None:
        return False
    try:
        harness = json.loads((run / "harness.json").read_text())
        config = tomllib.loads((run / "config.toml").read_text())
    except (OSError, ValueError):
        return False
    return (isinstance(harness, dict) and harness.get("outcome") == "timeout"
            and bool(config.get("filters", {}).get("climb_output", False)))


def empty_climber(run: Path) -> bool:
    """Whether a finished run with the climb on accumulated no repair.

    Such a run writes no accumulated/ directory, and with nothing to climb
    it is its own climb-free run."""
    if (run / ACCUMULATED).exists():
        return False
    try:
        manifest = json.loads((run / MANIFEST).read_text())
    except (OSError, ValueError):
        return False
    return (finished(manifest) and manifest.get("n_accumulated_repairs") == 0
            and bool(manifest.get("config", {}).get("filters", {})
                     .get("climb_output", False)))


def copy_empty(run: Path, out: Path) -> None:
    """Copy an empty climber whole, its run.json marked climb-free."""
    shutil.copytree(run, out)
    manifest = json.loads((out / MANIFEST).read_text())
    manifest["climb_free"] = {"rebuilt_from": str(run),
                              "climbed_rows_dropped": 0,
                              "climbed_wall_s": manifest.get("wall_s")}
    manifest["config"]["filters"]["climb_output"] = False
    (out / MANIFEST).write_text(json.dumps(manifest, indent=2) + "\n")


def stale_copy(run: Path, dest: Path) -> bool:
    """Whether dest is the whole copy that a pass before the rebuild of a
    run killed in its climb made of such a run: its run.json has no
    climb_free record, which every rebuild writes."""
    if not (capped_climber(run) and reached_climb(run)):
        return False
    try:
        manifest = json.loads((dest / MANIFEST).read_text())
    except (OSError, ValueError):
        return True
    return "climb_free" not in manifest


def place(part: Path, dest: Path) -> None:
    """Rename part into dest, replacing a stale copy there; a pass killed
    in between leaves dest.old, which the next pass removes."""
    old = dest.with_name(dest.name + ".old")
    if old.exists():
        shutil.rmtree(old)
    if dest.exists():
        dest.rename(old)
    part.rename(dest)
    if old.exists():
        shutil.rmtree(old)


def rebuild_trees(trees: list[Path], out_root: Path) -> int:
    """Rebuild every climbed run of each tree under out_root/<tree name>/."""
    done = skipped = copied = empty = 0
    failed = []
    for tree in trees:
        for run in sorted(p for p in tree.iterdir() if p.is_dir()):
            dest = out_root / tree.name / run.name
            old = dest.with_name(dest.name + ".old")
            if old.exists() and not dest.exists():
                old.rename(dest)
            replace = dest.exists() and stale_copy(run, dest)
            cap = (replace or not dest.exists()) and capped_climber(run)
            if (dest.exists() and not replace) or not (cap or climbed(run)):
                skipped += 1
                continue
            part = dest.with_name(dest.name + ".part")
            if part.exists():
                shutil.rmtree(part)
            if cap and not reached_climb(run):
                shutil.copytree(run, part)
                place(part, dest)
                copied += 1
                continue
            if empty_climber(run):
                copy_empty(run, part)
                place(part, dest)
                empty += 1
                continue
            try:
                rebuild(run, part)
            except (RebuildError, OSError, KeyError, ValueError) as exc:
                failed.append(f"{run}: {exc}")
                shutil.rmtree(part, ignore_errors=True)
                continue
            place(part, dest)
            done += 1
    for line in failed:
        print(line, file=sys.stderr)
    print(f"rebuilt {done} run(s), copied {copied} capped and {empty} "
          f"empty, skipped {skipped}, failed {len(failed)}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("run", type=Path, nargs="+",
                        help="a run made with the climb on, or with "
                             "--out-root, a results tree")
    parser.add_argument("--out", type=Path,
                        help="the directory to write, which must not exist")
    parser.add_argument("--out-root", type=Path,
                        help="rebuild every climbed run of each tree here")
    parser.add_argument("--against", type=Path,
                        help="a climb-free run to compare the rebuild with")
    args = parser.parse_args()
    if args.out_root is not None:
        if args.out is not None or args.against is not None:
            parser.error("--out-root takes neither --out nor --against")
        return rebuild_trees(args.run, args.out_root)
    if args.out is None or len(args.run) != 1:
        parser.error("give one run and --out, or --out-root and trees")
    args.run = args.run[0]
    try:
        summary = rebuild(args.run, args.out)
    except RebuildError as exc:
        print(f"{args.run}: {exc}", file=sys.stderr)
        return 1
    print(f"{args.run}: {summary['repairs']} repair(s), "
          f"{summary['search_rows']} search row(s) kept, "
          f"{summary['climbed_rows']} climb row(s) dropped")
    if args.against is None:
        return 0
    problems = compare(args.out, args.against)
    for problem in problems:
        print(f"MISMATCH {problem}")
    if not problems:
        print(f"match: {args.against}")
    print(cost_line(args.out, args.against))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
