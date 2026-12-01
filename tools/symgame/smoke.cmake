# Run after every link of symgame: a realizable query, an unrealizable one and
# one the game declines, each of which must come back with its own answer.
#
#   cmake -DSYMGAME=<binary> -P smoke.cmake

function(symgame_expect query expected_rc expected_output)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/symgame_smoke.query" "${query}")
    execute_process(
        COMMAND "${SYMGAME}"
        INPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/symgame_smoke.query"
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
        RESULT_VARIABLE rc
        TIMEOUT 60)
    if(NOT rc EQUAL expected_rc OR NOT output STREQUAL expected_output)
        message(FATAL_ERROR "symgame answered ${rc} '${output}' to:\n${query}\n"
            "expected ${expected_rc} '${expected_output}'\n${errors}")
    endif()
endfunction()

# The output copies the input: realizable.
symgame_expect("e\nv\nG G(v <-> e)\n" 0 "REALIZABLE\n")
# The output must predict the next input: unrealizable.
symgame_expect("e\nv\nG G(v <-> X e)\n" 0 "UNREALIZABLE\n")
# F G needs co-Büchi acceptance, which the game does not take.
symgame_expect("e\nv\nG F G(v <-> e)\n" 2 "UNSUPPORTED 0 acceptance is neither safety nor Buchi\n")
