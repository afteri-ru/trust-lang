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

# trust_copy_manual(<src_dir> <dest_dir>)
# Копирует каталог <src_dir>/manual (инструкция + README) и документы-первоисточники
# в <dest_dir>/manual. Один вызов — одинаковый набор данных для архива и .deb.
function(trust_copy_manual _src_dir _dest_dir)
    file(MAKE_DIRECTORY "${_dest_dir}/manual")
    file(COPY "${_src_dir}/manual" DESTINATION "${_dest_dir}")
    set(_docs "")
    foreach(_rel IN LISTS TRUST_MANUAL_DOC_RELPATHS)
        list(APPEND _docs "${_src_dir}/${_rel}")
    endforeach()
    file(COPY ${_docs} DESTINATION "${_dest_dir}/manual")
endfunction()