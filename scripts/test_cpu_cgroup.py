#!/usr/bin/env python3
"""Tests for the per-run cgroup that measures a run's CPU time.

No pytest dependency: run it directly and it exits non-zero on the first
failure. The first half checks, with fake files, when the runner trusts its
cgroup and how it reads cpu.stat. The second half runs only where
`systemd-run --user` works: it re-runs this file inside a delegated scope, as
a confined campaign does, and checks that a run's CPU time includes a busy
process the run started and never reaped, which is how the Spot server's
tools escape wait4.
"""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import run_experiments as R  # noqa: E402

LIVE_FLAG = "--inside-scope"


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def check_true(cond, msg):
    if not cond:
        print(f"FAIL: {msg}")
        sys.exit(1)


def fake_tests() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        unit_dir = root / "user.slice" / "app.slice" / "peredur-001-x-p0.scope"
        unit_dir.mkdir(parents=True)
        proc = root / "cgroup"

        def detect(text: str, delegate: str = "yes"):
            proc.write_text(text)
            asked = []

            def show(unit):
                asked.append(unit)
                return delegate
            path, why = R.delegated_cgroup(proc, root, show)
            return path, why, asked

        line = "0::/user.slice/app.slice/peredur-001-x-p0.scope\n"
        path, why, asked = detect(line)
        check(path, unit_dir, "a delegated scope is used")
        check(asked, ["peredur-001-x-p0.scope"], "systemd is asked about the unit")
        path, why, _ = detect(line, "no")
        check(path, None, "an undelegated scope is not")
        check_true("not delegated" in why, "and says why")
        path, _, asked = detect("0::/user.slice/app.slice\n")
        check((path, asked), (None, []),
              "a slice is no unit's own cgroup, and systemd is not asked")
        path, why, _ = detect("1:name=systemd:/x.scope\n")
        check(path, None, "a host with no cgroup v2 line measures nothing")
        check(R.delegated_cgroup(root / "missing", root, lambda _unit: "yes")[0],
              None, "an unreadable /proc/self/cgroup measures nothing")

        stat = root / "cpu.stat"
        stat.write_text("usage_usec 2345678\nuser_usec 2000000\n"
                        "system_usec 345678\n")
        check(R.cgroup_cpu_seconds(root), 2.35, "usage_usec is read in seconds")


def systemd_scope_works() -> bool:
    if shutil.which("systemd-run") is None:
        return False
    try:
        return subprocess.run(
            ["systemd-run", "--user", "--scope", "-q", "--collect", "-p",
             "Delegate=yes", "true"], capture_output=True, timeout=30,
        ).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


# Starts a busy loop of about 1 s CPU in a grandchild, orphans it by exiting
# its parent at once; the run never waits for it.
ORPHAN = ("( sh -c 'end=$(($(date +%s) + 2)); "
          "while [ $(date +%s) -lt $end ]; do :; done' & )")


def live_tests() -> None:
    parent, why = R.delegated_cgroup()
    check_true(parent is not None, f"the scope is delegated ({why})")
    # The drain kills the orphan once the run ends, so the run sleeps to give
    # the orphan time to burn CPU.
    with tempfile.TemporaryFile() as log:
        code, timed_out, cpu = R.run_measured(
            ["sh", "-c", ORPHAN + "; sleep 1.5"], 30, log, parent,
            "run-orphan")
    check((code, timed_out), (0, False), "the orphaning run exits cleanly")
    check_true(isinstance(cpu, float) and cpu > 0.8,
               f"an unreaped busy process is counted ({cpu} s)")
    with tempfile.TemporaryFile() as log:
        code, timed_out, cpu = R.run_measured(
            ["sh", "-c", "while :; do :; done"], 1, log, parent, "run-killed")
    check(timed_out, True, "a run past its timeout is killed")
    check_true(isinstance(cpu, float) and cpu > 0.5,
               f"and its CPU time covers the work up to the kill ({cpu} s)")
    check_true(not (parent / "run-killed").exists(),
               "each run's cgroup is removed after it")
    with tempfile.TemporaryFile() as log:
        check(R.run_measured(["true"], 30, log, None, "unused"), (0, False, ""),
              "without a delegated cgroup the CPU time is blank")


def main() -> None:
    if LIVE_FLAG in sys.argv:
        live_tests()
        return
    fake_tests()
    if systemd_scope_works():
        result = subprocess.run(
            ["systemd-run", "--user", "--scope", "-q", "--collect", "-p",
             "Delegate=yes", sys.executable, __file__, LIVE_FLAG],
            timeout=120)
        if result.returncode != 0:
            sys.exit(1)
    else:
        print("skipped the live cgroup tests: systemd-run --user is unavailable")
    print("All cpu_cgroup tests passed.")


if __name__ == "__main__":
    main()
