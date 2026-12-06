#!/usr/bin/env python3
"""Tests for fuzz.py's core sharing, parser seeds, crash causes and skips.
Exits non-zero on a failure."""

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


def test_a_check_failure_is_a_skippable_key() -> None:
    log = (
        "INFO: Seed: 1\n#2 INITED cov: 5 ft: 5\n"
        "fuzz check failed: renamed_invariant\nformula contract broken\n"
        "==1== ERROR: libFuzzer: deadly signal\n"
    )
    check(
        fuzz.crash_cause(log) == ("renamed_invariant", True),
        f"check key not found: {fuzz.crash_cause(log)}",
    )


def test_a_library_crash_is_named_by_its_cause() -> None:
    assertion = (
        "peredur: src/requirement.cpp:1020: std::string requirement_to_ltl("
        "const Requirement&): Assertion `requirement.m_response."
        "is_propositional()' failed.\n==7== ERROR: libFuzzer: deadly signal\n"
    )
    cause, skippable = fuzz.crash_cause(assertion)
    check(
        not skippable and cause.startswith("Assertion `requirement.m_response"),
        f"assertion cause: {cause!r}",
    )
    asan = "SUMMARY: AddressSanitizer: stack-overflow 0x7f00deadbeef in f\n"
    check(
        fuzz.crash_cause(asan)
        == ("SUMMARY: AddressSanitizer: stack-overflow N in f", False),
        f"sanitizer cause: {fuzz.crash_cause(asan)}",
    )


def test_skips_persist_and_merge_the_environment() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        skips = fuzz.Skips(out, reset=False)
        check(skips.add("formula", "renamed_invariant"), "first add refused")
        check(not skips.add("formula", "renamed_invariant"), "re-added a key")
        again = fuzz.Skips(out, reset=False)
        check(
            "renamed_invariant" in again.env("formula")["PEREDUR_FUZZ_SKIP"],
            "a later run lost the skip",
        )
        check(
            again.env("parser")["PEREDUR_FUZZ_SKIP"] == "",
            "a skip leaked to another target",
        )
        fresh = fuzz.Skips(out, reset=True)
        check(
            "renamed_invariant" not in fresh.env("formula")["PEREDUR_FUZZ_SKIP"],
            "--reset-skips kept the skip",
        )


TESTS = (
    test_share_uses_every_core_and_gives_each_one,
    test_share_follows_the_weights,
    test_parser_seeds_carry_their_selector,
    test_a_check_failure_is_a_skippable_key,
    test_a_library_crash_is_named_by_its_cause,
    test_skips_persist_and_merge_the_environment,
)
for test in TESTS:
    test()

for failure in failures:
    print(f"FAIL: {failure}")
print(f"test_fuzz.py: {len(TESTS)} tests, {len(failures)} failure(s)")
sys.exit(1 if failures else 0)
