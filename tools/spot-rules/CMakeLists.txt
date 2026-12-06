# spot-rules: Spot's syntactic implication, linked into the engine as a static
# library so the TLSF implication rule asks no process. See spot_rules.hpp, and
# "TLSF implication rule" in docs/dev/operators.md.

# Built without the sanitizers the debug and tsan presets put in the global
# flags, for the reasons tools/symgame gives: almost all of it is Spot, which
# is not instrumented. Directory-scoped, so peredur's own targets keep them.
set(CMAKE_CXX_FLAGS "")

add_library(peredur_spot_rules STATIC spot_rules.cpp)
# Spot 2.16.1's headers need C++20. The interface in spot_rules.hpp is C++17,
# and libstdc++ gives std::string one layout under both.
set_target_properties(peredur_spot_rules PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON)
target_compile_options(peredur_spot_rules PRIVATE -O2)
target_include_directories(peredur_spot_rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(peredur_spot_rules SYSTEM PRIVATE
    "${SPOT_INSTALL_DIR}/include")
target_link_libraries(peredur_spot_rules PRIVATE
    "${SPOT_INSTALL_DIR}/lib/libspot.a"
    "${SPOT_INSTALL_DIR}/lib/libbddx.a")
if(NOT APPLE)
    target_link_libraries(peredur_spot_rules PRIVATE atomic)
endif()

# Under the fuzz preset the wrapper gets coverage, not the sanitizers, so
# libFuzzer sees which of its branches the TLSF implication rule takes. The
# preset sets PEREDUR_FUZZ_INSTRUMENTED on the command line, so it is defined
# here although fuzz/CMakeLists.txt declares the option.
if(PEREDUR_FUZZ_INSTRUMENTED)
    target_compile_options(peredur_spot_rules PRIVATE -fsanitize=fuzzer-no-link)
endif()
