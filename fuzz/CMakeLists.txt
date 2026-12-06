# The libFuzzer runtime (-fsanitize=fuzzer) is a clang/compiler-rt feature
# with no GCC equivalent. Linking a clang+libFuzzer object against the GCC-built,
# ASan/UBSan-instrumented libraries of the debug preset works; Spot comes from
# the shared third-party install whichever compiler built the tree.
peredur_find_program(PEREDUR_FUZZ_CLANGXX NAMES clang++)
if(NOT PEREDUR_FUZZ_CLANGXX)
    message(FATAL_ERROR
        "PEREDUR_FUZZ requires a clang++ with libFuzzer support on PATH; "
        "none found. Install one (e.g. a system clang package) or disable "
        "with -DPEREDUR_FUZZ=OFF.")
endif()

# A fuzzer over PEREDUR's own code. Two ways to build one:
#
# - Under the `fuzz` preset (PEREDUR_FUZZ_INSTRUMENTED), the whole tree is
#   built by clang with -fsanitize=fuzzer-no-link, so libFuzzer sees the
#   branches taken inside peredur_core and peredur_fitness and steers towards
#   new ones. The fuzzer is an ordinary executable linked with
#   -fsanitize=fuzzer. This is the build to run.
# - Under any other preset, a raw clang++ call compiles the fuzzer's own file
#   with libFuzzer and links the libraries that preset built, uninstrumented.
#   libFuzzer then sees only the harness's branches. CI's debug leg uses this
#   to keep the targets compiling with GCC-built libraries.
#
# The target is named fuzz_<name>, apart from the binary <name>_fuzzer: Ninja
# would otherwise emit a phony fuzz/<name>_fuzzer that collides with the output
# file.
option(PEREDUR_FUZZ_INSTRUMENTED
    "Build the fuzzers as executables of a tree built with -fsanitize=fuzzer-no-link (the fuzz preset)"
    OFF)
if(PEREDUR_FUZZ_INSTRUMENTED AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "PEREDUR_FUZZ_INSTRUMENTED needs the tree built by clang; use the "
        "fuzz preset.")
endif()

# peredur_fitness links peredur_spot_rules, and through it Spot, privately: the
# raw clang++ call below has to name them itself.
set(_fuzz_platform_libs "")
if(NOT APPLE)
    set(_fuzz_platform_libs -latomic)
endif()

set(PEREDUR_FUZZERS ltl_equivalence implication parser counting formula operators)

function(peredur_add_fuzzer name)
    set(_binary "${CMAKE_CURRENT_BINARY_DIR}/${name}_fuzzer")
    set(_source "${CMAKE_CURRENT_SOURCE_DIR}/${name}_fuzzer.cpp")
    if(PEREDUR_FUZZ_INSTRUMENTED)
        add_executable(fuzz_${name} "${_source}")
        set_target_properties(fuzz_${name} PROPERTIES OUTPUT_NAME "${name}_fuzzer")
        target_link_libraries(fuzz_${name} PRIVATE
            peredur_formaliser peredur_fitness peredur_core)
        # src/ for the internal headers some targets check (formula_key,
        # prop_formula internals), as the test binary has it.
        target_include_directories(fuzz_${name} PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
        return()
    endif()
    add_custom_command(
        OUTPUT "${_binary}"
        COMMAND "${PEREDUR_FUZZ_CLANGXX}"
                -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror
                -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
                "-I${CMAKE_SOURCE_DIR}/include"
                "-I${CMAKE_SOURCE_DIR}/src"
                -isystem "${nlohmann_json_SOURCE_DIR}/include"
                -isystem "${eigen_SOURCE_DIR}"
                "${_source}"
                "$<TARGET_FILE:peredur_formaliser>"
                "$<TARGET_FILE:peredur_fitness>"
                "$<TARGET_FILE:peredur_spot_rules>"
                "$<TARGET_FILE:peredur_core>"
                "${SPOT_INSTALL_DIR}/lib/libspot.a"
                "${SPOT_INSTALL_DIR}/lib/libbddx.a"
                ${_fuzz_platform_libs}
                -o "${_binary}"
        DEPENDS "${_source}" "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_support.hpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_check.hpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/fretish_check.hpp"
                peredur_formaliser peredur_fitness peredur_spot_rules
                peredur_core
        COMMENT "Building ${name}_fuzzer with ${PEREDUR_FUZZ_CLANGXX} (libFuzzer)"
        VERBATIM
    )
    add_custom_target(fuzz_${name} ALL DEPENDS "${_binary}")
endfunction()

foreach(_fuzzer IN LISTS PEREDUR_FUZZERS)
    peredur_add_fuzzer(${_fuzzer})
endforeach()

# The exhaustive sweep behind ltl_equivalence_fuzzer (fretish_sweep.cpp): an
# ordinary program over the same check, which ends once every case has passed.
# Target fuzz_fretish_sweep, binary fretish_sweep, for the reason above.
set(_sweep_source "${CMAKE_CURRENT_SOURCE_DIR}/fretish_sweep.cpp")
if(PEREDUR_FUZZ_INSTRUMENTED)
    add_executable(fuzz_fretish_sweep "${_sweep_source}")
    set_target_properties(fuzz_fretish_sweep PROPERTIES OUTPUT_NAME fretish_sweep)
    target_link_libraries(fuzz_fretish_sweep PRIVATE
        peredur_formaliser peredur_fitness peredur_core)
else()
    set(_sweep_binary "${CMAKE_CURRENT_BINARY_DIR}/fretish_sweep")
    add_custom_command(
        OUTPUT "${_sweep_binary}"
        COMMAND "${PEREDUR_FUZZ_CLANGXX}"
                -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror
                -fsanitize=address,undefined -fno-sanitize-recover=all
                "-I${CMAKE_SOURCE_DIR}/include"
                -isystem "${nlohmann_json_SOURCE_DIR}/include"
                "${_sweep_source}"
                "$<TARGET_FILE:peredur_formaliser>"
                "$<TARGET_FILE:peredur_fitness>"
                "$<TARGET_FILE:peredur_spot_rules>"
                "$<TARGET_FILE:peredur_core>"
                "${SPOT_INSTALL_DIR}/lib/libspot.a"
                "${SPOT_INSTALL_DIR}/lib/libbddx.a"
                ${_fuzz_platform_libs}
                -o "${_sweep_binary}"
        DEPENDS "${_sweep_source}" "${CMAKE_CURRENT_SOURCE_DIR}/fretish_check.hpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_check.hpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_support.hpp"
                peredur_formaliser peredur_fitness peredur_spot_rules
                peredur_core
        COMMENT "Building fretish_sweep with ${PEREDUR_FUZZ_CLANGXX}"
        VERBATIM
    )
    add_custom_target(fuzz_fretish_sweep ALL DEPENDS "${_sweep_binary}")
endif()

# The differential fuzzer for the symbolic realizability backend. The game's
# source is compiled in with coverage, so libFuzzer steers towards its rarer
# branches; Spot is linked uninstrumented. Needs C++20 for Spot's headers.
set(PEREDUR_SYMGAME_FUZZ_BINARY "${CMAKE_CURRENT_BINARY_DIR}/symgame_fuzzer")
set(PEREDUR_SYMGAME_FUZZ_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/symgame_fuzzer.cpp"
    "${CMAKE_SOURCE_DIR}/tools/symgame/symgame.cpp")
add_custom_command(
    OUTPUT "${PEREDUR_SYMGAME_FUZZ_BINARY}"
    COMMAND "${PEREDUR_FUZZ_CLANGXX}"
            -std=c++20 -O1 -g -Wall -Wextra -Wpedantic -Werror
            -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
            "-I${CMAKE_SOURCE_DIR}/tools/symgame"
            -isystem "${SPOT_INSTALL_DIR}/include"
            ${PEREDUR_SYMGAME_FUZZ_SOURCES}
            "${SPOT_INSTALL_DIR}/lib/libspot.a"
            "${SPOT_INSTALL_DIR}/lib/libbddx.a"
            ${_fuzz_platform_libs}
            -o "${PEREDUR_SYMGAME_FUZZ_BINARY}"
    DEPENDS ${PEREDUR_SYMGAME_FUZZ_SOURCES}
            "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_check.hpp"
            "${CMAKE_SOURCE_DIR}/tools/symgame/symgame.hpp"
    COMMENT "Building symgame_fuzzer with ${PEREDUR_FUZZ_CLANGXX} (libFuzzer)"
    VERBATIM
)
add_custom_target(fuzz_symgame ALL DEPENDS "${PEREDUR_SYMGAME_FUZZ_BINARY}")
