#!/usr/bin/env python3
"""Tests for runs killed at the harness cap.

No pytest dependency: run it directly (``python scripts/test_killed_runs.py``)
and it exits non-zero on the first failure. It checks run_experiments.py's
grace path (SIGTERM at the cap, SIGKILL after the grace) on small shell
children, and that the readers of run.json count a run whose run.json is the
stats-only one PEREDUR writes on SIGTERM (stopped_by "killed") as capped.
"""

import json
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import arm_configs  # noqa: E402
import climb_free  # noqa: E402
import common  # noqa: E402
import run_experiments as rx  # noqa: E402
import score_curves  # noqa: E402

KILLED_MANIFEST = {"schema_version": 96, "stopped_by": "killed",
                   "wall_s": 12.5, "generations_run": 3, "n_repairs": None,
                   "n_accumulated_repairs": None, "final_front": None,
                   "config": {"filters": {"climb_output": True}}}


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def run_shell(script: str, timeout: float, grace: float, log: Path):
    with open(log, "wb") as handle:
        start = time.monotonic()
        result = rx.run_capped(["sh", "-c", script], timeout, handle, grace)
        return result, time.monotonic() - start


def test_run_capped(tmp: Path):
    log = tmp / "run.log"
    result, _ = run_shell("exit 0", 5, 5, log)
    check(result, (0, None), "a run that ends before the cap is not capped")
    result, _ = run_shell("exit 3", 5, 5, log)
    check(result, (3, None), "and keeps its exit status")
    # Exits on SIGTERM, as peredur does once its run.json is written.
    result, wall = run_shell(
        'trap "exit 143" TERM; while :; do sleep 0.05; done', 0.5, 10, log)
    check(result, (143, True), "a run that exits on SIGTERM within the grace")
    check(wall < 5, True, "and the harness does not wait out the grace")
    # Ignores SIGTERM, as a wedged run would.
    result, wall = run_shell(
        'trap "" TERM; while :; do sleep 0.05; done', 0.5, 1, log)
    check(result, (-9, False), "a run that ignores SIGTERM gets SIGKILL")
    check(wall >= 1.5, True, "after the cap and the grace")


def test_harness_record(tmp: Path):
    rx.write_harness_record(tmp, "timeout", 7230.1, 7200, 143, True)
    record = json.loads((tmp / "harness.json").read_text())
    check((record["outcome"], record["returncode"], record["exited_on_term"],
           record["term_grace_s"]), ("timeout", 143, True, rx.TERM_GRACE_S),
          "harness.json says whether the capped run exited on SIGTERM")
    rx.write_harness_record(tmp, "exited", 12.0, 7200, 0)
    record = json.loads((tmp / "harness.json").read_text())
    check(record["exited_on_term"], None, "and is null for any other outcome")


def test_readers(tmp: Path):
    finished = dict(KILLED_MANIFEST, stopped_by="individuals", n_repairs=2,
                    n_accumulated_repairs=0)
    check((common.finished(KILLED_MANIFEST), common.finished(finished),
           common.finished(None)), (False, True, False),
          "a killed manifest is not a finished run's")
    run = tmp / "run"
    run.mkdir()
    check(common.finished_manifest(run), None, "no run.json reads as none")
    (run / "run.json").write_text(json.dumps(KILLED_MANIFEST))
    check(common.finished_manifest(run), None, "nor does a killed one")
    check(score_curves.read_manifest(run), {},
          "score_curves reads a killed run as censored with no manifest")
    (run / "harness.json").write_text(json.dumps({"outcome": "timeout"}))
    (run / "config.toml").write_text("[filters]\nclimb_output = true\n")
    check((climb_free.climbed(run), climb_free.capped_climber(run),
           climb_free.empty_climber(run)), (False, True, False),
          "climb_free copies a killed climber whole, as one with no run.json")
    (run / "run.json").write_text(json.dumps(finished))
    check(common.finished_manifest(run), finished, "a finished run.json reads")
    check((climb_free.climbed(run), climb_free.capped_climber(run),
           climb_free.empty_climber(run)), (True, False, True),
          "and a finished climber is rebuilt or copied as before")


def test_arm_configs(tmp: Path):
    text = "[genetic]\ngenerations = 2\n"
    (tmp / "config.toml").write_text(text)
    arms = {"base": {"genetic.generations": 2}}
    defaults = {"genetic.generations": 1}
    killed = dict(KILLED_MANIFEST, config={"genetic": {"generations": 2}})
    (tmp / "run.json").write_text(json.dumps(killed))
    arm, problems, manifest = arm_configs.check_run(
        tmp, {text: "base"}, arms, defaults, "individuals")
    check((arm, problems, manifest is not None), ("base", [], True),
          "verify checks a killed run's config, not its stopped_by")
    killed["config"]["genetic"]["generations"] = 3
    (tmp / "run.json").write_text(json.dumps(killed))
    _, problems, _ = arm_configs.check_run(
        tmp, {text: "base"}, arms, defaults, "individuals")
    check(len(problems), 1, "and still refuses a config it did not declare")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for test in (test_run_capped, test_harness_record, test_readers,
                     test_arm_configs):
            sub = tmp / test.__name__
            sub.mkdir()
            test(sub)
    print("All killed-run tests passed.")


if __name__ == "__main__":
    main()
