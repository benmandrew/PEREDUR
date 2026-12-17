# black-server: black's solver in one long-lived process that answers black's
# solve calls. See black_server.cpp, and "black server" in
# docs/dev/performance.md.

# Built without the sanitizers the debug and tsan presets put in the global
# flags, as spot-forkserver is: the work is libblack's and z3's, neither of
# them instrumented.
set(CMAKE_CXX_FLAGS "")
set(CMAKE_EXE_LINKER_FLAGS "")

find_package(Threads REQUIRED)

add_executable(black-server black_server.cpp)
# black 25.09.0's headers need C++20.
set_target_properties(black-server PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(black-server SYSTEM PRIVATE "${BLACK_INCLUDE_DIR}")
target_link_libraries(black-server PRIVATE
    "${BLACK_LIB_DIR}/libblack.so"
    Threads::Threads)

# libblack is found from the server's own rpath, as the black wrapper script
# finds it from LD_LIBRARY_PATH. The deb's libblack names libz3.so.4, which
# the deb leaves to the host: the system loader finds it, but a server built
# in the Nix dev shell runs under Nix's loader, which searches no system
# directory. A directory holding only a link to the host's copy goes on the
# rpath, so the server does not pick up the host's other libraries, such as
# an older libstdc++. A DT_RPATH, unlike a DT_RUNPATH, also serves libblack's
# own dependencies.
set(_black_server_rpath ${BLACK_RUNTIME_LIB_DIRS})
if(BLACK_FLAVOUR STREQUAL "deb")
    find_file(_black_server_z3 libz3.so.4
        PATHS /usr/lib/x86_64-linux-gnu /lib/x86_64-linux-gnu
        NO_DEFAULT_PATH NO_CACHE)
    if(_black_server_z3)
        set(_black_server_z3_dir "${CMAKE_CURRENT_BINARY_DIR}/z3")
        file(MAKE_DIRECTORY "${_black_server_z3_dir}")
        file(CREATE_LINK "${_black_server_z3}"
            "${_black_server_z3_dir}/libz3.so.4" SYMBOLIC)
        list(APPEND _black_server_rpath "${_black_server_z3_dir}")
    endif()
endif()
set_target_properties(black-server PROPERTIES
    BUILD_RPATH "${_black_server_rpath}"
    INSTALL_RPATH "$ORIGIN/lib")
target_link_options(black-server PRIVATE "LINKER:--disable-new-dtags")

# The round trip: a model request answered in this process, and a syntax error
# answered by an exec of black.
set(_black_server_request "${CMAKE_CURRENT_BINARY_DIR}/round_trip.request")
file(WRITE "${_black_server_request}"
    "8\n${BLACK_EXECUTABLE}\nsolve\n-m\n-o\njson\n-t\n10\n-\n7\nG F !a\n"
    "5\n${BLACK_EXECUTABLE}\nsolve\n-t\n10\n-\n3\nG (\n")
add_custom_command(TARGET black-server POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DSERVER=$<TARGET_FILE:black-server>"
        "-DREQUEST=${_black_server_request}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/round_trip.cmake"
    COMMENT "Checking black-server answers a solve and a syntax error"
    VERBATIM)
