# Build, lint and docs tooling

The developer side of the build: preset flags, lint caching, CI, git hooks and the documentation site. Build instructions are in [`docs/building.md`](../building.md).

## Build

[`docs/building.md`](../building.md) is the one source for building: the Nix and non-Nix workflows, the six presets and their build directories, incremental builds and installing. This section keeps what matters when changing the build itself.

The release and bench presets set no `CMAKE_CXX_FLAGS`. Their former `-Wall -Werror` reached cpptrace's feature probes, `HAS_UNWIND` and `HAS_CXX_EXCEPTION_TYPE`, which failed under it, and CMake cached the failed results. `-Werror` on in-tree targets comes from `cmake/warnings.cmake` instead. On an older tree the root `CMakeLists.txt` clears that exact cached value and both probe results once.

Worktrees share compile work and object storage through ccache (`cmake/ccache.cmake`). The launcher maps each build directory to `.` in the debug info, so a translation unit hashes the same in every worktree, and it sets `CCACHE_HARDLINK`, so every worktree holding the same object shares one inode with the cache. A hard-linked entry cannot be compressed, and several worktrees on different branches need room: at the 5 GB default the cache was evicting entries before a second tree reached them, so the dev box runs with `ccache -M 25G`. Fetching an object refreshes the shared inode's modification time, so a build in one worktree can make ninja relink another without recompiling it.

`cmake/debug_compression.cmake` compresses debug sections with `-gz=zlib` in the Debug and RelWithDebInfo configurations. Debug info is about 85% of a debug executable, and every driver and test executable links its own copy of the static libraries. On the debug preset, compression cuts the build directory from about 1.9 GB to 781 MB and `peredur` from 122 MB to 56 MB. Crash logs keep their `file:line` frames, since cpptrace's libdwarf reads compressed sections. `-gsplit-dwarf` saved less (1.3 GB) and lost those frames, because the `.dwo` files are found only from inside the build directory. The Nix clang is built without zstd, so `-gz=zstd` fails under `-Werror`.

## Lint & Format

```sh
cmake --build build --target lint          # cpplint + clang-tidy + cppcheck + config parity + ast-grep
cmake --build build --target lint-cpplint
cmake --build build --target lint-clang-tidy
cmake --build build --target lint-cppcheck
cmake --build build --target lint-config-schema
cmake --build build --target lint-solver-entry   # drivers go through start_solvers
cmake --build build --target lint-ast-grep       # project rules in tools/ast-grep/rules/

cmake --build build --target format        # apply clang-format in-place
cmake --build build --target format-ci     # dry-run (fails if unformatted)
```

clang-tidy results are cached through ctcache whenever it is on PATH, as the dev shell puts it. The cache lives in `<build-dir>/ctcache`, gitignored and per preset; `CTCACHE_DIR` overrides it, which CI sets so `actions/cache` can restore it.

ctcache's hash leaves out the clang-tidy binary, so CI's cache key and its restore prefix both carry the clang-tidy version, read from the dev shell. Without it a toolchain bump would replay the old version's clean results for every unchanged translation unit. The cached path is all of `.ctcache`, so it still matches when results are filed under a per-version subdirectory.

`lint-ast-grep` runs `ast-grep test` then `ast-grep scan` from the repository root, reading `sgconfig.yml`. The rules in `tools/ast-grep/rules/` enforce the "Rules that fail silently" in `CLAUDE.md` that a syntax tree can show: two `RandomSource` draws whose order the compiler chooses (call arguments, arithmetic operands), raw `pipe`/`pipe2` outside `make_cloexec_pipe`, `fork`/`posix_spawn`/`system`/`popen` outside `src/runner/process.cpp` (plus the crash handler, the fork server and the process tests), `"-f"` string literals (formulas go on stdin), `std::rand`/`std::random_device` outside the seeding site in `src/repair/driver.cpp`, best fitness read as `population[0]` outside tests, and `\r` or escape codes not guarded by `stdout_is_tty()` or `stderr_is_tty()`.

Each rule has valid and invalid cases in `tools/ast-grep/rule-tests/`, so a rule that stops matching fails the target. Rules at severity `error` fail the scan; `warning` rules report only. A change to `sgconfig.yml` or `tools/ast-grep/` promotes CI to a full lint sweep, as a change to `.clang-tidy` does.

clang-tidy also runs `clang-analyzer-*` (minus `optin.performance.Padding`, which flags only the single `Config` instance), `concurrency-mt-unsafe` (glibc set), and selected `misc-*` and `cppcoreguidelines-*` checks; `.clang-tidy` lists them. `misc-const-correctness` reads one template instantiation, so a variable mutated only under `if constexpr`, or moved only in another instantiation, needs restructuring or a `NOLINT` with the reason. `cppcoreguidelines-missing-std-forward` is off, because every hit was a callable invoked repeatedly.

`cmake/warnings.cmake` adds `-Wconversion -Wsign-conversion -Wnon-virtual-dtor -Wold-style-cast -Wcast-qual -Wformat=2 -Wimplicit-fallthrough -Wnull-dereference` to every compiler, `-Wshadow` on clang only (GCC's flags a scoped enumerator that shares a type's name), and `-Wduplicated-cond` on GCC. Three GCC flags stay out. `-Wduplicated-branches` hangs under `-fsanitize=undefined` on long `<<` chains (GCC PR 82952, exponential in chain length: an 18-link chain took 38 s under `-fsanitize=vptr`). `-Wlogical-op` flags `errno == EAGAIN || errno == EWOULDBLOCK`. `-Wuseless-cast` flags casts needed where `uint64_t` or `pid_t` differ (macOS).

The `debug` preset defines `_GLIBCXX_ASSERTIONS`, which bounds-checks `operator[]`, `front()` and `back()` in libstdc++. libc++ needs no define: the Nix clang wrapper already sets `_LIBCPP_HARDENING_MODE` to the fast mode, and defining it again fails `-Wmacro-redefined`.

CI runs on Linux. `.github/workflows/macos.yml` runs `cmake --workflow --preset debug` under `nix develop` on `macos-latest` once a week, on manual dispatch, and on a push to `main` that touches the build files, `flake.*` or `src/runner/`, and is the only CI coverage of the Darwin branches. Pull requests run CI's `debug` and `tsan` legs and no macOS, Docker or `release` job; those three run after the merge. CI's third-party cache entries hold only the installed tools: `scripts/prune_third_party.sh` deletes `downloads/`, any leftover `spot_src` or `work/` directory, and `*.a` and `*.la` files as each job's last step, keeping the install prefixes and their markers. It keeps Spot's `libspot.a` and `libbddx.a`, which `tools/symgame` and `tools/mtcount` link, and the archives under `spot/forkserver/`, which `tools/spot-forkserver` links; `cmake/spot.cmake` rebuilds Spot when any of them is missing. `actions/cache` cannot do this with `!` patterns, because it hands `tar` the directories it matched and `tar` recurses into them. Their keys hash `flake.lock` and `flake.nix` as well as the three tool modules and `cmake/third_party.cmake`.

The same checks run from the tracked `.githooks/pre-commit`. Its format check runs clang-format on the staged contents of each staged C++ file (`git show :<file>`), so a partly staged file is checked as it will be committed; cpplint and cppcheck still read the working tree. Git does not clone hooks, so `cmake/githooks.cmake` sets `core.hooksPath` at configure time, the hooks needing build targets anyway. Edit hooks in `.githooks/`, never `.git/hooks/`. `git commit --no-verify` bypasses one; CI is the real enforcement.

## Docs

Every header in `include/` needs a `.rst` page under `docs/api/` and an entry in `docs/index.rst` before committing. `src/` is deliberately not published.

Breathe matches a `doxygenfile::` name with no slash against the file's basename, and one with a slash against the end of its path. A basename that two headers share gives the warning "Found multiple matches for file", so each such page names its directory: `filter/implication.hpp`, `tlsf/specification.hpp`, and `include/requirement.hpp` for the top-level header that `psp/requirement.hpp` repeats. The warning comes from Sphinx, not Doxygen, so `WARN_AS_ERROR` does not catch it and the docs build still succeeds.

Only `///` reaches Doxygen. Its text goes through Doxygen's comment parser, so a bare `<input>` parses as an HTML tag and `WARN_AS_ERROR` fails the build; wrap it in backticks.

`-DPEREDUR_DOCS_ONLY=ON` configures the `docs` target alone, then returns before the third-party tools, the FetchContent dependencies and every compiled target. The site that embeds these docs configures this way, because a full configure builds Spot from cold on each new commit, and its CI measured 785–880 s for that step against about 20 s without it. `nix build .#docs` runs the same configure in the sandbox and leaves the HTML in `result/`. Its source is a `lib.fileset` of the files that configure reads, so a commit that touches neither `include/` nor the Sphinx sources under `docs/` keeps the same store path. A file the docs start to read has to join `docsSrc` in `flake.nix`, or the sandbox build cannot see it.

Maths is `\f$ ... \f$` / `\f[ ... \f]`, rendered by KaTeX with nothing fetched at view time. `sphinxcontrib-katex` points `katex_css_path` at a CDN, so `cmake/docs.cmake` stages `katex.min.css` and its fonts into `_static/katex/` and `docs/conf.py.in` overrides the path. The stylesheet resolves its fonts relatively, so the two must share a directory.
