# PEREDUR

C++17 genetic algorithm for repairing unrealizable FRETISH, TLSF and PSP specifications, using bounded model counting (SPOT + Ganak) for semantic similarity. Binaries: `peredur`, `realize`, `compare`, `ltl`, `mucs`, `maximal`, `lint-ideals` (run each with `--help`). `sample-mutants` is a research tool for the seeded corpus: it is not installed, no ctest suite runs it (`scripts/test_probe_seeded.py` does, when it is built), and it stays out of `BINARIES` in `scripts/coverage_badge.py`. `climb-replay` is a research tool for the climb-diversity study, out of `all` and not installed; the `driver_climb_replay` suite builds and runs it ("Output climb replay" in `docs/dev/operators.md`).

A run loads a spec, breeds offspring, filters them (dedup, bloat cap, vacuity), scores the survivors (syntactic + semantic + status), selects under NSGA-II, re-checks realizability at the output gate, applies final filters (dedup, implication), and writes `repair_N.json` plus `run.json`.

## Design notes

Detail lives in `docs/dev/`. Read the file covering an area before changing it. A reference elsewhere to a named section "of CLAUDE.md" resolves to the heading of the same name in one of these files.

| File | Sections |
|---|---|
| `docs/dev/algorithm.md` | Algorithm flow, Elitism, Maximality demotion, Diversity mechanisms, Termination modes, Run output, Generation pipeline, Parent-verdict stage, TLSF repair modes, Key types |
| `docs/dev/operators.md` | Crossover, Order crossover, Grammar fixes, Implication in the TLSF grammar, Monotone rewrites, Cloned assumptions, Assumption construction, Timing donation, Scope-aware timing moves, Removable guarantees (Locked TLSF conjuncts), Order moves, Blame-targeted slot choice, Output climb, Formula-site steps, Output climb replay, Ordered-language traits (Operators per language), Status-gated mutation direction, Distance-dependent step size, Measured feature interactions |
| `docs/dev/fretish-scopes.md` | FRETISH scopes |
| `docs/dev/spectra.md` | Mapping, Variables and bit-blasting, Locked entries, PREV and the past operators, Patterns, Refused constructs, Valid conjuncts, Seeded faults, Testing |
| `docs/dev/psp.md` | Language, What the language leaves out, The chain patterns, Lowering, Against the Dwyer table, Precedence after Q, File format, Measured orders, Implication rule, Operators, Gutting, Mechanisms on PSP, Corpus (Hand-written subjects, SYNTECH17, Seeded corpus), Lean proofs, Out of scope |
| `docs/dev/performance.md` | Cache keys, Scoring dispatch, Per-generation gate, Implication prefilter, Implication residual query, Implication model probe, Satisfiability route, Decomposition re-ask, Controller-store gate, Tool subprocesses, Spot fork server, Symbolic realizability backend, Solver calls by mechanism, Profiling |
| `docs/dev/config-and-provenance.md` | Config keys, Commit provenance, Run manifest schema versions, Where the campaign records are, Config vintage (including retired keys) |
| `docs/dev/campaigns.md` | Campaigns (the operating manual for `scripts/campaign.py`), The declaration (Declared arms), Staging a host, Launching, Scoring phases, Compare phases, Fingerprint phases, Reduce phases, Reading a run, The binary freshness gate, The queue, A tick stages its own branch, Collecting and closing, Large outputs, Testing this |
| `docs/dev/testing.md` | Tests, Python tests, Fuzzing, Coverage |
| `docs/dev/tooling.md` | Build, Lint & Format, Docs |
| `docs/dev/packaging.md` | External tools, Packaging |
| `docs/dev/site-bundle.md` | Site bundle (the docs tarball benmandrew.com embeds): Release and assets, Tarball layout, When a bundle is published |
| `docs/dev/history.md` | Dated evidence moved out of the notes above: Order crossover default, Grammar fixes, Assumption reach, Measured feature interactions, Scoring phases, Ubuntu mirror, VM testing, SPOT SAT confirmation, Run manifest schema versions (2 to 62), Config vintage (rows before 2026-10-29) |

## Build, test, lint

```sh
nix develop
cmake --workflow --preset debug      # ASAN+UBSAN, build/: configure + build + test
cmake --workflow --preset release    # build-release/
cmake --build build                  # incremental

ctest --preset debug [-R <regex>]

cmake --build build --target lint    # cpplint + clang-tidy + cppcheck + ast-grep + gen_configs defaults
cmake --build build --target format  # format-ci for a dry run
```

Tests use `expect`/`fail` from `test/test_support.hpp` and register themselves with `TEST(name)` from `test/test_registry.hpp`, one suite per file. Hooks live in `.githooks/`; edit them there.

## Code style

- C++17, `-Wall -Wextra -Wpedantic -Werror` on all targets. Run `format` before committing.
- Comments only where the why is non-obvious.
- `assert()` for internal invariants; `throw` only at API boundaries.
- Arithmetic on `Count` goes through `count_add_overflow` / `count_mul_overflow`, asserting on the flag.
- Dispatch on `std::variant` with `std::visit` and `if constexpr` branches, not `std::get_if` chains.
- Lint suppressions are path-scoped or an inline `NOLINT` with a reason. A blanket one hides every future instance.

## Rules that fail silently

### Determinism

- Never pass two `RandomSource` draws as arguments of one call: gcc and clang evaluate them in opposite orders. Sequence each draw into a local.
- Breeding stays one pipeline stage. Splitting crossover from mutation reorders every draw after the first.
- A new probability arm reads its probability before touching the `RandomSource`, so at 0 it costs no draw. `golden_config()` in `test/genetic/determinism_tests.cpp` pins every such key explicitly.
- The Global-scope FRETISH lowering stays byte-identical; `test_global_scope_lowering_is_unchanged` pins it.
- PSP work leaves every FRETISH and TLSF output byte-identical: a PSP change that moves a FRETISH or TLSF golden has a bug.

### Config and output

- A new TOML key is a field in its section's struct under `include/config/` (named as the key, less `_ms` on a `std::chrono` field) and one row in `k_config_keys` (`src/config/keys.hpp`), reached by `config_field<&Config::section, &SectionConfig::key>()`; the row drives the parser, the key spec and `config_json()`. A new enum type goes in `include/config/enums.hpp` and also needs its `EnumNames` array in `src/config/enum_names.hpp` and a `ConfigField` alternative in `ConfigMember`. Code that reads one section takes that section's struct, not `Config`, and a header that only passes a `Config` on forward-declares it. Its row carries the schema description and template comment; regenerate `schemas/config-schema.json` and `example-config.toml` with `cmake --build build --target config-reference` (the `config_reference` test fails while they are stale). A key in `DEFAULTS` in `scripts/gen_configs.py` is spelt as the TOML key it mirrors, or is in `GEN_CONFIGS_EXEMPT` in `scripts/check_config_schema.py`.
- Moving a C++ default changes what every archived config means: record it under "Config vintage" in `docs/dev/config-and-provenance.md`. Removing a key retires the sweeps and runner profiles that emit it.
- A new `--diagnostics` counter also joins `write_run_manifest` and bumps `k_schema_version`, with a line under "Run manifest schema versions".
- A new `peredur` flag joins the table in `src/main.cpp`, or `find_unknown_arg` rejects it.
- Anything that moves the cursor goes through `stdout_is_tty()` (`include/status_line.hpp`). Most runs are redirected to `run.log`.
- The scoring report's `N individual(s) dropped` line prints unconditionally; `run_experiments.py` parses it.
- Report best fitness as the population maximum, never `population[0]`.

### Engine

- A new `FilterKind::Correctness` filter needs a row in the correctness table, or the output gate never applies it.
- Tombstoned requirements (`m_removed`) are skipped at every read site and never erased, because slots pair by index.
- A cache storing a verdict or count keys on `formula_key::renamed()`; one storing a formula or automaton keys on `canonical()`.
- Pipes are created with `make_cloexec_pipe` (`src/posix/descriptors.hpp`), which is `pipe2(..., O_CLOEXEC)` where it exists and `pipe` plus `FD_CLOEXEC` on macOS. Nothing forks outside `src/runner/process.cpp`, with two exceptions: `tools/spot-forkserver/`, a separate single-threaded binary that `process.cpp` spawns, and `handler_fork()` in `src/crash/crash_handler.cpp`, which forks the tracer from a signal handler through the async-signal-safe `_Fork`.
- Tool paths come from `tool_path_from_env`, held in a function-local `static`.
- Formulas reach tools on stdin (`execute_and_capture_with_input`, `-F -`), never as a `-f` argument: one argv string over 128 KiB fails the exec with `E2BIG`.
- `src/psp/lowering.cpp` ports the lowering in `scripts/psp_field_orders.py`, and the tables in `src/psp/implication.cpp` transcribe that script's `docs/dev/psp-orders.json`. Changing a PSP body or wrapper means changing the script, regenerating the JSON, and rerunning `scripts/check_lean_psp_lowering.py` and `scripts/check_lean_psp_orders.py`; the `psp_lowering` and `psp_implication` suites fail while the C++ and the JSON disagree.
- Atom names are screened at load (`src/runner/atom_names.hpp`), and an unsafe one exits 1 on every driver: `ltlsynt --ins` never matches a name containing an uppercase letter, and since only `--ins` is passed, such an *input* silently becomes an output and the verdict errs towards realizable; separately, a name starting with `F`, `G` or `X` followed by a letter or `_` loses that letter to the operator (`Fail` reads as `F(ail)`). Uppercase outputs are safe, and the FRETISH path's `k_atom_prefix` (`iap_`) already blocks the second case.
- Always run `black` with a timeout (`-t <seconds>`).
- Wall-time A/B comparisons on the shared box interleave the arms per case and read a median.

### Docs and tests

- Every header in `include/` needs a `docs/api/` `.rst` page and a `docs/index.rst` toctree entry.
- A `doxygenfile::` name whose basename another header shares (`implication.hpp`, `requirement.hpp`, `specification.hpp`, `mutation.hpp`, ...) names its directory, or Sphinx warns "Found multiple matches" without failing the build (`docs/dev/tooling.md`).
- Only `///` reaches Doxygen. Wrap text like `<input>` in backticks, or `WARN_AS_ERROR` fails the docs build.
- A new suite needs its name in the table in `test/main.cpp` and in `peredur_test_suites` in `test/CMakeLists.txt`; a test registered under a suite the table lacks stops the binary, but one missing from the CMake list silently never runs under ctest. A new driver's end-to-end suite registers its tests with `TEST_IN` in `test/drivers/e2e_tests.cpp` and also needs an `add_dependencies` entry.
- Tests in one suite run in definition order, so reordering a file's `TEST`s reorders the run.
- A new binary joins `BINARIES` in `scripts/coverage_badge.py`. CI commits the regenerated badge after a push to `main`; never hand-edit `docs/coverage.svg`.

### Campaigns and provenance

- A PSP subject is registered in `scripts/run_experiments.py` in `PSP_SPECS` (hand-written, `examples/psp-*`), which joins `SPECS`. No PSP seeded corpus is tracked; `scripts/seed_corpus.py --lang psp --bases TSV` writes one. The SYNTECH subjects, used only to compare the GR(1) repair tools with PEREDUR, are the `.spectra` files in `examples/spectra-syntech/` that `realize` finds unrealisable as their folder says (`manifest.csv` there); `SYNTECH_SPECS` registers them with the prefix `st-`. Unlike the FRETISH seeded corpora, the TLSF and Spectra seeded corpora are tracked under `examples/`; the Spectra one (`examples/spectra-seeded`, prefix `ss-`) seeds faults into realisable SYNTECH files.
- Everything that acts on a campaign goes through `scripts/campaign.py`, reading `experiments/<name>/campaign.toml`. Never hand-roll an ssh launch or choose a seed range at the prompt.
- `campaign.py status` is the source of truth. Re-run it instead of recalling state, never poll in a loop, and never spawn an agent to watch a run: `enqueue` and let the tick drive it.
- `KEY_FIELDS` in `merge_experiments.py` and the resume key in `run_experiments.py` are off limits, and `commit`/`dirty` never join either. Renaming a factor directory means extending `canonical_scheme()` in both scripts.
- Never delete a `provenance/*` tag. Cut a campaign branch's tag before rebasing or splitting that branch.
- No blob over 500 KiB enters history, and nothing under `experiments/` is committed with `git add -f`. Large outputs stay untracked here and on av2 and av3 ("Large outputs" in `docs/dev/campaigns.md`); `scripts/check_blob_size.sh` enforces the limit in the pre-commit hook and in CI.
