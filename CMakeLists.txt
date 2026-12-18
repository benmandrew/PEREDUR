cmake_minimum_required(VERSION 3.21)

# The release and bench presets once set CMAKE_CXX_FLAGS to exactly this. It
# reached cpptrace's feature probes, which fail under -Werror, and the failed
# results are cached; a preset cannot remove a cache entry, so an older tree is
# cleared here once. -Werror on our own targets comes from cmake/warnings.cmake.
if("$CACHE{CMAKE_CXX_FLAGS}" STREQUAL "-Wall -Werror")
    message(STATUS "Clearing the CMAKE_CXX_FLAGS an older preset set, and the "
                   "cpptrace probes it failed")
    set(CMAKE_CXX_FLAGS "" CACHE STRING "" FORCE)
    unset(HAS_CXX_EXCEPTION_TYPE CACHE)
    unset(HAS_UNWIND CACHE)
endif()

project(peredur VERSION 0.1.0 LANGUAGES CXX)

enable_testing()

# Before PEREDUR_THIRD_PARTY_DIR is first set: it tells a tree configured
# before this file existed from a fresh one.
include(cmake/find_tool.cmake)

# The docs target needs Doxygen, Sphinx and KaTeX, and none of the code. A
# caller that only builds the docs, such as the site that embeds them, sets
# this to skip the third-party tools (Spot alone cost the site's CI 785-880 s
# per cold build), the FetchContent dependencies, and every compiled target.
option(PEREDUR_DOCS_ONLY "Configure the docs target and nothing else" OFF)
if(PEREDUR_DOCS_ONLY)
    include(cmake/docs.cmake)
    return()
endif()

# Spot, black and ganak are spawned as subprocesses and nothing links against
# them, so their trees carry none of a preset's flags -- every preset builds a
# byte-equivalent copy. Hoisting the location behind a variable lets a caller
# point every preset at one tree; CI does, so its four matrix legs share a
# single cached copy rather than building Spot four times under four keys. The
# default keeps each build directory self-contained, except in a linked git
# worktree, which shares the main checkout's build/third_party: a fresh worktree
# would otherwise rebuild Spot, and the install lock in cmake/third_party.cmake
# already makes the sharing safe.
set(_peredur_third_party_default "${CMAKE_BINARY_DIR}/third_party")
execute_process(
    COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse --path-format=absolute
            --git-dir --git-common-dir
    OUTPUT_VARIABLE _peredur_git_dirs
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _peredur_git_result
    ERROR_QUIET)
if(_peredur_git_result EQUAL 0)
    string(REPLACE "\n" ";" _peredur_git_dirs "${_peredur_git_dirs}")
    list(GET _peredur_git_dirs 0 _peredur_git_dir)
    list(GET _peredur_git_dirs 1 _peredur_git_common_dir)
    get_filename_component(_peredur_git_common_name
        "${_peredur_git_common_dir}" NAME)
    if(NOT _peredur_git_dir STREQUAL _peredur_git_common_dir
       AND _peredur_git_common_name STREQUAL ".git")
        get_filename_component(_peredur_main_checkout
            "${_peredur_git_common_dir}" DIRECTORY)
        set(_peredur_third_party_default
            "${_peredur_main_checkout}/build/third_party")
    endif()
endif()
set(PEREDUR_THIRD_PARTY_DIR "${_peredur_third_party_default}" CACHE PATH
    "Directory holding the built Spot, black and ganak trees")
message(STATUS "Third-party tools: ${PEREDUR_THIRD_PARTY_DIR}")

include(cmake/ganak.cmake)
include(cmake/spot.cmake)
include(cmake/black.cmake)
# After the tool modules, which pass a launcher through to their sub-builds as a
# single word and could not take this one.
include(cmake/ccache.cmake)
include(cmake/debug_compression.cmake)
include(cmake/dependencies.cmake)
include(cmake/version.cmake)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PEREDUR_TSAN "Build with ThreadSanitizer" OFF)
if(PEREDUR_TSAN)
    # setarch is util-linux. macOS disables ASLR for a child through the
    # debugger rather than the loader, so there is no equivalent wrapper to
    # substitute here; TSan runs without the shadow-memory guarantee that
    # -R buys, and reports it as a mapping failure when it matters.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(CMAKE_CROSSCOMPILING_EMULATOR
            "setarch" "${CMAKE_SYSTEM_PROCESSOR}" "-R"
            CACHE STRING "Disable ASLR for TSan shadow memory" FORCE)
        message(STATUS "TSan: wrapping tests with setarch ${CMAKE_SYSTEM_PROCESSOR} -R (ASLR disabled)")
    else()
        message(STATUS "TSan: no setarch on ${CMAKE_SYSTEM_NAME}; tests run with ASLR enabled")
    endif()
else()
    # Cached with FORCE above, so without this a tree that once had TSan on
    # keeps wrapping every test in setarch after it is turned off.
    unset(CMAKE_CROSSCOMPILING_EMULATOR CACHE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(peredur_core STATIC)
target_sources(peredur_core PRIVATE
    src/formula_key.cpp
    src/prop_formula/canonical.cpp
    src/prop_formula/cnf.cpp
    src/prop_formula/core.cpp
    src/prop_formula/dimacs_api.cpp
    src/prop_formula/parser.cpp
    src/prop_formula/render.cpp
    src/prop_formula/rewrite.cpp
    src/fingerprint/lasso.cpp
    src/prop_formula/similarity.cpp
    src/prop_formula/simplify.cpp
    src/prop_formula/transform.cpp
    src/profile.cpp
    src/psp/lowering.cpp
    src/psp/requirement.cpp
    src/requirement.cpp
    src/spectra/formulas.cpp
    src/spectra/lowering.cpp
    src/spectra/parser.cpp
    src/spectra/reader.cpp
    src/tlsf/lexer.cpp
    src/tlsf/parser.cpp
    src/tlsf/specification.cpp
    src/tlsf/writer.cpp
    src/version.cpp
)
target_include_directories(peredur_core PUBLIC include)
# src is on the path for peredur_core's own sources alone, so an internal
# header can be named from another directory under src/ ("prop_formula/
# internal.hpp" from src/fingerprint/lasso.cpp resolves relative to src/ without
# it). include/ stays the published surface; nothing outside this target may
# reach src/ this way.
target_include_directories(peredur_core PRIVATE src)
# Only version.cpp includes the generated header, so a new commit recompiles
# one translation unit rather than the whole tree.
target_include_directories(peredur_core PRIVATE "${PEREDUR_VERSION_HEADER_DIR}")
add_dependencies(peredur_core peredur_version_header)
target_link_libraries(peredur_core PUBLIC nlohmann_json::nlohmann_json)
# Include nlohmann as a system directory so clang-tidy skips warnings inside it.
target_include_directories(peredur_core SYSTEM PUBLIC ${nlohmann_json_SOURCE_DIR}/include)

add_library(peredur_fitness STATIC)
target_sources(peredur_fitness PRIVATE
    src/fitness/function.cpp
    src/runner/atom_names.cpp
    src/runner/black.cpp
    src/runner/controller_store.cpp
    src/runner/decided_index.cpp
    src/runner/ganak.cpp
    src/runner/ltlfilt.cpp
    src/runner/process.cpp
    src/runner/realizability_memo.cpp
    src/runner/spot.cpp
    src/runner/breach.cpp
    src/runner/symbolic.cpp
    src/runner/tool_paths.cpp
    src/runner/tool_server.cpp
    src/solver_calls.cpp
    src/thread_pool.cpp
    src/filter/bloat.cpp
    src/filter/correctness.cpp
    src/filter/implication.cpp
    src/filter/implication_check.cpp
    src/filter/vacuity.cpp
    src/filter/well_separation.cpp
    src/fitness/dnf_count.cpp
    src/fitness/exhaustive_count.cpp
    src/fitness/model_counter.cpp
    src/fitness/semantic_similarity.cpp
    src/fitness/status.cpp
    src/fitness/syntactic_similarity.cpp
    src/fitness/trace_counter.cpp
    src/fitness/transfer_matrix.cpp
    src/genetic/accumulator.cpp
    src/genetic/deadline.cpp
    src/genetic/crossover.cpp
    src/genetic/breach_tiebreak.cpp
    src/genetic/demotion.cpp
    src/genetic/diversity.cpp
    src/genetic/generation.cpp
    src/genetic/formula_sites.cpp
    src/genetic/monotone.cpp
    src/genetic/mutation.cpp
    src/genetic/nsga2.cpp
    src/genetic/order_crossover.cpp
    src/genetic/climb.cpp
    src/genetic/order_moves.cpp
    src/genetic/pipeline.cpp
    src/genetic/simplify.cpp
    src/tlsf/fitness.cpp
    src/tlsf/mutation.cpp
    src/tlsf/crossover.cpp
    src/tlsf/filter.cpp
    src/fingerprint/prefilter.cpp
    src/tlsf/mucs.cpp
    src/tlsf/guarantee_parts.cpp
    src/tlsf/implication.cpp
    src/tlsf/order_moves.cpp
    src/tlsf/document.cpp
    src/tlsf/pipeline.cpp
    src/genetic/filter_report.cpp
    src/genetic/output_gate.cpp
    src/tlsf/repair_modes.cpp
    src/tlsf/repair_output.cpp
    src/config_io.cpp
    src/driver_support.cpp
    src/repair_steps.cpp
    src/psp/filter.cpp
    src/psp/fitness.cpp
    src/psp/implication.cpp
    src/psp/mutation.cpp
    src/psp/order_moves.cpp
    src/psp/pipeline.cpp
    src/psp/seeding.cpp
    src/tlsf/seeding.cpp
    src/spectra/seeding.cpp
    src/psp/serialisation.cpp
)
target_include_directories(peredur_fitness PUBLIC include)
# As peredur_core does, and for the same reason: src/tlsf/filter.cpp names
# "fingerprint/lasso.hpp", which lives under src/ because it is not published.
target_include_directories(peredur_fitness PRIVATE src)
target_link_libraries(peredur_fitness PUBLIC peredur_core tomlplusplus::tomlplusplus)
target_compile_definitions(peredur_fitness PRIVATE
    GANAK_EXECUTABLE_PATH="${GANAK_EXECUTABLE}"
    SPOT_BIN_DIR="${SPOT_BIN_DIR}"
    BLACK_EXECUTABLE_PATH="${BLACK_EXECUTABLE}"
)
# Spot's syntactic implication in process, behind the TLSF implication rule
# (src/tlsf/implication.cpp).
add_subdirectory(tools/spot-rules)
target_link_libraries(peredur_fitness PRIVATE peredur_spot_rules)

# The trace counter of scripts/similarity.py's semsim (tools/mtcount).
add_subdirectory(tools/mtcount)

# The symbolic realizability backend (tools/symgame), built everywhere Spot is.
add_subdirectory(tools/symgame)
target_compile_definitions(peredur_fitness PRIVATE
    SYMGAME_PATH="$<TARGET_FILE:symgame>")
add_dependencies(peredur_fitness symgame)

# The breach tie-break's tool (tools/breach), built everywhere Spot is.
add_subdirectory(tools/breach)
target_compile_definitions(peredur_fitness PRIVATE
    BREACH_PATH="$<TARGET_FILE:breach>")
add_dependencies(peredur_fitness breach)

# The fork server (tools/spot-forkserver), where it is built. Without the
# definition, runtime.spot_server reads as unavailable and every Spot query
# runs as an exec.
if(PEREDUR_SPOT_FORKSERVER)
    add_subdirectory(tools/spot-forkserver)
    target_compile_definitions(peredur_fitness PRIVATE
        SPOT_SERVER_PATH="$<TARGET_FILE:spot-forkserver>")
    add_dependencies(peredur_fitness spot-forkserver)
endif()

# The black server (tools/black-server), where it is built. Without the
# definition, runtime.black_server reads as unavailable and every black query
# runs as an exec.
if(PEREDUR_BLACK_SERVER)
    add_subdirectory(tools/black-server)
    target_compile_definitions(peredur_fitness PRIVATE
        BLACK_SERVER_PATH="$<TARGET_FILE:black-server>")
    add_dependencies(peredur_fitness black-server)
endif()

# Defaults to the vendored copy (vendor/fretCLI.main.js, see vendor/README.md
# for provenance); override with
# `cmake -DFORMALISER_SCRIPT_PATH=/path/to/fretCLI.main.js` to point at a
# different copy. Still fails configure rather than deferring to the
# assert()/hang at runtime that a silently missing path causes (assert() is
# a no-op in NDEBUG builds, so the release and relwithdebinfo presets would
# otherwise spawn `node` with an empty script argument and hang indefinitely
# instead of failing fast) — this only fires now if the vendored file itself
# goes missing or an override is explicitly cleared.
if(NOT DEFINED FORMALISER_SCRIPT_PATH)
    set(FORMALISER_SCRIPT_PATH "${CMAKE_SOURCE_DIR}/vendor/fretCLI.main.js"
        CACHE FILEPATH "Path to fretCLI.main.js (formalize --batch)")
endif()
if(NOT FORMALISER_SCRIPT_PATH)
    message(FATAL_ERROR
        "FORMALISER_SCRIPT_PATH is not set. Configure with "
        "-DFORMALISER_SCRIPT_PATH=/path/to/fretCLI.main.js")
endif()

# The FRET formaliser is a test oracle: the tests and the fuzzer check the
# hand-written LTL lowering against it, and no binary calls it. It is a library
# of its own so that nothing shipped links it.
add_library(peredur_formaliser STATIC src/runner/formaliser.cpp)
target_include_directories(peredur_formaliser PRIVATE src)
target_link_libraries(peredur_formaliser PUBLIC peredur_fitness)
target_compile_definitions(peredur_formaliser PRIVATE
    FORMALISER_SCRIPT_PATH="${FORMALISER_SCRIPT_PATH}")

add_executable(peredur
    src/main.cpp
    src/config/reference.cpp
    src/crash/crash_handler.cpp
    src/repair/cli.cpp
    src/repair/driver.cpp
    src/repair/evolution.cpp
    src/repair/manifest.cpp
    src/repair/reports.cpp
    src/repair/termination.cpp
)
target_link_libraries(peredur PRIVATE peredur_fitness cpptrace::cpptrace)
# The FRETISH driver reaches src/filter/streaming_maximal.hpp and the
# fingerprint prefilter behind it, as maximal does below.
target_include_directories(peredur PRIVATE src)

# schemas/config-schema.json and example-config.toml are generated from
# k_config_keys; the config_reference test fails while either is stale.
add_custom_target(config-reference
    COMMAND peredur --write-config-reference ${CMAKE_SOURCE_DIR}
    COMMENT "Writing schemas/config-schema.json and example-config.toml"
    VERBATIM
)

add_executable(signal_tracer src/crash/signal_tracer.cpp)
target_link_libraries(signal_tracer PRIVATE cpptrace::cpptrace)

add_executable(compare src/compare.cpp)
target_link_libraries(compare PRIVATE peredur_fitness)

# The FRETISH fingerprint tool of 2026-10-01-fretish-frontier-approx, which a
# `kind = "fingerprint"` campaign phase runs (scripts/fingerprint_members.py).
# Kept verbatim beside that script rather than under src/, so lint never
# reads it. Out of `all`, so the default build and the version check never
# depend on it; a campaign's build command names the target.
add_executable(fpdraw EXCLUDE_FROM_ALL scripts/fpdraw.cpp)
target_include_directories(fpdraw PRIVATE src)
target_link_libraries(fpdraw PRIVATE peredur_fitness)

# gr1-vacuity (scripts/gr1_vacuity.cpp): PEREDUR's vacuity check of one Spectra
# file, which scripts/gr1_screen.py runs on the GR(1) tools' repairs. Out of
# `all`, as fpdraw is.
add_executable(gr1-vacuity EXCLUDE_FROM_ALL scripts/gr1_vacuity.cpp)
target_include_directories(gr1-vacuity PRIVATE src)
target_link_libraries(gr1-vacuity PRIVATE peredur_fitness)

add_executable(lint-ideals src/lint_ideals.cpp)
target_link_libraries(lint-ideals PRIVATE peredur_fitness)

add_executable(realize src/realize.cpp)
target_link_libraries(realize PRIVATE peredur_fitness)

add_executable(ltl src/ltl.cpp)
target_link_libraries(ltl PRIVATE peredur_fitness)

add_executable(mucs src/mucs.cpp)
target_link_libraries(mucs PRIVATE peredur_fitness)

add_executable(maximal src/maximal.cpp)
target_link_libraries(maximal PRIVATE peredur_fitness)

# Replays a finished FRETISH run's output climb under a chosen number of step
# orders (filters.climb_orders), for the climb-diversity study. Out of `all`;
# the end-to-end tests build it.
add_executable(climb-replay EXCLUDE_FROM_ALL
    src/climb_replay.cpp
    src/repair/manifest.cpp
)
target_include_directories(climb-replay PRIVATE src)
target_link_libraries(climb-replay PRIVATE peredur_fitness)
target_compile_definitions(climb-replay PRIVATE
    PEREDUR_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/examples")

add_executable(sample-mutants src/sample_mutants.cpp)
target_link_libraries(sample-mutants PRIVATE peredur_fitness)
# The drivers that ask implication over a set reach one internal header,
# src/filter/implication_relation.hpp, so that each folds copies, prefilters
# and dispatches exactly as the others do. include/ stays the published
# surface.
foreach(relation_driver compare lint-ideals maximal)
    target_include_directories(${relation_driver} PRIVATE src)
endforeach()

# Configure installs the solvers and checks that they run; this checks again
# on every build. See cmake/check_tools.cmake.
set(PEREDUR_TOOLS_STALE_FILE "${CMAKE_BINARY_DIR}/tools-stale.stamp")
if(NOT EXISTS "${PEREDUR_TOOLS_STALE_FILE}")
    file(TOUCH "${PEREDUR_TOOLS_STALE_FILE}")
endif()
set_property(DIRECTORY APPEND PROPERTY
    CMAKE_CONFIGURE_DEPENDS "${PEREDUR_TOOLS_STALE_FILE}")
add_custom_target(tool_health ALL
    COMMAND ${CMAKE_COMMAND}
        "-DSTALE_FILE=${PEREDUR_TOOLS_STALE_FILE}"
        "-DTOOLS=ltlsynt=${SPOT_BIN_DIR}/ltlsynt|black=${BLACK_EXECUTABLE}|ganak=${GANAK_EXECUTABLE}"
        -P "${CMAKE_SOURCE_DIR}/cmake/check_tools.cmake"
    COMMENT "Checking that Spot, black and Ganak run"
    VERBATIM
)

add_subdirectory(test)

option(PEREDUR_BENCH "Build and register benchmark tests" OFF)
if(PEREDUR_BENCH)
    add_subdirectory(bench)
endif()

option(PEREDUR_FUZZ
    "Build the LTL-equivalence libFuzzer target (requires a clang++ with libFuzzer support)"
    OFF)
if(PEREDUR_FUZZ)
    add_subdirectory(fuzz)
endif()

include(cmake/install.cmake)

include(cmake/docs.cmake)
include(cmake/format.cmake)
include(cmake/lint.cmake)
include(cmake/githooks.cmake)
# Last, so it sees every target the tree defines.
include(cmake/warnings.cmake)

