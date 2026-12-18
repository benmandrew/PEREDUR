peredur_find_program(CPPLINT_EXE NAMES cpplint cpplint.py)
peredur_find_program(CLANG_TIDY_EXE NAMES clang-tidy)
peredur_find_program(RUN_CLANG_TIDY_EXE NAMES run-clang-tidy run-clang-tidy-14)
peredur_find_program(CPPCHECK_EXE NAMES cppcheck)

set(PEREDUR_LINT_GLOBS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/test/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.h
    # fuzz/ is compiled via a raw clang++ add_custom_command (see
    # fuzz/CMakeLists.txt), not a normal CMake target, so it has no
    # compile_commands.json entry: only cpplint/cppcheck (compile-database
    # independent) run on it, not clang-tidy below.
    ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h
)
# tools/spot-forkserver, tools/breach, tools/symgame, tools/spot-rules and tools/mtcount are
# ordinary targets with their own flags (C++20, no sanitizers, Spot's headers),
# so each has a compile command of its own and clang-tidy reads that. breach, symgame,
# spot-rules and mtcount are built everywhere; the server
# only where the build makes it, elsewhere there being no compile command and
# no Spot install in the shape it includes.
list(APPEND PEREDUR_LINT_GLOBS
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/breach/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/breach/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/symgame/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/symgame/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/spot-rules/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/spot-rules/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/mtcount/*.cpp)
if(PEREDUR_SPOT_FORKSERVER)
    list(APPEND PEREDUR_LINT_GLOBS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/spot-forkserver/*.cpp)
endif()
if(PEREDUR_BLACK_SERVER)
    list(APPEND PEREDUR_LINT_GLOBS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/black-server/*.cpp)
endif()

set(PEREDUR_LINT_CPP_GLOBS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.cpp
)
list(APPEND PEREDUR_LINT_CPP_GLOBS
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/breach/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/symgame/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/spot-rules/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/mtcount/*.cpp)
if(PEREDUR_SPOT_FORKSERVER)
    list(APPEND PEREDUR_LINT_CPP_GLOBS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/spot-forkserver/*.cpp)
endif()
if(PEREDUR_BLACK_SERVER)
    list(APPEND PEREDUR_LINT_CPP_GLOBS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/black-server/*.cpp)
endif()

# Optional allow-list restricting linting to an explicit set of files, passed
# as an absolute-path list. CI sets this on pull requests to lint only the
# files a branch changed (the full sweep runs on pushes to main); local runs
# and main-branch CI leave it empty and lint everything. A header-only change
# yields an empty CPP subset, which the clang-tidy target below treats as a
# no-op rather than letting run-clang-tidy fall back to linting the whole
# compile database.
#
# Read once and dropped from the cache: a cache entry outlived the configure it
# was passed to, so one local configure copying CI's command restricted every
# later `lint` in that tree to those files.
set(PEREDUR_LINT_FILES_OVERRIDE "${PEREDUR_LINT_FILES_OVERRIDE}")
unset(PEREDUR_LINT_FILES_OVERRIDE CACHE)

if(PEREDUR_LINT_FILES_OVERRIDE)
    # The override is every changed C++ file in the branch, so it is cut back
    # to the directories the full sweep globs: vendored experiment scripts
    # under experiments/ are never linted.
    set(PEREDUR_LINT_FILES "")
    set(PEREDUR_LINT_CPP_FILES "")
    foreach(lint_file IN LISTS PEREDUR_LINT_FILES_OVERRIDE)
        if(lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/(src|test|bench|fuzz|include)/"
           OR lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/(breach|symgame|spot-rules|mtcount)/"
           OR (PEREDUR_SPOT_FORKSERVER AND lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/")
           OR (PEREDUR_BLACK_SERVER AND lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/black-server/"))
            list(APPEND PEREDUR_LINT_FILES ${lint_file})
        endif()
        if(lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/(src|test|bench)/.*\\.cpp$"
           OR lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/(breach|symgame|spot-rules|mtcount)/.*\\.cpp$"
           OR (PEREDUR_SPOT_FORKSERVER AND lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/.*\\.cpp$")
           OR (PEREDUR_BLACK_SERVER AND lint_file MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tools/black-server/.*\\.cpp$"))
            list(APPEND PEREDUR_LINT_CPP_FILES ${lint_file})
        endif()
    endforeach()
else()
    file(GLOB_RECURSE PEREDUR_LINT_FILES CONFIGURE_DEPENDS ${PEREDUR_LINT_GLOBS})
    file(GLOB_RECURSE PEREDUR_LINT_CPP_FILES CONFIGURE_DEPENDS ${PEREDUR_LINT_CPP_GLOBS})
endif()

# --- cpplint ---

if(PEREDUR_LINT_FILES_OVERRIDE AND NOT PEREDUR_LINT_FILES)
    add_custom_target(lint-cpplint
        COMMAND ${CMAKE_COMMAND} -E echo "cpplint: no changed source files, skipping"
        COMMENT "cpplint: nothing to do"
        VERBATIM
    )
elseif(CPPLINT_EXE)
    add_custom_target(lint-cpplint
        COMMAND ${CPPLINT_EXE}
            --config=.cpplint.cfg
            --quiet
            ${PEREDUR_LINT_FILES}
        COMMENT "Running cpplint on C++ sources"
        VERBATIM
    )
else()
    add_custom_target(lint-cpplint
        COMMAND ${CMAKE_COMMAND} -E echo "cpplint was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "cpplint not available"
        VERBATIM
    )
endif()

# --- clang-tidy ---

# run-clang-tidy's positional args are source-file filter regexes matched
# against the compile database. With a changed-file allow-list, each .cpp path
# doubles as a regex matching exactly itself; otherwise use the tree-wide
# pattern.
if(PEREDUR_LINT_FILES_OVERRIDE)
    set(PEREDUR_CLANG_TIDY_FILTER ${PEREDUR_LINT_CPP_FILES})
else()
    if(PEREDUR_SPOT_FORKSERVER OR PEREDUR_BLACK_SERVER)
        set(PEREDUR_CLANG_TIDY_FILTER "^${CMAKE_CURRENT_SOURCE_DIR}/(src|test|bench|tools)/.*\\.cpp$")
    else()
        set(PEREDUR_CLANG_TIDY_FILTER "^${CMAKE_CURRENT_SOURCE_DIR}/(src|test|bench)/.*\\.cpp$")
    endif()
endif()

if(PEREDUR_LINT_FILES_OVERRIDE AND NOT PEREDUR_LINT_CPP_FILES)
    # Restricted to changed files, none of which are .cpp translation units:
    # skip rather than let run-clang-tidy fall back to the whole database.
    add_custom_target(lint-clang-tidy
        COMMAND ${CMAKE_COMMAND} -E echo "clang-tidy: no changed .cpp files, skipping"
        COMMENT "clang-tidy: nothing to do"
        VERBATIM
    )
elseif(RUN_CLANG_TIDY_EXE)
    # run-clang-tidy wrapper scripts default -clang-tidy-binary to a
    # version-suffixed name (e.g. clang-tidy-14) baked into the script
    # itself, which silently diverges from whichever "clang-tidy" resolves
    # to on PATH if multiple LLVM versions are installed (older versions can
    # be missing checks that newer .clang-tidy configs rely on). Pin it
    # explicitly to the same binary CLANG_TIDY_EXE resolved to.
    add_custom_target(lint-clang-tidy
        COMMAND ${CMAKE_COMMAND}
            -DRUN_CLANG_TIDY_EXE=${RUN_CLANG_TIDY_EXE}
            -DCLANG_TIDY_EXE=${CLANG_TIDY_EXE}
            -DBUILD_DIR=${CMAKE_BINARY_DIR}
            "-DFILES_PATTERN=${PEREDUR_CLANG_TIDY_FILTER}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/run_clang_tidy.cmake
        COMMENT "Running clang-tidy on C++ sources"
        VERBATIM
    )
elseif(CLANG_TIDY_EXE)
    add_custom_target(lint-clang-tidy
        COMMAND ${CLANG_TIDY_EXE}
            --quiet
            -p ${CMAKE_BINARY_DIR}
            ${PEREDUR_LINT_CPP_FILES}
        COMMENT "Running clang-tidy on C++ sources (single-threaded)"
        VERBATIM
    )
else()
    add_custom_target(lint-clang-tidy
        COMMAND ${CMAKE_COMMAND} -E echo "clang-tidy was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "clang-tidy not available"
        VERBATIM
    )
endif()

# --- cppcheck ---

if(PEREDUR_LINT_FILES_OVERRIDE AND NOT PEREDUR_LINT_FILES)
    add_custom_target(lint-cppcheck
        COMMAND ${CMAKE_COMMAND} -E echo "cppcheck: no changed source files, skipping"
        COMMENT "cppcheck: nothing to do"
        VERBATIM
    )
elseif(CPPCHECK_EXE)
    add_custom_target(lint-cppcheck
        COMMAND ${CPPCHECK_EXE}
            --enable=warning,style,performance,portability
            --error-exitcode=1
            --suppressions-list=${CMAKE_CURRENT_SOURCE_DIR}/.cppcheck_suppressions.txt
            --library=${CMAKE_CURRENT_SOURCE_DIR}/test/test_registry.cfg
            --quiet
            ${PEREDUR_LINT_FILES}
        COMMENT "Running cppcheck on C++ sources"
        VERBATIM
    )
else()
    add_custom_target(lint-cppcheck
        COMMAND ${CMAKE_COMMAND} -E echo "cppcheck was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "cppcheck not available"
        VERBATIM
    )
endif()

# --- gen_configs defaults ---

# Checks gen_configs.DEFAULTS against the defaults in example-config.toml.
# Unlike the linters above this ignores PEREDUR_LINT_FILES_OVERRIDE: it is a
# whole-tree check costing milliseconds.
peredur_find_program(PYTHON3_EXE NAMES python3 python)

if(PYTHON3_EXE)
    add_custom_target(lint-config-schema
        COMMAND ${PYTHON3_EXE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_config_schema.py
            --root ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Checking gen_configs defaults"
        VERBATIM
    )
else()
    add_custom_target(lint-config-schema
        COMMAND ${CMAKE_COMMAND} -E echo "python3 was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "python3 not available"
        VERBATIM
    )
endif()

# --- shared solver layers ---

# Fails when a driver applies a solver setting itself instead of through
# start_solvers (scripts/check_solver_entry.py). A whole-tree check costing
# milliseconds, like the one above.
if(PYTHON3_EXE)
    add_custom_target(lint-solver-entry
        COMMAND ${PYTHON3_EXE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_solver_entry.py
            --root ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Checking drivers go through the shared solver layers"
        VERBATIM
    )
else()
    add_custom_target(lint-solver-entry
        COMMAND ${CMAKE_COMMAND} -E echo "python3 was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "python3 not available"
        VERBATIM
    )
endif()

# --- project rules (ast-grep) ---

# The rules in tools/ast-grep/rules/ match the "Rules that fail silently" in
# CLAUDE.md that a syntax tree can show. `ast-grep test` runs each rule's
# valid and invalid cases first, so a rule that stops matching fails here.
peredur_find_program(AST_GREP_EXE NAMES ast-grep)
if(AST_GREP_EXE)
    add_custom_target(lint-ast-grep
        COMMAND ${AST_GREP_EXE} test --skip-snapshot-tests
        COMMAND ${AST_GREP_EXE} scan src include test bench tools fuzz
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Running ast-grep project rules"
        VERBATIM
    )
else()
    add_custom_target(lint-ast-grep
        COMMAND ${CMAKE_COMMAND} -E echo "ast-grep was not found on PATH; lint runs inside nix develop"
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "ast-grep not available"
        VERBATIM
    )
endif()

# --- aggregate ---

add_custom_target(lint)
add_dependencies(lint lint-cpplint lint-clang-tidy lint-cppcheck lint-config-schema
                 lint-solver-entry lint-ast-grep)
