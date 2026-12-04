# symgame: the symbolic realizability backend, Spot's translator and BuDDy
# linked into one binary. See symgame.cpp, and "Symbolic realizability backend"
# in docs/dev/performance.md.

# Built without the sanitizers the debug and tsan presets put in the global
# flags, for the reasons tools/spot-forkserver gives: the binary is almost all
# Spot, which is not instrumented, and LeakSanitizer would report the
# dictionary this program deliberately never frees. Directory-scoped, so
# peredur's own targets keep them.
set(CMAKE_CXX_FLAGS "")
set(CMAKE_EXE_LINKER_FLAGS "")

add_executable(symgame main.cpp symgame.cpp witness.cpp)
# Spot 2.16.1's headers need C++20; nothing of PEREDUR's is compiled here.
set_target_properties(symgame PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_options(symgame PRIVATE -O2)
target_include_directories(symgame SYSTEM PRIVATE "${SPOT_INSTALL_DIR}/include")
target_link_libraries(symgame PRIVATE
    "${SPOT_INSTALL_DIR}/lib/libspot.a"
    "${SPOT_INSTALL_DIR}/lib/libbddx.a")
if(NOT APPLE)
    target_link_libraries(symgame PRIVATE atomic)
endif()

# One query of each verdict, and one the game declines.
add_custom_command(TARGET symgame POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DSYMGAME=$<TARGET_FILE:symgame>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake"
    COMMENT "Checking symgame answers a realizable, an unrealizable and an unsupported query"
    VERBATIM)
