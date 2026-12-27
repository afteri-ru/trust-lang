# include/target/CMakeLists.txt
# Target contract: целевые (target-specific) C++-факты, вынесенные ВНЕ языковой модели
# (`types`/`ast`) — [fact.owner]/[fact.delegated]/[target.facts-owner]. Владелец — per-run `TargetContract`; потребители читают через
# порт `Context::target()`. Компонент НЕ зависит от `types`/`ast`: `analysis_lib` не линкует `ast_lib`,
# а `target/representation_ops.hpp` включает только leaf-каталог `analysis/representation_operations.hpp`
# ([representation.operation-catalog]), поэтому `target` не тянет ast/types.
# Целевые факты и раскладка — `ARCHITECTURE.md` §4, [target.facts-owner]/[toolchain.outside-pipeline].

trust_component(target
    INTERNAL_DIRS facts
    PUBLIC_HEADERS target.hpp target_info.hpp cpp_standard.hpp cpp_features.hpp cpp_include.hpp cpp_name_parts.hpp cpp_name_codec.hpp cpp_string_class.hpp triple.hpp decl_cpp_facts.hpp type_cpp_facts.hpp method_delegates.hpp runtime_symbols.hpp representation_ops.hpp
    SOURCES
        facts/triple.cpp facts/cpp_standard.cpp facts/decl_cpp_facts.cpp facts/type_cpp_facts.cpp facts/method_delegates.cpp facts/runtime_symbols.cpp facts/cpp_name.cpp
    LINK_PUBLIC location_lib analysis_lib trust_contract_include_dirs
    LINK_PRIVATE trust_llvm_dirs LLVMTargetParser LLVMSupport
)
