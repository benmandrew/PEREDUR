#!/usr/bin/env python3
"""Fail when a source file reaches around the shared solver layers.

Drivers that applied solver settings, or asked solver questions, through
their own copy of a layer drifted apart: compare skipped the implication
prefilter, and realize and mucs ran ltlsynt with no limit and no
decomposition re-ask. Each rule below names a call and the only files that
may make it; every other file goes through those files instead. Comments are
ignored, and test/ is not checked.

Usage: check_solver_entry.py [--root DIR]
"""

import argparse
import re
import sys
from pathlib import Path

# (call, files that may contain it, the layer to use instead)
RULES = [
    (
        "apply_tool_timeouts(",
        {"src/config_io.cpp", "src/driver_support.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    (
        "configure_spot_server(",
        {"src/config_io.cpp", "src/runner/spot.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    (
        "configure_black_server(",
        {"src/config_io.cpp", "src/runner/black.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    (
        "set_thread_pool_size(",
        {"src/thread_pool.cpp", "src/driver_support.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    (
        "set_decompose_budget(",
        {"src/config_io.cpp", "src/runner/spot.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    (
        "set_controller_reuse_min_",
        {"src/config_io.cpp"},
        "start_solvers / start_offline_solvers (src/driver_support.hpp)",
    ),
    # Matches tlsf_spec_implies and psp::spec_implies too. The files that
    # define them may call them; everything else asks through the dispatch.
    (
        "spec_implies(",
        {
            "src/filter/implication.cpp",
            "src/filter/implication_check.cpp",
            "src/tlsf/filter.cpp",
            "src/psp/filter.cpp",
        },
        "implication_verdict (include/filter/implication.hpp), or "
        "ImplicationRelation (src/filter/implication_relation.hpp) for a set",
    ),
]

# A RealizabilityChecker of a driver's own misses every setting applied to
# the global one.
LOCAL_CHECKER = re.compile(r"\bRealizabilityChecker\s+[a-z_][a-z0-9_]*\s*[;{(]")
LOCAL_CHECKER_ALLOWED = {"src/runner/spot.cpp"}


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    args = ap.parse_args()
    failures = []
    for top in ("src", "tools"):
        for path in sorted((args.root / top).rglob("*")):
            if path.suffix not in {".cpp", ".hpp", ".h", ".cc"}:
                continue
            rel = path.relative_to(args.root).as_posix()
            code = strip_comments(path.read_text(errors="replace"))
            for call, allowed, instead in RULES:
                if rel not in allowed and call in code:
                    failures.append(f"{rel}: calls {call.rstrip('(')}; use {instead}")
            if rel not in LOCAL_CHECKER_ALLOWED and LOCAL_CHECKER.search(code):
                failures.append(
                    f"{rel}: builds its own RealizabilityChecker; use global_real_checker()"
                )
    for line in failures:
        print(line, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
