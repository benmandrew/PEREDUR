# Run after every link of mtcount: F a holds on 3 of the 4 traces of length 2
# over {a}.
#
#   cmake -DMTCOUNT=<binary> -P smoke.cmake

execute_process(
    COMMAND "${MTCOUNT}" -k 2 "F a"
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors
    RESULT_VARIABLE rc
    TIMEOUT 60)
set(expected "{\"atoms\": [\"a\"], \"count\": \"3\"}\n")
if(NOT rc EQUAL 0 OR NOT output STREQUAL expected)
    message(FATAL_ERROR "mtcount answered ${rc} '${output}' to F a, k = 2\n"
        "expected '${expected}'\n${errors}")
endif()
