# breach: the breach tie-break's tool, Spot and BuDDy linked into one binary.
# See breach.cpp, and "Breach tie-break" in docs/dev/performance.md. The fork
# server compiles breach.cpp too, and answers for this binary's path.

# Built without the sanitizers, for the reasons tools/spot-forkserver gives.
# Directory-scoped, so peredur's own targets keep them.
set(CMAKE_CXX_FLAGS "")
set(CMAKE_EXE_LINKER_FLAGS "")

add_executable(breach main.cpp breach.cpp parts.cpp)
# Spot 2.16.3's headers need C++20; nothing of PEREDUR's is compiled here.
set_target_properties(breach PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_options(breach PRIVATE -O2)
target_include_directories(breach SYSTEM PRIVATE "${SPOT_INSTALL_DIR}/include")
target_link_libraries(breach PRIVATE
    "${SPOT_INSTALL_DIR}/lib/libspot.a"
    "${SPOT_INSTALL_DIR}/lib/libbddx.a")
if(NOT APPLE)
    target_link_libraries(breach PRIVATE atomic)
endif()

add_custom_command(TARGET breach POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DBREACH=$<TARGET_FILE:breach>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake"
    COMMENT "Checking breach answers a realizable, an unrealizable and a malformed query"
    VERBATIM)
