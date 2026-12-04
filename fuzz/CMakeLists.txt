# The libFuzzer runtime (-fsanitize=fuzzer) is a clang/compiler-rt feature
# with no GCC equivalent, so these targets are built with their own clang++
# invocation via add_custom_command rather than add_executable — the rest of
# the project keeps building with whichever compiler the active preset uses
# (GCC in the debug preset). Linking a clang+libFuzzer-compiled object
# against the GCC-compiled, ASAN/UBSAN-instrumented peredur_core/
# peredur_fitness/peredur_formaliser static libraries works in practice (verified empirically)
# without needing a second, fully clang-built copy of the whole dependency
# tree (which would re-trigger SPOT's from-source ExternalProject build).
peredur_find_program(PEREDUR_FUZZ_CLANGXX NAMES clang++)
if(NOT PEREDUR_FUZZ_CLANGXX)
    message(FATAL_ERROR
        "PEREDUR_FUZZ requires a clang++ with libFuzzer support on PATH; "
        "none found. Install one (e.g. a system clang package) or disable "
        "with -DPEREDUR_FUZZ=OFF.")
endif()

# A fuzzer over PEREDUR's own code, linked against the libraries the active
# preset built. The target is named fuzz_<name>, apart from the binary
# <name>_fuzzer: Ninja would otherwise emit a phony fuzz/<name>_fuzzer that
# collides with the output file.
function(peredur_add_fuzzer name)
    set(_binary "${CMAKE_CURRENT_BINARY_DIR}/${name}_fuzzer")
    set(_source "${CMAKE_CURRENT_SOURCE_DIR}/${name}_fuzzer.cpp")
    add_custom_command(
        OUTPUT "${_binary}"
        COMMAND "${PEREDUR_FUZZ_CLANGXX}"
                -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror
                -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
                "-I${CMAKE_SOURCE_DIR}/include"
                -isystem "${nlohmann_json_SOURCE_DIR}/include"
                "${_source}"
                "$<TARGET_FILE:peredur_formaliser>"
                "$<TARGET_FILE:peredur_fitness>"
                "$<TARGET_FILE:peredur_core>"
                -o "${_binary}"
        DEPENDS "${_source}" "${CMAKE_CURRENT_SOURCE_DIR}/fuzz_support.hpp"
                peredur_formaliser peredur_fitness peredur_core
        COMMENT "Building ${name}_fuzzer with ${PEREDUR_FUZZ_CLANGXX} (libFuzzer)"
        VERBATIM
    )
    add_custom_target(fuzz_${name} ALL DEPENDS "${_binary}")
endfunction()

peredur_add_fuzzer(ltl_equivalence)
peredur_add_fuzzer(implication)
peredur_add_fuzzer(parser)

# The differential fuzzer for the symbolic realizability backend. The game's
# source is compiled in with coverage, so libFuzzer steers towards its rarer
# branches; Spot is linked uninstrumented. Needs C++20 for Spot's headers.
set(PEREDUR_SYMGAME_FUZZ_BINARY "${CMAKE_CURRENT_BINARY_DIR}/symgame_fuzzer")
set(PEREDUR_SYMGAME_FUZZ_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/symgame_fuzzer.cpp"
    "${CMAKE_SOURCE_DIR}/tools/symgame/symgame.cpp")
set(_symgame_fuzz_platform_libs "")
if(NOT APPLE)
    set(_symgame_fuzz_platform_libs -latomic)
endif()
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
            ${_symgame_fuzz_platform_libs}
            -o "${PEREDUR_SYMGAME_FUZZ_BINARY}"
    DEPENDS ${PEREDUR_SYMGAME_FUZZ_SOURCES}
            "${CMAKE_SOURCE_DIR}/tools/symgame/symgame.hpp"
    COMMENT "Building symgame_fuzzer with ${PEREDUR_FUZZ_CLANGXX} (libFuzzer)"
    VERBATIM
)
add_custom_target(fuzz_symgame ALL DEPENDS "${PEREDUR_SYMGAME_FUZZ_BINARY}")
