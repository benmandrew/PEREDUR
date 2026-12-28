#!/usr/bin/env python3
"""Parses the arguments of every analysis phase the journal campaigns
declare with the phase script's own parser, and stops each script before
it does any work. A usage error, such as a greedy option that swallows a
positional, fails here and not on a host mid-campaign. Errors a type
converter raises on a glob the runner would expand are not usage errors and
pass. No pytest; run it directly, inside `nix develop` for tomli."""

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    import tomllib
except ModuleNotFoundError:
    import tomli as tomllib

ROOT = Path(__file__).resolve().parent.parent
CAMPAIGNS = ("experiments/2026-12-journal/campaign.toml",
             "experiments/2026-12-journal-pilot/campaign.toml",
             "experiments/2026-12-journal-canary/campaign.toml")

# Loaded through PYTHONPATH: parse, say so, exit before the script runs.
HOOK = """\
import argparse, os
_parse = argparse.ArgumentParser.parse_args
def parse_args(self, args=None, namespace=None):
    _parse(self, args, namespace)
    print("PARSE-OK", flush=True)
    os._exit(0)
argparse.ArgumentParser.parse_args = parse_args
"""

USAGE = re.compile(r"arguments are required|unrecognized arguments|"
                   r"expected (one|at least one) argument|invalid choice|"
                   r"not allowed with argument")


def main() -> int:
    failures = []
    checked = 0
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "sitecustomize.py").write_text(HOOK)
        env = dict(os.environ, PYTHONPATH=tmp)
        for campaign in CAMPAIGNS:
            with open(ROOT / campaign, "rb") as f:
                phases = tomllib.load(f)["phases"]
            for phase in phases:
                if phase.get("kind") != "analysis":
                    continue
                checked += 1
                proc = subprocess.run(
                    [sys.executable, phase["script"], *phase.get("args", [])],
                    cwd=ROOT, env=env, capture_output=True, text=True,
                    timeout=300)
                if "PARSE-OK" in proc.stdout:
                    continue
                lines = proc.stderr.strip().splitlines() or ["(no stderr)"]
                if USAGE.search(proc.stderr) or not proc.stderr.strip():
                    failures.append(f"{campaign}: {phase['name']}: {lines[-1]}")
    for failure in failures:
        print("FAIL", failure)
    if failures:
        return 1
    print(f"All {checked} analysis phases parse their arguments.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
