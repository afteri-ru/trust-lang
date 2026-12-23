# cmake/manual.cmake
# Единый источник перечня документов-первоисточников, поставляемых в каталог manual/
# (общий для distribution-архива и .deb). Каталог manual/ копируется целиком вместе с
# инструкцией (AGENTS.md, README.md); документы-первоисточники перечислены ниже.
# Пути — относительные от корня проекта.

set(TRUST_MANUAL_DOC_RELPATHS
    include/types/type/TYPE.md
    include/types/type/REFType.md
    include/types/type/CONST.md
    include/syntax/grammar/SYNTAX.md
    include/syntax/grammar/GRAMMAR.md
    include/syntax/lexer/NAMING.md
    include/syntax/macro/MACRO.md
    include/semantic/ref/DEPENDENT_CHECKER.md
    include/semantic/typer/TYPE_INFERENCE.md
    include/solver/VERIFICATION_ENVELOPE.md
    include/diag/OPTIONS.md
    manual/trust-import.md
)

# Примеры-исходники (.src/.hpp), поставляемые в <dest>/manual/examples вместе с инструкцией.
# Отобраны как самостоятельные сценарии, полезные при портировании легаси C/C++:
# интероп типов/функций, C-callback (указатель на функцию), union/bitfields, C-enum,
# владение ресурсом (deleter), shared/weak-ссылки, std::*-классы без адаптера.
# Файлы копируются ПЛОСКО в один каталог manual/examples (уникальные базовые имена).
set(TRUST_MANUAL_EXAMPLE_RELPATHS
    test/lit/pipeline/e2e/native/legacy_enum.hpp
    test/lit/pipeline/e2e/native/cenum_interop_run.src
    test/lit/pipeline/e2e/cenum_codegen.src
    test/lit/pipeline/e2e/native/legacy_union_bits.hpp
    test/lit/pipeline/e2e/native/legacy_union_bits_run.src
    test/lit/pipeline/e2e/native/legacy_callback.h
    test/lit/pipeline/e2e/native/callback_c_function_pointer_run.src
    test/lit/pipeline/e2e/native/legacy_sass.hpp
    test/lit/pipeline/e2e/native/allocator_string_import_run.src
    test/lit/pipeline/e2e/native/native_alias_import_run.src
    test/lit/pipeline/e2e/native/legacy_checksum.hpp
    test/lit/pipeline/e2e/native/method_replace_adapter_run.src
    test/lit/pipeline/e2e/visitor_no_crtp_run.src
    test/lit/pipeline/e2e/native/legacy_visitor.hpp
    test/lit/pipeline/e2e/native/cast_native_downcast_run.src
    test/lit/pipeline/e2e/native/stdcpp_run.src
    test/lit/pipeline/e2e/native/link.src
    test/lit/pipeline/e2e/run/lambda_function_address.src
    test/lit/pipeline/e2e/reference/attribute/deleter/free.src
    test/lit/pipeline/e2e/reference/declaration/symbolic/shared.src
    test/lit/pipeline/e2e/native/platform_open.hpp
    test/lit/pipeline/e2e/native/platform_select_run.src
    test/lit/pipeline/e2e/feature_select_run.src
    test/lit/pipeline/e2e/native/stdcpp_filesystem.src
    test/lit/pipeline/e2e/try/exc_what.src
    test/lit/pipeline/e2e/try/rethrow_native.src
    test/lit/pipeline/e2e/with/with_group_capture.src
    test/lit/pipeline/e2e/string_single_char_literal_run.src
    test/lit/pipeline/e2e/operator/keyword_macros_run.src
    # Примеры из обратной связи (порт LibSass): weak/восстановление, цепочки после `(*r)`,
    # dot-сигил против макроса, namespace против C-символа.
    test/lit/feedback/weak_liveness_api_run.src
    test/lit/feedback/weak_field_reset_projection_run.src
    test/lit/feedback/chain_member_after_deref_run.src
    test/lit/feedback/has_member_dot_ok.src
    test/lit/feedback/cpp_namespace_round_migration_run.src
    test/lit/feedback/ns_qualified_call_run.src
    test/lit/feedback/strspan_sub_semantics_run.src
    test/lit/feedback/strchar_to_std_string_recipe_run.src
    test/lit/feedback/ref_param_value_run.src
    test/lit/feedback/shared_covariance_ctor_run.src
    test/lit/feedback/shared_inplace_ctor_run.src
    test/lit/feedback/sync_shared_emplace_run.src
    test/lit/feedback/shared_from_this_run.src
    test/lit/feedback/shared_impl_migration_run.src
    test/lit/feedback/float_sci_literal_run.src
    # Смешанная сборка (R19) и безопасные приёмы времени жизни представлений (R01/R02/R17).
    test/lit/feedback/fixtures/mixed_build_add.src
    test/lit/feedback/fixtures/mixed_build_main.cpp
    test/lit/feedback/dependent_lifetime_recipe_run.src
    # Обратная связь: прямой C++-ABI экспорт std::string, ref<shared<T>> deref, doc-блок в классе, const-метод на const ref.
    test/lit/feedback/std_string_abi_export.src
    test/lit/feedback/ref_shared_deref_run.src
    test/lit/feedback/doc_comment_multiline_class.src
    test/lit/feedback/const_ref_method_fixed.src
    test/lit/feedback/ref_container_alias_run.src
)

# trust_copy_manual(<src_dir> <dest_dir>)
# Копирует каталог <src_dir>/manual (инструкция + README + examples/README.md), документы-первоисточники
# и самостоятельные примеры (TRUST_MANUAL_EXAMPLE_RELPATHS) в <dest_dir>/manual.
# Один вызов — одинаковый набор данных для архива и .deb.
function(trust_copy_manual _src_dir _dest_dir)
    file(MAKE_DIRECTORY "${_dest_dir}/manual")
    file(COPY "${_src_dir}/manual" DESTINATION "${_dest_dir}")
    set(_docs "")
    foreach(_rel IN LISTS TRUST_MANUAL_DOC_RELPATHS)
        list(APPEND _docs "${_src_dir}/${_rel}")
    endforeach()
    file(COPY ${_docs} DESTINATION "${_dest_dir}/manual")
    # Самостоятельные примеры для портирования — в отдельный каталог поставки.
    set(_examples "")
    foreach(_rel IN LISTS TRUST_MANUAL_EXAMPLE_RELPATHS)
        list(APPEND _examples "${_src_dir}/${_rel}")
    endforeach()
    if(_examples)
        file(MAKE_DIRECTORY "${_dest_dir}/manual/examples")
        file(COPY ${_examples} DESTINATION "${_dest_dir}/manual/examples")
    endif()
endfunction()