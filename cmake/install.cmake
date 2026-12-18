# Staging rules for a self-contained installation.
#
# Everything PEREDUR spawns is resolved from an absolute path compiled into the
# binary (SPOT_BIN_DIR and friends, set in the root CMakeLists), and those paths
# point into the build tree. An installed tree therefore has to carry the
# solvers with it and say where they went, which is what the PEREDUR_* env
# overrides read by src/runner/tool_paths.cpp are for. peredur-env.sh writes
# those settings out beside the install; docs/docker.md bakes the same values
# into the image as ENV, where there is no shell to source from.
#
# The solvers land under libexec/ rather than bin/ deliberately. They are
# private to PEREDUR, and a host with its own ltlsynt or ganak on PATH must
# keep getting that one for its own use.
#
# Every rule here is in the `peredur` component, so that
# `cmake --install <dir> --component peredur` stages this project alone.
# FetchContent brings its dependencies in with add_subdirectory, which brings
# their install rules with them, and an unqualified install writes cpptrace's cmake
# config beside the binaries, which does not belong to this project.

include(GNUInstallDirs)

set(PEREDUR_TOOL_DIR "${CMAKE_INSTALL_LIBEXECDIR}/peredur")
set(PEREDUR_DATA_DIR "${CMAKE_INSTALL_DATADIR}/peredur")

option(PEREDUR_INSTALL_TOOLS
    "Install the fetched solvers (Spot, black, Ganak) alongside the binaries"
    ON)

# See cmake/tool-wrapper.sh.in for why a wrapper is needed at all. The real
# binary lands one directory over from the name that gets executed, so the
# wrapper can take its place.
function(peredur_install_wrapped_tool)
    cmake_parse_arguments(ARG "" "NAME;BINARY;DESTINATION" "" ${ARGN})

    set(PEREDUR_WRAPPED_TOOL "${ARG_NAME}")
    set(_wrapper
        "${CMAKE_BINARY_DIR}/install-wrappers/${ARG_DESTINATION}/${ARG_NAME}")
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/tool-wrapper.sh.in" "${_wrapper}" @ONLY)

    install(PROGRAMS "${_wrapper}"
        DESTINATION "${PEREDUR_TOOL_DIR}/${ARG_DESTINATION}/bin"
        COMPONENT peredur)
    install(PROGRAMS "${ARG_BINARY}"
        DESTINATION "${PEREDUR_TOOL_DIR}/${ARG_DESTINATION}/libexec"
        RENAME "${ARG_NAME}"
        COMPONENT peredur)
endfunction()

install(TARGETS
        peredur
        compare
        lint-ideals
        ltl
        maximal
        mucs
        realize
        signal_tracer
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
            COMPONENT peredur)

# The vendored formaliser script is read at run time from a path compiled in
# against the source tree, so an installed binary needs its own copy or the
# FRETISH path breaks the moment the sources are gone.
install(FILES "${FORMALISER_SCRIPT_PATH}"
    DESTINATION "${PEREDUR_DATA_DIR}" COMPONENT peredur)

# The binaries link Spot (GPLv3) and libdwarf (LGPL), and the install carries
# Spot, Ganak and black, so every installed tree and image ships the notices
# and licence texts those require. See THIRD_PARTY_NOTICES.md.
install(FILES
        "${CMAKE_SOURCE_DIR}/LICENCE"
        "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/peredur" COMPONENT peredur)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/licences"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/peredur" COMPONENT peredur)

# Small beside the binaries, and they are what the README quickstart and the
# TLSF guide both run. An image carrying no specification cannot demonstrate
# anything without the user supplying one first.
install(DIRECTORY "${CMAKE_SOURCE_DIR}/examples"
    DESTINATION "${PEREDUR_DATA_DIR}" COMPONENT peredur)

if(PEREDUR_INSTALL_TOOLS)
    # Five of Spot's eighteen binaries are ever spawned; the other thirteen are
    # tools nothing here calls. The static archives are excluded for the same
    # reason, nothing linking against them and libspot.a dwarfing the shared
    # library the image does load.
    foreach(_spot_tool ltlsynt ltl2tgba ltlf2dfa ltlfilt autfilt)
        peredur_install_wrapped_tool(
            NAME "${_spot_tool}"
            BINARY "${SPOT_BIN_DIR}/${_spot_tool}"
            DESTINATION spot)
    endforeach()

    # install(DIRECTORY) preserves symlinks, which matters here: the NEEDED
    # entry is libspot.so.0 and only the symlink carries that name.
    install(DIRECTORY "${SPOT_INSTALL_DIR}/lib/"
        DESTINATION "${PEREDUR_TOOL_DIR}/spot/lib"
        COMPONENT peredur
        FILES_MATCHING
            PATTERN "libspot.so*"
            PATTERN "libbddx.so*"
            PATTERN "libspot*.dylib"
            PATTERN "libbddx*.dylib"
            PATTERN "pkgconfig" EXCLUDE)

    # Spot is linked in statically, so the server needs neither a wrapper nor
    # the libraries above.
    if(PEREDUR_SPOT_FORKSERVER)
        install(PROGRAMS "$<TARGET_FILE:spot-forkserver>"
            DESTINATION "${PEREDUR_TOOL_DIR}/spot"
            COMPONENT peredur)
    endif()

    # Spot is linked in statically here too.
    install(PROGRAMS "$<TARGET_FILE:breach>" "$<TARGET_FILE:symgame>"
        DESTINATION "${PEREDUR_TOOL_DIR}/spot"
        COMPONENT peredur)

    # Statically linked, so it needs no wrapper.
    install(PROGRAMS "${GANAK_EXECUTABLE}"
        DESTINATION "${PEREDUR_TOOL_DIR}" RENAME ganak COMPONENT peredur)

    # BLACK_BIN and BLACK_LIB_DIR are left set by whichever branch of
    # cmake/black.cmake ran. Neither is set when black was found on PATH, since
    # that build never fetched one and the host's copy is not ours to install.
    if(BLACK_BIN)
        peredur_install_wrapped_tool(
            NAME black
            BINARY "${BLACK_BIN}"
            DESTINATION black)
        install(DIRECTORY "${BLACK_LIB_DIR}/"
            DESTINATION "${PEREDUR_TOOL_DIR}/black/lib"
            COMPONENT peredur
            FILES_MATCHING
                PATTERN "*.so*"
                PATTERN "*.dylib"
                PATTERN "cmake" EXCLUDE)
        # Finds libblack in the lib directory above through its install
        # rpath, so it needs no wrapper.
        if(PEREDUR_BLACK_SERVER)
            install(TARGETS black-server
                RUNTIME DESTINATION "${PEREDUR_TOOL_DIR}/black"
                COMPONENT peredur)
        endif()
    else()
        message(STATUS
            "black came from PATH; the install tree will not carry a copy")
    endif()

    # dyld ignores the wrapper's LD_LIBRARY_PATH and follows the absolute
    # install names baked in at build time; see cmake/relocate_macho.cmake.
    if(APPLE)
        foreach(_peredur_relocated spot black)
            install(CODE "
                execute_process(
                    COMMAND \"${CMAKE_COMMAND}\"
                        \"-DDIR=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${PEREDUR_TOOL_DIR}/${_peredur_relocated}\"
                        \"-DOLD_PREFIX=${PEREDUR_THIRD_PARTY_DIR}\"
                        -P \"${CMAKE_CURRENT_LIST_DIR}/relocate_macho.cmake\"
                    RESULT_VARIABLE _peredur_relocate_rc)
                if(NOT _peredur_relocate_rc EQUAL 0)
                    message(FATAL_ERROR \"Relocating ${_peredur_relocated} failed\")
                endif()"
                COMPONENT peredur)
        endforeach()
    endif()
endif()

configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/peredur-env.sh.in"
    "${CMAKE_BINARY_DIR}/peredur-env.sh"
    @ONLY)
install(FILES "${CMAKE_BINARY_DIR}/peredur-env.sh"
    DESTINATION "${PEREDUR_DATA_DIR}" COMPONENT peredur)
