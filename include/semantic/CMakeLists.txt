# include/semantic/CMakeLists.txt
# Semantic analyzer library - symbol table, AST analysis, type checking

trust_component(semantic
    PUBLIC_DIRS core ref verify
    INTERNAL_DIRS decl typer
    PUBLIC_HEADERS analysis_api.hpp diag.hpp literal_type_name.hpp solver.hpp semantic_model.hpp
    SOURCES
        core/semantic_model.cpp
        core/pass.cpp core/namespace_scope.cpp core/type_resolver.cpp core/expr_facts.cpp
        core/pass_runner.cpp core/capture_last_result.cpp core/chained_comparison.cpp core/name_resolution.cpp
        core/name_resolution_nodes.cpp core/name_res_check.cpp core/type_check_planner.cpp core/local_name.cpp
        core/macro_expander.cpp core/symbol_collector.cpp core/reflect_expander.cpp
        core/reflect/reflect_value.cpp core/reflect/reflect_diag.cpp core/reflect/reflect_member.cpp
        decl/decl_analyzer.cpp decl/var_decl_analyzer.cpp decl/func_decl_analyzer.cpp
        decl/exported_signature_check.cpp decl/type_completeness.cpp decl/func_signature_check.cpp
        decl/attr_applicability.cpp decl/static_view_check.cpp
        decl/destructure_analyzer.cpp decl/type_decl_analyzer.cpp decl/class_decl_analyzer.cpp
        decl/record_decl_analyzer.cpp decl/type_declaration.cpp decl/enum_decl_analyzer.cpp decl/variant_decl_analyzer.cpp
        ref/definite_assignment.cpp ref/stack_check_infer.cpp ref/nativeref.cpp
        ref/dependent_flow.cpp ref/ref_cycle.cpp ref/thread_check.cpp
        typer/arg_casts.cpp typer/type_set.cpp typer/template_param.cpp typer/expr_typer.cpp typer/typer_base.cpp
        typer/binary_typer.cpp typer/container_typer.cpp typer/var_typer.cpp typer/call_typer.cpp typer/call_resolver.cpp
        typer/method_call_typer.cpp typer/ellipsis.cpp typer/ref_typer.cpp typer/access_resolver.cpp
        typer/extension_lookup.cpp typer/variant_access.cpp typer/bound_extensions.cpp typer/closed_dispatch.cpp
        typer/operator_check.cpp typer/operator_resolve.cpp typer/tensor_method_signature.cpp typer/format_call.cpp
        verify/verify_typed_ast.cpp verify/provider_check.cpp verify/trust_analyzer.cpp verify/lint.cpp verify/format_check.cpp
        verify/representation_checks.cpp verify/ast_checks.cpp
        verify/naming.cpp
        verify/function_attrs.cpp
    LINK_PUBLIC ast_lib types_lib symbols_lib ir_lib analysis_lib session_lib target_lib stdlib_lib trust_contract_include_dirs
    LINK_PRIVATE module_api_lib gmp_interface
)

# Полнота switch по kind в драйвере обхода (см. ast/kind_dispatch.hpp).
set_source_files_properties(
    ${TRUST_SRC_DIR}/semantic/core/name_resolution.cpp
    PROPERTIES COMPILE_OPTIONS "-Wswitch-enum"
)
