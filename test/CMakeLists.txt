add_executable(peredur_tests
    runner/black_tests.cpp
    runner/black_server_tests.cpp
    runner/formaliser_tests.cpp
    runner/ganak_tests.cpp
    runner/ltlfilt_tests.cpp
    runner/long_formula_tests.cpp
    runner/process_tests.cpp
    runner/spot_tests.cpp
    runner/spot_server_tests.cpp
    runner/symbolic_tests.cpp
    filter/correctness_tests.cpp
    filter/implication_tests.cpp
    filter/vacuity_tests.cpp
    filter/well_separation_tests.cpp
    genetic/accumulator_tests.cpp
    genetic/crossover_tests.cpp
    genetic/generation_tests.cpp
    genetic/determinism_tests.cpp
    genetic/pipeline_tests.cpp
    genetic/termination_tests.cpp
    genetic/mutation_tests.cpp
    genetic/blame_targeting_tests.cpp
    genetic/direction_gate_tests.cpp
    genetic/step_size_tests.cpp
    genetic/parent_verdict_tests.cpp
    genetic/monotone_arm_tests.cpp
    genetic/nsga2_tests.cpp
    genetic/breach_tiebreak_tests.cpp
    genetic/diversity_tests.cpp
    genetic/order_crossover_tests.cpp
    genetic/climb_tests.cpp
    genetic/order_moves_tests.cpp
    main.cpp
    fitness/function_tests.cpp
    fitness/status_tests.cpp
    fitness/semantic_similarity_tests.cpp
    fitness/syntactic_similarity_tests.cpp
    fitness/trace_counter_tests.cpp
    fitness/transfer_matrix_tests.cpp
    requirement_tests.cpp
    scope_tests.cpp
    prop_formula/ast_tests.cpp
    prop_formula/canonical_tests.cpp
    prop_formula/cnf_tests.cpp
    prop_formula/rewrite_tests.cpp
    prop_formula/similarity_tests.cpp
    prop_formula/temporal_tests.cpp
    serialisation_tests.cpp
    config_io_tests.cpp
    driver_support_tests.cpp
    profile_tests.cpp
    solver_calls_tests.cpp
    thread_pool_tests.cpp
    tlsf/parser_tests.cpp
    spectra/parser_tests.cpp
    spectra/seeding_tests.cpp
    tlsf/writer_tests.cpp
    tlsf/filter_tests.cpp
    tlsf/fitness_tests.cpp
    tlsf/mucs_tests.cpp
    tlsf/guarantee_parts_tests.cpp
    tlsf/genetic_tests.cpp
    tlsf/monotone_tests.cpp
    tlsf/pipeline_tests.cpp
    tlsf/implication_tests.cpp
    tlsf/seeding_tests.cpp
    psp/lowering_tests.cpp
    psp/implication_tests.cpp
    psp/operators_tests.cpp
    psp/seeding_tests.cpp
    fingerprint/lasso_tests.cpp
    fingerprint/prefilter_tests.cpp
    drivers/e2e_tests.cpp
    test_registry.cpp
)

# src/ as well as test/, so suites can reach the private headers next to the
# implementation they cover (driver_support.hpp and the like). Those are
# deliberately not in include/, which is the published API surface.
target_include_directories(peredur_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(peredur_tests PRIVATE peredur_formaliser)

# A process of its own that spawns a contained child, so process_runner can
# signal a whole process group the way timeout does without killing itself.
add_executable(contained_child_helper runner/contained_child_helper.cpp)
target_link_libraries(contained_child_helper PRIVATE peredur_fitness)
target_include_directories(contained_child_helper PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_dependencies(peredur_tests contained_child_helper)

# Not a test: scripts/field_orders.py runs it to check requirement_implies
# against SPOT over every pair of a large set of requirements, which is too slow
# for ctest.
add_executable(implication_oracle implication_oracle.cpp)
target_link_libraries(implication_oracle PRIVATE peredur_fitness)

# Not a test: scripts/check_lean_timing_order.py runs it to compare
# timing_implies with its Lean transcription in proofs/Fretish/Cpp.lean.
add_executable(timing_order_table timing_order_table.cpp)
target_link_libraries(timing_order_table PRIVATE peredur_fitness)

# Not a test: scripts/check_lean_scope_order.py runs it to compare
# scope_implies with its Lean transcription in proofs/Fretish/ScopeOrder.lean.
add_executable(scope_order_table scope_order_table.cpp)
target_link_libraries(scope_order_table PRIVATE peredur_fitness)

# Not tests: they print psp::pattern_implies and psp::scope_implies for the
# Lean cross-check of the PSP orders (phase P6 of the PSP plan).
add_executable(psp_pattern_order_table psp_pattern_order_table.cpp)
target_link_libraries(psp_pattern_order_table PRIVATE peredur_fitness)
add_executable(psp_scope_order_table psp_scope_order_table.cpp)
target_link_libraries(psp_scope_order_table PRIVATE peredur_fitness)

# The end-to-end suites spawn the drivers rather than calling into the library,
# so the binaries have to exist before ctest runs and the suite has to know
# where they landed. Every driver is built into the same directory, so one
# generator expression covers all of them.
add_dependencies(peredur_tests
    peredur compare lint-ideals ltl maximal mucs realize
    signal_tracer climb-replay tool_health)
target_compile_definitions(peredur_tests PRIVATE
    PEREDUR_DRIVER_DIR="$<TARGET_FILE_DIR:peredur>"
    PEREDUR_CONTAINED_CHILD_HELPER="$<TARGET_FILE:contained_child_helper>"
    PEREDUR_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/runner/data"
    PEREDUR_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/examples"
    PEREDUR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# One entry per suite in the table in main.cpp, which also fixes which tests
# each runs. The drivers' end-to-end suites are separate entries so a failure
# names the driver rather than a suite covering eight of them.
set(peredur_test_suites
    profile
    solver_calls
    transfer_matrix
    black_runner
    black_server_runner
    formaliser_runner
    ganak_runner
    ltlfilt_runner
    long_formula_runner
    process_runner
    spot_runner
    spot_server_runner
    symbolic
    accumulator
    crossover
    generation
    determinism
    pipeline
    termination
    nsga2
    breach_tiebreak
    diversity
    mutation
    blame_targeting
    direction_gate
    step_size
    parent_verdict
    fretish_monotone
    order_crossover
    climb
    order_moves
    prop_formula_ast
    prop_formula_canonical
    prop_formula_cnf
    prop_formula_rewrite
    prop_formula_similarity
    prop_formula_temporal
    fingerprint_lasso
    fingerprint_prefilter
    semantic_similarity
    trace_counter
    syntactic_similarity
    fitness_function
    status
    correctness
    implication_filter
    vacuity_filter
    well_separation_filter
    requirement
    scope
    serialisation
    config_io
    driver_support
    tlsf_parser
    spectra_parser
    spectra_seeding
    tlsf_writer
    tlsf_filter
    tlsf_fitness
    tlsf_mucs
    tlsf_genetic
    tlsf_monotone
    tlsf_pipeline
    tlsf_implication
    tlsf_seeding
    psp_lowering
    psp_implication
    psp_operators
    psp_seeding
    driver_peredur
    driver_realize
    driver_ltl
    driver_mucs
    driver_compare
    driver_maximal
    driver_lint_ideals
    driver_signal_tracer
    driver_climb_replay
)
foreach(suite IN LISTS peredur_test_suites)
    add_test(NAME peredur_tests.${suite} COMMAND peredur_tests ${suite})
endforeach()

# The profile suite again with the profiler switched on. The suite branches on
# profile::enabled(), so registering it only once means every assertion about
# actually recording anything is skipped -- the suite would pass by testing that
# a disabled profiler does nothing, which is the half that cannot regress.
add_test(NAME peredur_tests.profile_enabled COMMAND peredur_tests profile)
set_tests_properties(peredur_tests.profile_enabled PROPERTIES
    ENVIRONMENT "PEREDUR_PROFILE=1")
add_test(NAME peredur_tests.thread_pool_default COMMAND peredur_tests thread_pool)
# And again with a size requested. The global pool is built once per process and
# never resized, so the default and the requested width cannot both be observed
# in one run -- each case needs a process of its own, which is what two
# registrations buy. For the same reason the suite is not in the no-argument
# run-everything path in main.cpp.
add_test(NAME peredur_tests.thread_pool_sized COMMAND peredur_tests thread_pool)
set_tests_properties(peredur_tests.thread_pool_sized PROPERTIES
    ENVIRONMENT "PEREDUR_TEST_POOL_SIZE=3")

# The checked-in schema and template must equal what k_config_keys generates.
add_test(NAME config_reference
         COMMAND peredur --check-config-reference ${CMAKE_SOURCE_DIR})

# No driver applies a solver setting or builds a checker of its own; see
# start_solvers in src/driver_support.hpp.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME solver_entry
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_SOURCE_DIR}/scripts/check_solver_entry.py
                     --root ${CMAKE_SOURCE_DIR})
endif()

# The suite tests the solvers this build installed. A shell that has sourced an
# install's peredur-env.sh, or exported an override for a campaign, would point
# every test at other binaries without a word, so the overrides are cleared for
# each test. An empty value reads as unset (src/runner/tool_paths.cpp).
get_property(_peredur_registered_tests DIRECTORY PROPERTY TESTS)
foreach(_peredur_test IN LISTS _peredur_registered_tests)
    set_property(TEST ${_peredur_test} APPEND PROPERTY ENVIRONMENT
        "PEREDUR_SPOT_BIN_DIR="
        "PEREDUR_SPOT_SERVER_PATH="
        "PEREDUR_GANAK_PATH="
        "PEREDUR_BLACK_PATH="
        "PEREDUR_BLACK_SERVER_PATH="
        "PEREDUR_BREACH_PATH="
        "PEREDUR_FORMALISER_SCRIPT=")
endforeach()

add_custom_target(tests
    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
    DEPENDS peredur_tests
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Building and running all tests"
    VERBATIM
)
