#!/usr/bin/env python3
"""Tests for fuzz.py's core sharing and parser seeds. Exits non-zero on a
failure."""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import fuzz  # noqa: E402

failures: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        failures.append(message)


def test_share_uses_every_core_and_gives_each_one() -> None:
    targets = list(fuzz.WEIGHTS)
    for cores in (len(targets), 16, 31, 32):
        share = fuzz.share_cores(targets, cores)
        check(sum(share.values()) == cores, f"{cores} cores: sum {share}")
        check(min(share.values()) >= 1, f"{cores} cores: a target got none")


def test_share_follows_the_weights() -> None:
    share = fuzz.share_cores(list(fuzz.WEIGHTS), 32)
    check(
        share["symgame"] > share["ltl_equivalence"],
        f"weights ignored: {share}",
    )


def test_parser_seeds_carry_their_selector() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        count = fuzz.write_parser_seeds(Path(tmp))
        check(count > 0, "no parser seeds written")
        selectors = {p.read_bytes()[0] for p in Path(tmp).iterdir()}
        check(
            selectors <= set(fuzz.SEED_SELECTORS.values()),
            f"unknown selector bytes {selectors}",
        )


TESTS = (
    test_share_uses_every_core_and_gives_each_one,
    test_share_follows_the_weights,
    test_parser_seeds_carry_their_selector,
)
for test in TESTS:
    test()

for failure in failures:
    print(f"FAIL: {failure}")
print(f"test_fuzz.py: {len(TESTS)} tests, {len(failures)} failure(s)")
sys.exit(1 if failures else 0)
