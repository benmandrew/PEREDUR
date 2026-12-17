# Compresses DWARF in objects and executables, in the configurations that carry
# it. Debug info is about 85% of a debug executable, and every driver and test
# executable carries its own copy of the static libraries' share, so on the
# debug preset this halves the build tree (1.9 GB to 0.8 GB per worktree).
# gdb, llvm-symbolizer (for the sanitizers) and cpptrace's libdwarf all read
# zlib-compressed sections, so crash logs keep their file:line frames.
#
# Not -gsplit-dwarf, which saves less (1.3 GB) and loses the crash log's
# file:line frames: ccache.cmake maps the build directory to `.` in the debug
# info, so the .dwo files are found only from inside the build directory. Not
# zstd, which the Nix clang is built without.
#
# The probes keep a toolchain without zlib support (or a linker that rejects
# -gz, such as Apple's) building uncompressed rather than failing under -Werror.

include_guard(GLOBAL)

option(PEREDUR_COMPRESS_DEBUG "Compress debug sections with zlib (-gz=zlib)" ON)

if(PEREDUR_COMPRESS_DEBUG)
    include(CheckCXXCompilerFlag)
    include(CheckLinkerFlag)
    set(CMAKE_REQUIRED_FLAGS "-g -Werror")
    check_cxx_compiler_flag("-gz=zlib" PEREDUR_HAVE_GZ_COMPILE)
    check_linker_flag(CXX "-gz=zlib" PEREDUR_HAVE_GZ_LINK)
    unset(CMAKE_REQUIRED_FLAGS)
    if(PEREDUR_HAVE_GZ_COMPILE AND PEREDUR_HAVE_GZ_LINK)
        add_compile_options("$<$<CONFIG:Debug,RelWithDebInfo>:-gz=zlib>")
        add_link_options("$<$<CONFIG:Debug,RelWithDebInfo>:-gz=zlib>")
        message(STATUS "Compressing debug sections with zlib")
    endif()
endif()
