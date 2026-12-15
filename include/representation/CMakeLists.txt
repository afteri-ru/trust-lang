# include/representation/CMakeLists.txt
# Контракт факта «представление значения» (T1/T2/T3) — ТОЛЬКО тип факта и его аксессоры.
# Владелец/писатель факта — компонент `optimize` (стадия `Optimize`); читатель — кодоген.
# Header-only: значений/логики нет, поэтому зависимости — только модели узла/TypeId/EXPECT.

trust_component(representation
    INTERFACE
    PUBLIC_HEADERS table.hpp
    LINK_PUBLIC ast_lib types_lib utils_lib trust_contract_include_dirs
)