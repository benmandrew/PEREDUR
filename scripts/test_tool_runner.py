#!/usr/bin/env python3
"""Tests for tool_runner.py against stub tools.

No pytest dependency: run it directly (``python3 scripts/test_tool_runner.py``)
and it exits non-zero on the first failure. The stubs stand in for the
build's drivers and Spot, so the test needs neither. Where the build in
``build-release`` exists, the ltlfilt mapping is also checked on its Spot.
"""

import os
import stat
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import tool_runner as T  # noqa: E402

REPO = Path(__file__).resolve().parents[1]


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def raises(exc, fn, msg):
    try:
        fn()
    except exc:
        return
    print(f"FAIL: {msg}: no {exc.__name__}")
    sys.exit(1)


def stub(path: Path, body: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"#!{sys.executable}\n{body}")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


# Prints the input line number of each line without "false", as
# `ltlfilt --satisfiable --format=%L -F -` does. Like ltlfilt, it drops a
# line it cannot parse ("((") and exits 2; with nothing printed it exits 1.
LTLFILT = """import sys
hits, bad = [], False
for k, line in enumerate(sys.stdin, 1):
    if "((" in line:
        bad = True
    elif "false" not in line:
        hits.append(k)
print("\\n".join(map(str, hits)))
sys.exit(2 if bad else 0 if hits else 1)
"""


def test_resolution(tmp: Path) -> None:
    build = tmp / "build"
    build.mkdir(parents=True)
    on_path = tmp / "path"
    stub(on_path / "ltlfilt", LTLFILT)
    stub(on_path / "realize", "")
    old_path = os.environ.get("PATH", "")
    os.environ["PATH"] = f"{on_path}:{old_path}"
    saved = os.environ.pop("PEREDUR_SPOT_BIN_DIR", None)
    try:
        tools = T.Tools(build)
        raises(T.ToolMissing, lambda: tools.spot("ltlfilt"),
               "a build with no CMakeCache.txt takes ltlfilt from PATH")
        raises(T.ToolMissing, lambda: tools.driver("realize"),
               "a build with no realize takes it from PATH")

        spot = tmp / "spot" / "bin"
        spot.mkdir(parents=True)
        (build / "CMakeCache.txt").write_text(
            f"SPOT_BIN_DIR:PATH={spot}\n")
        raises(T.ToolMissing, lambda: tools.spot("ltlfilt"),
               "a Spot without ltlfilt falls back to PATH")
        stub(spot / "ltlfilt", LTLFILT)
        check(tools.spot("ltlfilt"), spot / "ltlfilt",
              "ltlfilt comes from the build's SPOT_BIN_DIR")

        other = tmp / "other"
        stub(other / "ltlfilt", LTLFILT)
        os.environ["PEREDUR_SPOT_BIN_DIR"] = str(other)
        check(tools.spot("ltlfilt"), other / "ltlfilt",
              "PEREDUR_SPOT_BIN_DIR overrides the build, as in the C++")
        del os.environ["PEREDUR_SPOT_BIN_DIR"]

        stub(build / "realize", "")
        check(tools.driver("realize"), build / "realize",
              "a driver comes from the build directory")
    finally:
        os.environ["PATH"] = old_path
        if saved is not None:
            os.environ["PEREDUR_SPOT_BIN_DIR"] = saved


def test_ltlfilt_mapping(ltlfilt: Path) -> None:
    # Spot and the stub agree on these.
    formulas = ["a & false", "G a", "false", "F b & G false", "X c"]
    check(T.ltlfilt_satisfiable(ltlfilt, formulas, 30),
          [False, True, False, False, True],
          f"each answer maps back to its formula ({ltlfilt})")
    check(T.ltlfilt_satisfiable(ltlfilt, [], 30), [], "no formulas")
    check(T.ltlfilt_satisfiable(ltlfilt, ["false"], 30), [False],
          "one unsatisfiable formula, exit 1")


def test_ltlfilt_error(ltlfilt: Path) -> None:
    # An unparsable line makes the batch exit 2 and drop it; each formula is
    # then asked alone, and only the bad one has no answer.
    check(T.ltlfilt_satisfiable(ltlfilt, ["G a", "((", "false", "X c"], 30),
          [True, None, False, True], "a bad line has no answer")


def test_parse_compare() -> None:
    out = ("m1.tlsf                  : strictly stronger than b.tlsf\n"
           "m2.tlsf                  : incomparable\n"
           "m3.tlsf                  : timeout\n"
           "a-long-repair-name-here.tlsf : equivalent to b.tlsf"
           "  [fitness: 0.5000]\n"
           "m5.tlsf                  : strictly weaker than b.tlsf\n"
           "\nSummary: 1 equivalent, 1 strictly stronger, 1 strictly weaker, "
           "1 incomparable, 1 timeout\n")
    check(T.parse_compare(out), {
        "m1.tlsf": ("strictly stronger than", "b.tlsf"),
        "m2.tlsf": ("incomparable", None),
        "m3.tlsf": ("timeout", None),
        "a-long-repair-name-here.tlsf": ("equivalent to", "b.tlsf"),
        "m5.tlsf": ("strictly weaker than", "b.tlsf"),
    }, "compare's report")


def test_realize_cache(tmp: Path) -> None:
    log = tmp / "realize.log"
    tmp.mkdir(parents=True)
    realize = stub(tmp / "bin" / "realize", f"""import sys
open({str(log)!r}, "a").write(" ".join(sys.argv[1:]) + "\\n")
print("UNREALIZABLE" if "bad" in open(sys.argv[-1]).read() else "REALIZABLE")
""")
    files = {}
    for name, text in [("a.tlsf", "good"), ("b.tlsf", "good"),
                       ("c.tlsf", "bad"), ("d.psp", "good")]:
        files[name] = tmp / name
        files[name].write_text(text)
    cache = T.RealizeCache(realize)
    got = [cache.verdict(files[n], 30)
           for n in ("a.tlsf", "b.tlsf", "c.tlsf", "d.psp", "a.tlsf")]
    check(got, ["REALIZABLE", "REALIZABLE", "UNREALIZABLE", "REALIZABLE",
                "REALIZABLE"], "verdicts")
    runs = log.read_text().splitlines()
    check(len(runs), 3, "one run per distinct content and extension")
    check(all(r.startswith("--timeout 0 ") for r in runs), True,
          "realize runs unbounded, as the corpora were built")
    check((cache.runs, cache.hits), (3, 2), "the cache's counts")


def test_cpu_pool() -> None:
    n = len(os.sched_getaffinity(0))
    raises(ValueError, lambda: T.CpuPool(n + 1),
           "more jobs than usable CPUs")
    pool = T.CpuPool(1)
    check(pool.map(lambda x, pin: (x, pin[:2]), [1, 2]),
          [(1, ["taskset", "-c"]), (2, ["taskset", "-c"])],
          "each job runs under taskset")


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name)
        test_resolution(tmp / "resolution")
        stub_ltlfilt = stub(tmp / "stub" / "ltlfilt", LTLFILT)
        test_ltlfilt_mapping(stub_ltlfilt)
        test_ltlfilt_error(stub_ltlfilt)
        test_parse_compare()
        test_realize_cache(tmp / "cache")
        test_cpu_pool()
    build = REPO / "build-release"
    if (build / "CMakeCache.txt").exists():
        try:
            spot = T.Tools(build).spot("ltlfilt")
        except T.ToolMissing:
            spot = None
        if spot is not None:
            test_ltlfilt_mapping(spot)
            test_ltlfilt_error(spot)
            print("also checked on", spot)
    print("tool_runner: all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
