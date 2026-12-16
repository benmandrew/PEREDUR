# mtcount: the trace count of scripts/similarity.py's semsim, on Spot's MTDFA
# in process. See mtcount.cpp.

# Built without the sanitizer flags, as tools/symgame is: the binary is almost
# all Spot.
set(CMAKE_CXX_FLAGS "")
set(CMAKE_EXE_LINKER_FLAGS "")

add_executable(mtcount mtcount.cpp)
# Spot 2.16.3's headers need C++20.
set_target_properties(mtcount PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_options(mtcount PRIVATE -O2)
target_include_directories(mtcount SYSTEM PRIVATE "${SPOT_INSTALL_DIR}/include")
target_link_libraries(mtcount PRIVATE
    "${SPOT_INSTALL_DIR}/lib/libspot.a"
    "${SPOT_INSTALL_DIR}/lib/libbddx.a")
if(NOT APPLE)
    target_link_libraries(mtcount PRIVATE atomic)
endif()

# F a holds on 3 of the 4 traces of length 2 over {a}.
add_custom_command(TARGET mtcount POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DMTCOUNT=$<TARGET_FILE:mtcount>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake"
    COMMENT "Checking mtcount counts the traces of F a"
    VERBATIM)
