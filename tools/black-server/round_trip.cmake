# Run after every link of black-server: a model request, answered in the
# server, and a syntax error, answered by an exec of black, each of which must
# come back as black's own answer.
#
#   cmake -DSERVER=<binary> -DREQUEST=<file> -P round_trip.cmake

execute_process(
    COMMAND "${SERVER}"
    INPUT_FILE "${REQUEST}"
    OUTPUT_VARIABLE reply
    ERROR_VARIABLE errors
    RESULT_VARIABLE rc
    TIMEOUT 60)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "black-server exited ${rc}: ${errors}")
endif()
if(NOT reply MATCHES "^ready\n0 [0-9]+ [0-9]+\n{\n    \"result\": \"SAT\",\n    \"k\": [0-9]+,\n    \"model\": {\n.*}\n4 [0-9]+ [0-9]+\n[^\n]*syntax error")
    message(FATAL_ERROR "black-server failed its round trip:\n${reply}${errors}")
endif()
