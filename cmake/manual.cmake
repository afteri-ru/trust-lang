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
    test/lit/pipeline/e2e/native/stdcpp_run.src
    test/lit/pipeline/e2e/native/link.src
    test/lit/pipeline/e2e/run/lambda_function_address.src
    test/lit/pipeline/e2e/reference/attribute/deleter/free.src
    test/lit/pipeline/e2e/reference/attribute/reftype/shared.src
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