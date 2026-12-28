#!/usr/bin/env python3
"""Tests for climb_free.py's rebuild of a climb-free run.

No pytest dependency: run it directly (``python scripts/test_climb_free.py``)
and it exits non-zero on the first failure. No binary runs: the climbed and
climb-free runs are written by hand, as peredur would write them.
"""

import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import climb_free as C  # noqa: E402


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def spec(response):
    return {"assumptions": [], "guarantees": [{"response": response}]}


SEARCH = [("gen01_0000.json", 1, "1.0", "a"),
          ("gen02_0001.json", 2, "2.0", "b"),
          ("gen03_0002.json", 3, "3.0", "c")]
CLIMBED = [("gen04_0003.json", 4, "9.0", "a & d")]


def write_run(run: Path, rows, repairs, climb, preclimb=None, maximal=None):
    """A run directory: accumulated files, index, listings and repairs."""
    (run / "accumulated").mkdir(parents=True)
    index = ["file\tgeneration\telapsed_s"]
    for name, generation, elapsed, response in rows:
        (run / "accumulated" / name).write_text(
            json.dumps(spec(response), indent=2) + "\n")
        index.append(f"{name}\t{generation}\t{elapsed}")
    (run / "accumulated" / "index.tsv").write_text("\n".join(index) + "\n")
    for listing, names in (("maximal-preclimb.tsv", preclimb),
                           ("maximal.tsv", maximal)):
        if names is not None:
            (run / "accumulated" / listing).write_text(
                "".join(f"{name}\n" for name in ["file"] + names))
    for idx, response in enumerate(repairs):
        (run / f"repair_{idx}.json").write_text(json.dumps(
            {**spec(response), "fitness": {"total": 0.5}}, indent=2))
    manifest = {"schema_version": 88, "generations_run": 3, "wall_s": 10.0,
                "finish_wait_pre_climb_s": 0.5,
                "finish_wait_post_climb_s": 0.25,
                "tool_calls": {"ltlsynt": {"calls": 40}},
                "config": {"filters": {"climb_output": climb}},
                "climb": {"wall_s": 2.0, "queries": 12, "ltlsynt_execs": 5}}
    (run / "run.json").write_text(json.dumps(manifest))
    return run


PRE = ["gen01_0000.json", "gen02_0001.json"]

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    # The climb took "a" to "a & d"; without it the output is "a" and "b",
    # "c" being implied by "b".
    climbed = write_run(root / "climbed", SEARCH + CLIMBED, ["a & d", "b"],
                        True, PRE, ["gen02_0001.json", "gen04_0003.json"])
    real = write_run(root / "real", SEARCH, ["b", "a"], False, PRE, PRE)

    out = root / "rebuilt"
    summary = C.rebuild(climbed, out)
    check(summary, {"repairs": 2, "search_rows": 3, "climbed_rows": 1},
          "the climb's row is dropped and the search's kept")
    check([row[0] for row in C.read_index(out)],
          [row[0] for row in SEARCH], "the index holds the search's rows")
    check((out / "accumulated" / "gen04_0003.json").exists(), False,
          "the climb's file is not carried over")
    check(C.read_listing(out / "accumulated" / "maximal.tsv"), PRE,
          "maximal.tsv lists the pre-climb set")
    check(json.loads((out / "repair_0.json").read_text()), spec("a"),
          "repair_0 is the first pre-climb member")
    manifest = json.loads((out / "run.json").read_text())
    check(manifest["config"]["filters"]["climb_output"], False,
          "the rebuilt manifest reads as a climb-free run")
    check(manifest["wall_s"], 10.0 - 2.0 - 0.25,
          "the wall time drops the climb and the wait after it")
    check(manifest["tool_calls"]["ltlsynt"]["calls"], 35,
          "the ltlsynt execs drop the climb's")
    check(C.compare(out, real), [], "the rebuild matches the real run")

    # A real run that differs is reported, not passed.
    (real / "repair_1.json").write_text(json.dumps(spec("c")))
    check(C.compare(out, real), ["repair sets differ: 2 rebuilt, 2 real"],
          "a different repair is a mismatch")

    # A run that did not climb, predates the record or kept no listing
    # cannot be rebuilt.
    for edit, why, pre in (
            ({"config": {"filters": {"climb_output": False}}}, "no_climb",
             PRE),
            ({"schema_version": 87}, "too_old", PRE),
            ({}, "no_listing", None)):
        run = write_run(root / why, SEARCH, ["a"], True, pre, pre)
        document = json.loads((run / "run.json").read_text())
        document.update(edit)
        (run / "run.json").write_text(json.dumps(document))
        try:
            C.rebuild(run, root / (why + "_out"))
        except C.RebuildError:
            pass
        else:
            check(True, False, f"a run with {why} is refused")

    # A pre-climb member the search never accumulated is refused.
    orphan = write_run(root / "orphan", SEARCH + CLIMBED, ["a"], True,
                       ["gen04_0003.json"])
    try:
        C.rebuild(orphan, root / "orphan_out")
    except C.RebuildError:
        pass
    else:
        check(True, False, "a pre-climb member from the climb is refused")

# --out-root rebuilds every climbed run of a tree, once.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    tree = root / "results-x"
    write_run(tree / "run-climbed", SEARCH + CLIMBED, ["a & d", "b"], True,
              PRE, ["gen02_0001.json", "gen04_0003.json"])
    write_run(tree / "run-flat", SEARCH, ["b", "a"], False, PRE, PRE)
    (tree / "run-killed" / "accumulated").mkdir(parents=True)
    # Killed at the cap with the climb on: copied whole, as it never climbed.
    capped = tree / "run-capped"
    (capped / "accumulated").mkdir(parents=True)
    (capped / "accumulated" / "maximal.tsv").write_text("file\ngen01_0000.json\n")
    (capped / "accumulated" / "gen01_0000.json").write_text(json.dumps(spec("a")))
    (capped / "harness.json").write_text(json.dumps({"outcome": "timeout"}))
    (capped / "config.toml").write_text("[filters]\nclimb_output = true\n")
    # Killed at the cap with the climb off: not a climb-free reading's.
    flat_capped = tree / "run-capped-flat"
    (flat_capped / "accumulated").mkdir(parents=True)
    (flat_capped / "harness.json").write_text(json.dumps({"outcome": "timeout"}))
    (flat_capped / "config.toml").write_text("[filters]\nclimb_output = false\n")
    # Accumulated no repair with the climb on: nothing to climb, copied whole.
    empty = tree / "run-empty"
    empty.mkdir()
    (empty / "run.json").write_text(json.dumps(
        {"n_accumulated_repairs": 0, "wall_s": 0.8,
         "config": {"filters": {"climb_output": True}}}))
    (empty / "run.log").write_text("Realizable specifications: 0\n")
    out_root = root / "rebuilds"
    check(C.rebuild_trees([tree], out_root), 0, "a tree rebuilds")
    check(sorted(p.name for p in (out_root / "results-x").iterdir()),
          ["run-capped", "run-climbed", "run-empty"],
          "only the climbed run, the capped climber and the empty climber, "
          "under the tree's and the run's names")
    copied = json.loads((out_root / "results-x" / "run-empty" / "run.json")
                        .read_text())
    check((copied["config"]["filters"]["climb_output"],
           copied["climb_free"]["climbed_rows_dropped"],
           (out_root / "results-x" / "run-empty" / "run.log").exists()),
          (False, 0, True),
          "an empty climber is copied whole and marked climb-free")
    check(((out_root / "results-x" / "run-capped" / "accumulated"
            / "maximal.tsv").read_text(),
           (out_root / "results-x" / "run-capped" / "run.json").exists()),
          ("file\ngen01_0000.json\n", False),
          "a capped climber is copied as it is, still without run.json")
    stamp = (out_root / "results-x" / "run-climbed" / "run.json").stat()
    check(C.rebuild_trees([tree], out_root), 0, "a second pass succeeds")
    check((out_root / "results-x" / "run-climbed" / "run.json").stat()
          .st_mtime_ns, stamp.st_mtime_ns, "and rebuilds nothing again")
    bad = write_run(tree / "run-bad", SEARCH, ["a"], True, None, None)
    check(C.rebuild_trees([tree], out_root), 1,
          "a climbed run that cannot be rebuilt fails the pass")
    check((out_root / "results-x" / "run-bad").exists()
          or (out_root / "results-x" / "run-bad.part").exists(), False,
          "and leaves nothing behind")
    shutil.rmtree(bad)
    # No accumulated/ although the run accumulated repairs: a fault, not empty.
    lost = tree / "run-lost"
    lost.mkdir()
    (lost / "run.json").write_text(json.dumps(
        {"n_accumulated_repairs": 3,
         "config": {"filters": {"climb_output": True}}}))
    check(C.rebuild_trees([tree], out_root), 1,
          "a climber with repairs and no accumulated/ still fails")

# Killed at the cap in its climb: rebuilt from its stats-only run.json, its
# wall time the end of its search, when it wrote the pre-climb listing.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    tree = root / "results-x"
    run = write_run(tree / "run-killed-climb", SEARCH + CLIMBED, [], True,
                    PRE, ["gen02_0001.json", "gen04_0003.json"])
    stats = json.loads((run / "run.json").read_text())
    for key in ("finish_wait_pre_climb_s", "finish_wait_post_climb_s"):
        stats[key] = None
    # Started at 2026-01-01T00:00:00Z and killed at 7190 s.
    stats.update({"stopped_by": "killed", "wall_s": 7190.0,
                  "finished_utc": "2026-01-01T01:59:50Z"})
    stats["climb"]["wall_s"] = 0.0
    (run / "run.json").write_text(json.dumps(stats))
    (run / "harness.json").write_text(json.dumps({"outcome": "timeout"}))
    (run / "config.toml").write_text("[filters]\nclimb_output = true\n")
    start = 1767225600.0
    os.utime(run / "accumulated" / "maximal-preclimb.tsv",
             (start + 2500, start + 2500))
    out_root = root / "rebuilds"
    # A pass before such runs were rebuilt copied this one whole.
    shutil.copytree(run, out_root / "results-x" / "run-killed-climb")
    check(C.rebuild_trees([tree], out_root), 0, "a killed climber rebuilds")
    out = out_root / "results-x" / "run-killed-climb"
    check(sorted(p.name for p in (out_root / "results-x").iterdir()),
          ["run-killed-climb"], "in place of its old copy, leaving no .old")
    check([row[0] for row in C.read_index(out)],
          [row[0] for row in SEARCH], "its index holds the search's rows")
    check(C.read_listing(out / "accumulated" / "maximal.tsv"), PRE,
          "its maximal.tsv lists the pre-climb set")
    manifest = json.loads((out / "run.json").read_text())
    check((manifest["wall_s"], manifest["stopped_by"],
           manifest["climb_free"]["climbed_rows_dropped"]),
          (2500.0, "killed", 1),
          "its wall time is the search's end, and it still reads as capped")
    check(json.loads((out / "harness.json").read_text()),
          {"outcome": "timeout"}, "its harness.json is carried over")

    stamp = (out / "run.json").stat().st_mtime_ns
    check(C.rebuild_trees([tree], out_root), 0, "a second pass succeeds")
    check((out / "run.json").stat().st_mtime_ns, stamp,
          "and keeps the rebuild")

    # A listing written after the kill, as a copy that lost the time reads,
    # gives no search end, and the pass fails rather than guess.
    os.utime(run / "accumulated" / "maximal-preclimb.tsv",
             (start + 9000, start + 9000))
    shutil.rmtree(out)
    check(C.rebuild_trees([tree], out_root), 1,
          "a killed climber with no readable search end fails the pass")

print("test_climb_free: all passed")
