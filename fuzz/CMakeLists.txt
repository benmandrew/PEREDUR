# The libFuzzer runtime (-fsanitize=fuzzer) is a clang/compiler-rt feature
# with no GCC equivalent, so this target is built with its own clang++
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

set(PEREDUR_FUZZ_BINARY "${CMAKE_CURRENT_BINARY_DIR}/ltl_equivalence_fuzzer")
set(PEREDUR_FUZZ_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/ltl_equivalence_fuzzer.cpp")

add_custom_command(
    OUTPUT "${PEREDUR_FUZZ_BINARY}"
    COMMAND "${PEREDUR_FUZZ_CLANGXX}"
            -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror
            -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
            "-I${CMAKE_SOURCE_DIR}/include"
            "${PEREDUR_FUZZ_SOURCE}"
            "$<TARGET_FILE:peredur_formaliser>"
            "$<TARGET_FILE:peredur_fitness>"
            "$<TARGET_FILE:peredur_core>"
            -o "${PEREDUR_FUZZ_BINARY}"
    DEPENDS "${PEREDUR_FUZZ_SOURCE}" peredur_formaliser peredur_fitness
            peredur_core
    COMMENT "Building ltl_equivalence_fuzzer with ${PEREDUR_FUZZ_CLANGXX} (libFuzzer)"
    VERBATIM
)
# Named apart from the binary: Ninja would otherwise emit a phony
# fuzz/ltl_equivalence_fuzzer that collides with the output file.
add_custom_target(fuzz_ltl_equivalence ALL DEPENDS "${PEREDUR_FUZZ_BINARY}")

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
