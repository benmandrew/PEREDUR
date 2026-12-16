#!/usr/bin/env python3
"""Tests for registry_probe.py over synthetic run trees. No pytest; run it
directly. Every failure is reported together at the end."""

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import registry_probe as P

FAILURES: list[str] = []


def check(name, got, want):
    if got != want:
        FAILURES.append(f"{name}: got {got!r}, want {want!r}")


def run(tree: Path, arm: str, spec: str, outcome: str | None,
        wall: float = 0.0, slots: str | None = None) -> None:
    d = tree / f"sweep_J_{arm}_nsga2-apportion_wkoff_log_{spec}_seed00"
    d.mkdir(parents=True)
    if outcome is not None:
        (d / "harness.json").write_text(json.dumps(
            {"outcome": outcome, "wall_s": wall, "timeout_s": 7200}))
    if slots is not None:
        (d / "original.slots.tsv").write_text(slots)


SLOTS = ("section\tindex\tremoved\tformula\n"
         "ASSUME\t0\t0\tG a\n"
         "GUARANTEE\t0\t0\tG b\n"
         "GUARANTEE\t1\t1\tG c\n"
         "GUARANTEE\t2\t0\tG d\n")

PATHS = {"quick": "examples/quick/spec.fret", "slow": "examples/slow/spec.tlsf",
         "broken": "examples/broken/spec.psp",
         "counted": "examples/counted/spec.psp"}
REGISTRY = {
    "examples/quick/spec.fret": {"language": "fretish", "guarantee_slots": ""},
    "examples/slow/spec.tlsf": {"language": "tlsf", "guarantee_slots": "4"},
    "examples/broken/spec.psp": {"language": "psp", "guarantee_slots": ""},
    "examples/counted/spec.psp": {"language": "psp", "guarantee_slots": "7"},
}

with tempfile.TemporaryDirectory() as tmp:
    a, b = Path(tmp) / "a", Path(tmp) / "b"
    run(a, "base", "quick", "exited", 12.345, SLOTS)
    run(a, "full", "quick", "exited", 40.0, SLOTS)
    run(b, "base", "slow", "exited", 100.0, SLOTS)
    run(b, "full", "slow", "timeout", 7200.31)
    run(b, "base", "broken", "crash", 3.0)
    run(b, "full", "broken", None)
    run(b, "base", "counted", "exited", 5.0, SLOTS)
    run(b, "base", "unknown", "exited", 1.0)
    (b / "not-a-run").mkdir()

    measured, problems = P.collect([a, b], PATHS, REGISTRY)
    check("quick row", measured["examples/quick/spec.fret"],
          {"path": "examples/quick/spec.fret", "base_seconds": "12.35",
           "full_seconds": "40.00", "guarantee_slots": "2"})
    check("timeout gives the kill time",
          measured["examples/slow/spec.tlsf"].get("full_seconds"), "7200.31")
    check("TLSF slot count is the registry's",
          "guarantee_slots" in measured["examples/slow/spec.tlsf"], False)
    check("a count the registry holds is kept",
          "guarantee_slots" in measured["examples/counted/spec.psp"], False)
    check("crash leaves both arms blank",
          {k for k in measured["examples/broken/spec.psp"]
           if k.endswith("_seconds")}, set())
    check("problems listed", sorted(p.split(": ", 1)[1] for p in problems),
          sorted(["crash; rerun it", "no harness.json; rerun it",
                  "unknown is not in SPECS"]))

    existing = {"examples/old/spec.tlsf": {
        "path": "examples/old/spec.tlsf", "verdict": "", "base_seconds": "1",
        "full_seconds": "2", "guarantee_slots": "3"},
        "examples/quick/spec.fret": {
        "path": "examples/quick/spec.fret", "verdict": "unrealizable",
        "base_seconds": "", "full_seconds": "", "guarantee_slots": ""}}
    rows = P.merge(existing, measured)
    by = {r["path"]: r for r in rows}
    check("old rows kept", by["examples/old/spec.tlsf"]["base_seconds"], "1")
    check("verdict kept", by["examples/quick/spec.fret"]["verdict"],
          "unrealizable")
    check("sorted", [r["path"] for r in rows], sorted(by))
    check("header", P.render(rows).splitlines()[0],
          "path,verdict,base_seconds,full_seconds,guarantee_slots")
    check("summary", P.summary(rows, measured),
          "4 path(s) probed: 2 with both arms timed, "
          "1 of them under 7200 s on both")

    c = Path(tmp) / "c"
    run(c, "base", "quick", "exited", 99.0)
    _, problems = P.collect([a, c], PATHS, REGISTRY)
    check("a conflicting time is refused",
          any("timed twice" in p for p in problems), True)

if FAILURES:
    print("\n".join(FAILURES))
    sys.exit(1)
print("registry_probe: all checks pass")
