# Run after every link of breach, on queries of known answer.
#
#   cmake -DBREACH=<binary> -P smoke.cmake

function(breach_expect query expected_rc expected_output)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/breach_smoke.query" "${query}")
    execute_process(
        COMMAND "${BREACH}" --depth 2
        INPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/breach_smoke.query"
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
        RESULT_VARIABLE rc
        TIMEOUT 60)
    if(NOT rc EQUAL expected_rc OR NOT output STREQUAL expected_output)
        message(FATAL_ERROR "breach answered ${rc} '${output}' to:\n${query}\n"
            "expected ${expected_rc} '${expected_output}'\n${errors}")
    endif()
endfunction()

# The output copies the input: realizable.
breach_expect("e\nv\nG(v <-> e)\nG(v <-> e)\n" 0 "REALIZABLE 0\n")
# The output must predict the next input: a random one breaks it in the second
# round half the time.
breach_expect("e\nv\nG(v <-> X e)\nG(v <-> X e)\n" 0 "UNREALIZABLE 0.5\n")
# The environment wins by liveness, so no prefix breaches.
breach_expect("e\nv\nG F e\nG F e\n" 0 "UNREALIZABLE 0\n")
breach_expect("e\nv\nG(\nG e\n" 1 "")
