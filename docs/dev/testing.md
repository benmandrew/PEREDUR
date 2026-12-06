# Tests and coverage

The test harness and the rules for adding a suite or a binary. Running the tests and measuring coverage are in [`docs/building.md`](../building.md).

## Tests

Running the tests is in "Tests, linting and formatting" in [`docs/building.md`](../building.md). To time each test in one suite:

```sh
PEREDUR_TEST_TIMES=1 build/test/peredur_tests scope
```

The `debug` and `release` test presets run eight suites at once, which took the debug suite from 56.5 s to 11.2 s on an 8-core Mac. `PEREDUR_TEST_TIMES` prints each test's wall time to stderr, to find the test worth shrinking inside a slow suite.

Test binaries land at `build/test/peredur_tests`. Tests use `expect(bool, message)` and `fail(message)` from `test/test_support.hpp`. The same header has `expect_throws` for an expected exception (optionally checking its message), `first_seed` and `expect_some_seed` for a test that tries seeds until an outcome shows up, and `TempDir`, `write_text` and `read_text` for tests that need files on disk. Builders used by more than one suite live in `test/fixtures.hpp` (specifications, scripted random sources, the implication oracle) and `test/tlsf_fixtures.hpp` (TLSF documents, the unrealizable arbiter, the realizability check). A suite whose builder differs keeps its own in its anonymous namespace, which hides the shared one of the same name. Each file defines its tests with `TEST(name)` from `test/test_registry.hpp`, which registers the function under the file's `k_test_suite` during static initialisation; `TEST_IN(suite, name)` names the suite explicitly, for a file holding several. A suite runs its tests in definition order, which the standard fixes within one translation unit. Order across files is unspecified, so a suite lives in one file, and `test/main.cpp` selects by suite name only. Its table lists every suite in the order the no-argument run takes them. An entry can run a second registry suite after the first (`tlsf_mucs` runs `tlsf_guarantee_parts`) or stay out of the no-argument run (`thread_pool`). `requirement_implies_sweep`, registered with `TEST_IN` in `test/scope_tests.cpp`, also stays out of `peredur_test_suites`, so only `peredur_tests requirement_implies_sweep` runs it. The binary refuses to start if a registered test belongs to a suite the table does not name. `test/CMakeLists.txt` adds one ctest entry per name in `peredur_test_suites`, plus the second `profile` and `thread_pool` entries that run those suites under a different environment.

"Driver tests" in [`docs/building.md`](../building.md) describes the per-driver end-to-end suites in `test/drivers/e2e_tests.cpp`. A new driver needs its tests registered with `TEST_IN` under a new suite, that suite in the table in `test/main.cpp` and in `peredur_test_suites`, and an `add_dependencies` entry in `test/CMakeLists.txt`, or nothing covers it.

## Python tests

`scripts/test_*.py` are plain scripts with no pytest, each exiting non-zero on a failure. The `python-tests` job in `.github/workflows/ci.yml` runs them once on a pull request or push that touches `scripts/` or `.github/`, under Python 3.12 with `z3-solver` as the only installed package. It sits outside the compiler matrix because the tests import the scripts and run no binary, so each leg would re-derive the same answer. 3.12 is the interpreter the campaign hosts run (av1 to av3), and `campaign.py` needs its `tomllib`.

## Fuzzing

`fuzz/` holds five libFuzzer targets, built with `-DPEREDUR_FUZZ=ON`. The `fuzzing` skill (`.claude/skills/fuzzing/SKILL.md`) has the commands. CI's debug leg compiles all five and runs none, so fuzzing is a local job.

- **`ltl_equivalence_fuzzer`.** It checks `requirement_to_ltl()` against the vendored FRET formaliser over every scope, timing and condition type, as "FRETISH scopes" in `docs/dev/fretish-scopes.md` describes. It also draws formula modes (#271), which `Requirement::to_string` prints with `while` under the in kinds, so FRET reads every sentence the target sends.
- **`implication_fuzzer`.** The rules that settle an implication without a solver drop a repair silently when wrong. The target derives a weaker candidate from a stronger one field by field, then puts every claim of `requirement_implies`, `spec_implies_by_rule` and `residual_destination` to `ltlfilt`, for FRETISH and for PSP. A refuted or undecided claim aborts. A rule that proves nothing is never wrong, so the target does not report incompleteness.
- **`parser_fuzzer`.** The first byte picks `Formula::try_parse`, `tlsf::parse`, `psp::parse_specification` or `parse_specification_json`. A parser may reject its input only with the exception its header documents, and an input it accepts must survive the round trip through the matching writer. It runs in-process and needs a large `-max_len` to reach the nesting depth of the #276 stack overflows. Its first run found `parse_specification_json` passing an unparsable `condition`, `response` or `stop` to `Formula`'s asserting constructor; `test_malformed_formula_fields_are_rejected` pins the fix.
- **`counting_fuzzer`.** It checks the bounded model counting behind semantic similarity. Guard cases compare `count_models_exhaustively`, `count_dnf_label` (with and without its CNF fallback) and, on about one input in sixteen, ganak against a truth table. Trace cases compare `count_traces` with the count of satisfying words for formulae built from propositional operators and `X`, and for full LTL check that renaming the atoms keeps the count and one more atom multiplies it by 2^k. Requirement pairs check that the conjunction counts no more than either conjunct and that the score is in [0, 1] and 1 against itself. Counts are integers below 2^60, so they are compared exactly. Its first run found two defects: `count_traces` sums runs when `ltl2tgba -D` cannot determinise, and a Buchi conjunct can count fewer prefixes than its conjunction with a safety formula. `PEREDUR_FUZZ_COUNTING_SKIP_NONDET=1` and `PEREDUR_FUZZ_COUNTING_SKIP_CONJUNCTION=1` skip them.
- **`operators_fuzzer`.** It checks the variation operators on FRETISH, TLSF and PSP against the contracts their headers and `docs/dev/operators.md` state. The operators' `RandomSource` reads the fuzz input, so libFuzzer steers every draw. A monotone rewrite and a directed slot mutation with no free rewrite must move in the asked direction. An offspring must keep its parent's slots, tombstones and locked slots, and carry formulas that reparse and draw only the specification's signals. Spot must read its `to_ltl()`, and every Stronger, Weaker or Equal that `classify_move` claims and every step of `steps_towards` must hold on the lowerings. The same draws must give the same offspring. `PEREDUR_FUZZ_SKIP`, a comma-separated list, turns off a check already known broken, so that a run can look past it.
- **`symgame_fuzzer`.** It checks the symbolic realizability backend against Spot's own synthesis, as "Symbolic realizability backend" in `docs/dev/performance.md` describes.

`ltl_equivalence_fuzzer` and `implication_fuzzer` pass every formula to `ltlfilt` on stdin and ask whether its negation is satisfiable, with no time budget. `ltl_equivalent()` folds an undecided call into "equivalent", which suits the search, but here it would hide a case.

## Coverage

"Coverage" in [`docs/building.md`](../building.md) describes `scripts/coverage_badge.py`, the `coverage` preset, the LLVM version match and how CI keeps the badge current. For a change:

- A new binary must join `BINARIES` in the script, which fails loudly when a name it holds is not built.
- Never hand-edit `docs/coverage.svg`. The `coverage` entry in CI rewrites it after a push to `main`, and the `coverage-badge` job commits it, so a pull request that moves the figure needs no badge change of its own.
- The crash handler's signal path reads as uncovered although `test_peredur_writes_a_crash_report` runs it: the handler leaves through `_exit`, which skips the profile write.
