# test/unit/CMakeLists.txt - единый исполняемый файл для всех юнит-тестов

# -- All test sources --
set(TEST_SOURCES
    unittest.cpp
    diag/basic_test.cpp
    diag/error_limit_test.cpp
    diag/options_test.cpp
    diag/flag_values_test.cpp
    diag/diag_format_test.cpp
    diag/diagnostic_location_test.cpp
    diag/context_stack_test.cpp
    diag/expansion_chain_test.cpp
    diag/one_entry_all_formats_test.cpp
    diag/error_catalog_test.cpp
    diag/error_report_test.cpp
    session/context_test.cpp
    session/context_bitpack_test.cpp
    optimize/representation_test.cpp
    optimize/inventory_test.cpp
    optimize/level_test.cpp
    optimize/decision_test.cpp
    optimize/eligibility_test.cpp
    optimize/materialize_test.cpp
    optimize/binding_test.cpp
    optimize/usage_test.cpp
    sourcemap/mapping_test.cpp
    sourcemap/mapping_reader_test.cpp
    sourcemap/mapping_extended_test.cpp
    sourcemap/save_and_read_test.cpp
    sourcemap/mapping_completeness_test.cpp
    sourcemap/range_order_test.cpp
    builddriver/cpp_diagnostics_test.cpp
    toolchain/ccache_launcher_test.cpp
    toolchain/manifest_export_test.cpp
    transpiler/src_map_cli_test.cpp
    attrs/parse_test.cpp
    attrs/attr_args_test.cpp
    ast/kind_dispatch_test.cpp
    ast/type_access_test.cpp
    ast/clone_test.cpp
    ast/decl_id_test.cpp
    ast/text_storage_test.cpp
    ast/text_model_test.cpp
    ast/binary_op_test.cpp
    ast/enum_variant_decl_test.cpp
    ast/alias_kind_test.cpp
    ast/definitions_content_test.cpp
    ast/slots_test.cpp
    ast/contract_term_test.cpp
    ast/destructure_target_test.cpp
    ir/hir/hir_verify_test.cpp
    pipeline/module_registry_test.cpp
    pipeline/module_loader_test.cpp
    pipeline/module_path_test.cpp
    pipeline/module_order_test.cpp
    pipeline/module_export_test.cpp
    #  parser/token_gen_test.cpp
    genlexer/genlexer_test.cpp
    pipeline/pipeline_test.cpp
    pipeline/pipeline_symbol_test.cpp
    pipeline/uninit_inference_test.cpp
    pipeline/package_test.cpp
    pipeline/link_plan_test.cpp
    pipeline/stdlib_package_test.cpp
    pipeline/compile_test.cpp
    pipeline/backend_stage_test.cpp
    pipeline/target_info_test.cpp
    target/target_contract_test.cpp
    target/decl_cpp_facts_test.cpp
    target/cpp_name_test.cpp
    target/cpp_standard_test.cpp
    target/cpp_features_test.cpp
    target/cpp_include_test.cpp
    target/ref_cpp_facts_test.cpp
    target/triple_test.cpp
    verify/report_test.cpp
    verify/certificate_test.cpp
    driver/parse_test.cpp
    driver/analysis_options_test.cpp
    debug/mi_parse_test.cpp
    debug/mi_transport_test.cpp
    semantic/analysis_zones_test.cpp
    semantic/semantic_test.cpp
    semantic/semantic_model_test.cpp
    semantic/hook_registry_test.cpp
    semantic/semantic_table_test.cpp
    semantic/semantic_funcdecl_test.cpp
    semantic/delegation_check_test.cpp
    semantic/symbol_collector_test.cpp
    symbols/scope_test.cpp
    symbols/scope_stack_test.cpp
    symbols/module_context_test.cpp
    symbols/import_sites_test.cpp
    symbols/alias_registry_test.cpp
    symbols/decl_registry_test.cpp
    symbols/module_surface_test.cpp
    symbols/symbol_arena_test.cpp
    symbols/symbol_table_overload_test.cpp
    symbols/symbol_visibility_test.cpp
    symbols/site_visibility_behavior_test.cpp
    symbols/name_resolver_test.cpp
    symbols/scope_path_test.cpp
    ir/cfg_test.cpp
    ir/hotness_test.cpp
    ir/analysis_manager_test.cpp
    ir/mir_build_test.cpp
    ir/dataflow_test.cpp
    ir/places_test.cpp
    ir/cfg_verify_test.cpp
    analysis/runtime_checks_test.cpp
    analysis/type_check_metadata_test.cpp
    analysis/representation_ops_test.cpp
    semantic/scope_liveness_test.cpp
    semantic/debug_scope_test.cpp
    semantic/multilevel_var_test.cpp
    semantic/var_hierarchy_inference_test.cpp
    semantic/format_check_test.cpp
    semantic/type_set_test.cpp
    semantic/type_materialization_test.cpp
    semantic/pod_predicate_test.cpp
    semantic/internal_error_policy_test.cpp
    semantic/arg_casts_test.cpp
    semantic/ref_kind_test.cpp
    semantic/call_model_selection_test.cpp
    semantic/verify_typed_ast_test.cpp
    transpiler/codegen_literal_test.cpp
    transpiler/codegen_stmt_test.cpp
    transpiler/codegen_func_test.cpp
    transpiler/codegen_modes_test.cpp
    transpiler/codegen_failclosed_test.cpp
    transpiler/type_name_render_test.cpp
    transpiler/cpp_name_test.cpp
    transpiler/cpp_template_params_test.cpp
    transpiler/runtime_type_tag_test.cpp
    transpiler/transpile_lsp_test.cpp
    transpiler/transpile_lsp_mapping_test.cpp
    # pipeline/pipelineopt_test.cpp
    types/type_alias_test.cpp
    types/type_kind_layout_test.cpp
    types/type_storage_key_test.cpp
    types/storage_key_test.cpp
    types/builtin_definition_test.cpp
    types/type_helpers_test.cpp
    types/function_type_match_test.cpp
    types/group_test.cpp
    types/exception_hierarchy_test.cpp
    types/type_invariant_test.cpp
    types/type_identity_test.cpp
    types/builtin_callables_test.cpp
    types/type_traits_test.cpp
    types/reftype_test.cpp
    types/ref_operation_test.cpp
    types/ref_modifiers_test.cpp
    types/ref_conversion_test.cpp
    types/reference_contract_test.cpp
    types/ref_type_names_test.cpp
    types/type_method_test.cpp
    types/method_key_test.cpp
    types/call_signature_test.cpp
    types/fn_identity_test.cpp
    types/overload_resolve_test.cpp
    types/method_signatures_test.cpp
    types/template_unify_test.cpp
    types/type_intern_key_test.cpp
    types/type_zone_access_test.cpp
    types/type_write_access_test.cpp
    types/type_read_view_test.cpp
    types/type_set_type_test.cpp
    types/type_relation_test.cpp
    types/array_type_test.cpp
    types/type_predicates_test.cpp
    types/dependent_type_test.cpp
    types/tensor_type_test.cpp
    types/tensor_broadcast_test.cpp
    types/native_type_test.cpp
    types/template_pack_test.cpp
    types/template_subst_test.cpp
    types/trust_flag_test.cpp
    types/runtime_symbols_test.cpp
    types/stack_check_test.cpp
    types/operator_registry_test.cpp
    types/async_type_marks_test.cpp
    types/reflect_registry_test.cpp
    stdlib/iterator_test.cpp
    stdlib/generator_test.cpp
    stdlib/async_task_test.cpp
    stdlib/async_pool_test.cpp
    stdlib/async_mutex_test.cpp
    stdlib/async_generator_test.cpp
    stdlib/async_cancellation_test.cpp
    stdlib/async_protocol_test.cpp
    stdlib/thread_test.cpp
    runtime/rational_test.cpp
    runtime/type_info_test.cpp
    runtime/big_integer_test.cpp
    runtime/dict_test.cpp
    runtime/range_test.cpp
    runtime/checked_cast_test.cpp
    runtime/any_convert_test.cpp
    runtime/unicode_codec_test.cpp
    runtime/enum_test.cpp
    runtime/stack_check_runtime_test.cpp
    runtime/trusted_cpp_helpers_test.cpp
    runtime/intrusive_ptr_test.cpp
    runtime/trusted_cpp_sync_covariance_test.cpp
    lsp/lsp_handler_test.cpp
    lsp/lsp_header_navigation_test.cpp
    lsp/lsp_hover_test.cpp
    lsp/lsp_completion_test.cpp
    lsp/lsp_codeaction_test.cpp
    lsp/html_emit_test.cpp
    lsp/builtin_catalog_test.cpp
    lsp/lsp_options_test.cpp
    lsp/lsp_position_test.cpp
    lsp/lsp_protocol_test.cpp
    lsp/document_manager_test.cpp
    lsp/lsp_formatting_test.cpp
    playground/server_test.cpp
    playground/config_test.cpp
    playground/dispatch_test.cpp
    playground/security_test.cpp
    playground/worker_test.cpp
    utils/cache_test.cpp
    utils/file_io_test.cpp
    utils/strings_test.cpp
    utils/strings_charliteral_test.cpp
    utils/time_test.cpp
    utils/transport_test.cpp
    utils/error_test.cpp
    utils/ice_test.cpp
    utils/io_test.cpp
    utils/trace_test.cpp
    utils/text_interner_test.cpp
    utils/ident_codec_test.cpp
    # Syntax tests
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/lexer_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/lexer_macro_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/lexer_trust_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/macro_core_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/macro_options_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/macro_mapping_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/term_text_api_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_recovery_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_stmt_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_expr_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_decl_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_filling_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/parser_trust_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/predef_pragma_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/debug_macro_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/module_name_test.cpp
    ${CMAKE_SOURCE_DIR}/test/unit/syntax/module_header_test.cpp
    # Formatter tests
    formatter/format_test.cpp
    formatter/format_comments_test.cpp
    formatter/format_config_test.cpp
    formatter/format_contract_test.cpp
    formatter/format_tail_test.cpp
)

# Tensor tests: the `tensor` connector plugin is always built, so these always compile/run.
list(APPEND TEST_SOURCES runtime/tensor_test.cpp)
# Backend selection core (ranking/discovery): pure header, no compute library or driver needed.
list(APPEND TEST_SOURCES runtime/tensor_provider_select_test.cpp)

# Native LLVM backend unit test (mangling lives in libtrust-llvm.so) - only when the backend is built.
if(TRUST_BUILD_LLVM_BACKEND)
    list(APPEND TEST_SOURCES llvmgen/mangle_test.cpp)
endif()

# SMT backend unit tests (solver code lives in libtrust-smt.so) - only when the backend is built.
if(TRUST_BUILD_SMT_BACKEND)
    list(APPEND TEST_SOURCES
        solver/smt_printer_test.cpp solver/smt_printer_z3_test.cpp solver/smt_op_test.cpp
        solver/smt_assembler_test.cpp solver/sort_mapper_test.cpp)
endif()

add_executable(unit_tests ${TEST_SOURCES})

# std::execution (NVIDIA/stdexec reference implementation) probe: proves the vendored headers are
# reachable through the trust_stdexec interface target.
target_sources(unit_tests PRIVATE stdexec/stdexec_probe_test.cpp)


# -- Torch configuration for unit_tests --
# The `tensor` connector is always built, so the torch-facing tests always link libtorch.
target_include_directories(unit_tests SYSTEM PRIVATE ${LIBTORCH_INCLUDE_DIRS})
target_include_directories(unit_tests PRIVATE ${TRUST_SRC_DIR}/include/runtime)
target_link_directories(unit_tests PRIVATE ${LIBTORCH_LIB_DIRS})
target_link_libraries(unit_tests PRIVATE torch c10 torch_cpu)
target_compile_options(unit_tests PRIVATE -frtti)
target_sources(unit_tests PRIVATE ${TRUST_SRC_DIR}/runtime/tensor.cpp)
# The primary libtorch tree and stdexec are fetched at CONFIGURE time (cmake/vendor_deps.cmake),
# so their headers/libs already exist when the test binary is built.

# -- Link all libraries --
target_link_libraries(unit_tests PRIVATE
    ast_lib
    diag_lib
    semantic_lib
    # Стадия/зоны optimize тестируются напрямую (`test/unit/optimize/*`): ребро pipeline->optimize
    # теперь PRIVATE (в публичных заголовках pipeline только контракт `representation`), поэтому
    # библиотека стадии линкуется тестовым таргетом явно.
    optimize_lib
    representation_lib
    # The C++ generator ships as the runtime plugin libtrust-cpp.so; the unit binary links it
    # (its symbols are needed by the direct CppTranspiler tests) and the loader registers its entry.
    trust_backend_cpp
    types_lib
    pipeline_lib
    builddriver_lib
    toolchain_lib
    module_loader_lib
    debug_lib
    lsp_lib
    playground_lib
    solver_lib
    syntax_lib
    formatter_lib
    # LLVM headers are used directly by sourcemap/hash tests; the target centralizes the
    # -idirafter handling (see the trust_llvm_dirs comment in the root CMakeLists).
    trust_llvm_dirs
    gmp_interface
    trust_stdexec
    # The coroutine executor `trust::AsyncPool` is compiled into trust-runtime (stdexec engine);
    # unit tests using it link the runtime library.
    trust_runtime_static
    ${CMAKE_DL_LIBS}
    GTest::gtest
)

# The mangling unit test links libtrust-llvm.so (LLVM backend implementation) - only when built.
if(TRUST_BUILD_LLVM_BACKEND)
    target_link_libraries(unit_tests PRIVATE trust_backend_llvm)
endif()

# The solver unit tests link libtrust-smt.so (SMT backend implementation) - only when built.
if(TRUST_BUILD_SMT_BACKEND)
    target_link_libraries(unit_tests PRIVATE trust_backend_smt)
    # Gates the SMT-dependent unit tests (see backend_stage_test.cpp).
    target_compile_definitions(unit_tests PRIVATE TRUST_HAS_SMT_BACKEND=1)
endif()

# -- Test data directory --
# TEST_DATA_DIR определён как CACHE-переменная в корневом CMakeLists.txt.
# Локально не переопределяем - используем глобальную.
file(MAKE_DIRECTORY "${TEST_DATA_DIR}")

target_include_directories(unit_tests PRIVATE
    ${CMAKE_BINARY_DIR}/include
    ${CMAKE_BINARY_DIR}/syntax
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/runtime
    ${CMAKE_SOURCE_DIR}/include/stdlib/core
)

target_compile_definitions(unit_tests PRIVATE
    TEST_DATA_DIR="${TEST_DATA_DIR}"
    TRUST_BINARY_PATH="${CMAKE_BINARY_DIR}/trustc"
    TRUST_RUNTIME_STATIC_PATH="${CMAKE_BINARY_DIR}/trust-runtime.a"
    TRUST_RUNTIME_SHARED_PATH="${CMAKE_BINARY_DIR}/trust-runtime.so"
    TRUST_RATIONAL_HPP_PATH="${PROJECT_INCLUDE_DIR}/stdlib/core/builtin/rational.hpp"
    LEXGEN_REAL_LEXER="${CMAKE_SOURCE_DIR}/include/syntax/lexer/lexer.l"
)

# Unit tests link/run against the built trust-runtime libraries.
add_dependencies(unit_tests trust_runtime trust_runtime_static)

target_compile_options(unit_tests PRIVATE
    -Wno-unused-result
    -Wno-error=old-style-cast
    -Wno-error=switch
)

# stack_check_runtime_test.cpp автономно тестирует trust::stack_check: для
# get_stack_limit()/check_stack_limit() нужна секция .stack_sizes (только этот файл).
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/stack_check_runtime_test.cpp
    PROPERTIES COMPILE_OPTIONS "-fstack-size-section"
)

# -- Backend plugin for the unit tests --
# The tensor loader is compiled into unit_tests (src/runtime/tensor.cpp, torch-agnostic); it
# dlopens a backend plugin next to the test binary. The plugin matches the PRIMARY libtorch variant
# that the test binary links — two torch trees cannot coexist in one process (cmake/vendor_deps.cmake).
if(TRUST_PRIMARY_TORCH_VARIANT AND TARGET tensor_torch_${TRUST_PRIMARY_TORCH_VARIANT})
    add_dependencies(unit_tests tensor_torch_${TRUST_PRIMARY_TORCH_VARIANT})
    # The loader (compiled into unit_tests) discovers plugins next to the test executable by
    # enumerating `libtrust-tensor-torch-*-<abi>.so`; its runtime facts come from the variant name.
    add_custom_command(TARGET unit_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink
            ${CMAKE_BINARY_DIR}/libtrust-tensor-torch-${TRUST_PRIMARY_TORCH_VARIANT}-${TRUST_VERSION_MAJOR}.so
            ${CMAKE_CURRENT_BINARY_DIR}/libtrust-tensor-torch-${TRUST_PRIMARY_TORCH_VARIANT}-${TRUST_VERSION_MAJOR}.so
        COMMENT "Symlinking primary tensor provider plugin for unit tests"
    )
endif()

# -- Integration test executables for debug component --

# gdb_debuggee - standalone программа, используемая как debuggee для GDB
add_executable(gdb_debuggee
    ${CMAKE_CURRENT_SOURCE_DIR}/debug/gdb_debuggee.cpp
)
target_include_directories(gdb_debuggee PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(gdb_debuggee PRIVATE utils_lib)
target_compile_options(gdb_debuggee PRIVATE -g -fno-pie)
target_link_options(gdb_debuggee PRIVATE -fno-pie -no-pie)

# gdb_main - test GDB via GdbDebug wrapper
add_executable(gdb_main
    ${CMAKE_CURRENT_SOURCE_DIR}/debug/gdb_main.cpp
)
target_link_libraries(gdb_main PRIVATE debug_lib)
target_include_directories(gdb_main PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/debug
    ${CMAKE_SOURCE_DIR}/include
)
# -- CTest registration --
# Единый бинарник unit_tests (одна линковка). В тестовом прогоне он делится на ШАРДЫ через
# `--gtest_filter` (TRUST_UNIT_SHARDS, default 4), чтобы `ctest -j` параллелил их на разных ядрах.
# Наборы первых букв сьютов ниже — РАЗБИЕНИЕ множества сьютов: каждая буква ровно в одном шарде,
# покрыты A-Z и '_' (catch-all). Разбиение проверяет тест unit_shards_partition (см. ниже), так что
# новый сьют с «неожиданной» первой буквой падает тестом, а не молча выпадает из прогона.
set(TRUST_UNIT_SHARDS 4 CACHE STRING "number of parallel CTest shards for unit_tests (0/1 = single)")
option(TRUST_UNIT_SINGLE "register unit_tests as ONE compact CTest entry" OFF)
# Seed перемешивания: 0 — случайный порядок на каждый прогон; иное значение — воспроизводимый порядок.
# Порядок тестов не должен влиять на результат: --gtest_shuffle выявляет скрытые межтестовые зависимости.
set(TRUST_GTEST_SEED 0 CACHE STRING "gtest --gtest_random_seed for unit runs (0 = random)")

# Первые буквы сьютов по шардам — ЕДИНСТВЕННЫЙ источник и для фильтров, и для теста разбиения.
set(_unit_shard_chars1 "P;E;G;H;I;K;N;U;V;W;_")
set(_unit_shard_chars2 "M;C;L;B")
set(_unit_shard_chars3 "S;R;O;D;F")
set(_unit_shard_chars4 "T;A")

# _unit_filter(<out> <chars>): "P;E" -> "P*:E*" (формат --gtest_filter).
function(_unit_filter _out _chars)
    set(_filter "")
    foreach(_c IN LISTS _chars)
        if(_filter STREQUAL "")
            set(_filter "${_c}*")
        else()
            set(_filter "${_filter}:${_c}*")
        endif()
    endforeach()
    set(${_out} "${_filter}" PARENT_SCOPE)
endfunction()

# trust_add_test_suite требует TIMEOUT/FIXTURES_SETUP; шард — та же программа с фильтром.
# --gtest_shuffle: порядок тестов перемешивается → прогон проверяет независимость от порядка.
function(trust_register_unit_shard _name _filter)
    trust_add_test_suite(${_name}
        TIMEOUT 300
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        FIXTURES_SETUP "${TRUST_SUITE_FIXTURES}"
        COMMAND $<TARGET_FILE:unit_tests>
                --gtest_shuffle --gtest_random_seed=${TRUST_GTEST_SEED}
                --gtest_filter=${_filter}
    )
endfunction()

if(TRUST_UNIT_SINGLE OR NOT TRUST_UNIT_SHARDS GREATER 1)
    trust_add_test_suite(unit_tests
        TIMEOUT 300
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        # Final stage examples_tests/package tests run only after the early suites pass.
        FIXTURES_SETUP "${TRUST_SUITE_FIXTURES}"
        COMMAND $<TARGET_FILE:unit_tests>
                --gtest_shuffle --gtest_random_seed=${TRUST_GTEST_SEED}
    )
else()
    _unit_filter(_filter1 "${_unit_shard_chars1}")
    _unit_filter(_filter2 "${_unit_shard_chars2}")
    _unit_filter(_filter3 "${_unit_shard_chars3}")
    _unit_filter(_filter4 "${_unit_shard_chars4}")
    trust_register_unit_shard(unit_tests_shard1 "${_filter1}")
    trust_register_unit_shard(unit_tests_shard2 "${_filter2}")
    trust_register_unit_shard(unit_tests_shard3 "${_filter3}")
    trust_register_unit_shard(unit_tests_shard4 "${_filter4}")

    # Контракт разбиения: буквы шардов задают НЕПЕРЕСЕКАЮЩЕЕСЯ покрытие всех сьютов.
    # Группировка букв по шардам проверяемому свойству не нужна — тесту передаётся плоский список.
    set(_unit_shard_letters
        "${_unit_shard_chars1};${_unit_shard_chars2};${_unit_shard_chars3};${_unit_shard_chars4}")
    trust_add_test_suite(unit_shards_partition
        TIMEOUT 120
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/check_shards.sh $<TARGET_FILE:unit_tests>
                ${_unit_shard_letters}
    )
endif()