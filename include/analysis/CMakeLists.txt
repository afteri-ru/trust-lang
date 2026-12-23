# include/analysis/CMakeLists.txt
# Продукты анализа, читаемые БЭКЕНДАМИ и верификатором: поведенческие режимы компилятора
# (BehavioralModes), классификация рантайм-проверок (RuntimeCheckKind) и нейтральный каталог
# операций представления ([representation.operation-catalog]). Header-only: правила анализа живут в `semantic`, структура тела — в
# `ir`, символы — в `symbols`. Компонент не линкует `ast_lib`: leaf-заголовки каталога
# (`representation_operations.hpp`, `modes.hpp`, `builtin_class.hpp`) не зависят от `ast`, поэтому
# `target` читает каталог [representation.operation-catalog] без транзитивной зависимости от `types`/`ast`; ast-зависимые
# заголовки (`representation_operation_facts.hpp`, `runtime_checks.hpp`, `type_check_metadata.hpp`)
# требуют `ast` от потребителя (у всех бэкендов/верификатора он есть).

trust_component(analysis
    INTERFACE
    PUBLIC_HEADERS representation_operations.hpp representation_operation_facts.hpp modes.hpp runtime_checks.hpp type_check_metadata.hpp builtin_class.hpp
                   builtin_catalog.hpp
    LINK_PUBLIC location_lib trust_contract_include_dirs
)
