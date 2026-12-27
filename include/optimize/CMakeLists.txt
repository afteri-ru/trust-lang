# include/optimize/CMakeLists.txt
# Стадия оптимизации: точка входа стадии и логика анализа (внутренний подкаталог `analysis/`).
# Контракт факта «представление значения» живёт в отдельном header-only компоненте `representation`
# (кодоген зависит от контракта, а не от анализа). Зоны анализа — в `analysis/`
# (binding → eligibility/декларация → usage → eligibility/факты → decision → materialize);
# фаза `Optimize` конвейера только вызывает стадию ([pipeline.declarative]). Вход — HIR + семантика + hotness.

trust_component(optimize
    INTERNAL_DIRS analysis
    PUBLIC_HEADERS stage.hpp
    SOURCES analysis/binding.cpp analysis/build.cpp analysis/decision.cpp analysis/eligibility.cpp analysis/inventory.cpp analysis/materialize.cpp analysis/report.cpp analysis/signature.cpp analysis/usage.cpp
    LINK_PUBLIC representation_lib types_lib utils_lib trust_contract_include_dirs
    # Атрибуты/HIR/hotness/AST-узлы/SemanticModel/диагностика читаются только реализацией зон;
    # в публичном `stage.hpp` — forward-декларации -> PRIVATE.
    LINK_PRIVATE semantic_lib diag_lib ast_lib attrs_lib ir_lib
)
