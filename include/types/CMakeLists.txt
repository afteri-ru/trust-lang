# include/types/CMakeLists.txt
# Types library - type system infrastructure

trust_component(types
    PUBLIC_DIRS call func names reflect registry subst type
    PUBLIC_HEADERS group.hpp intrinsics.hpp type_system.hpp type_data.hpp type_id.hpp
                   typekind.hpp types.hpp call.hpp names.hpp type_read.hpp inheritance.hpp visibility.hpp
                   access_policy.hpp reflect.hpp type_subtype.hpp union_closure.hpp tensor_source.hpp tensor_broadcast.hpp
    SOURCES
        type/access_policy.cpp
        reflect/reflect_builtin.cpp
        registry/registry.cpp registry/type_store.cpp registry/type_store_projection.cpp registry/type_store_shape.cpp
        registry/type_name_index.cpp
        registry/named_type_registrar.cpp registry/builtin_core_builder.cpp
        registry/builtin_core_builder_registration.cpp
        registry/builtin_registry.cpp
        registry/structural_interner.cpp registry/structural_interner_containers.cpp registry/structural_interner_ref.cpp
        registry/type_printer.cpp registry/type_printer_trust.cpp
        registry/method_table.cpp registry/method_table_lookup.cpp registry/type_read.cpp
        registry/callable_registry.cpp
        subst/template_subst.cpp
        func/fn_identity.cpp func/fn_identity_code.cpp
        type/ref_type.cpp type/ref_modifiers.cpp type/storage_key.cpp type/site_visibility.cpp
    LINK_PUBLIC analysis_lib attrs_lib location_lib trust_contract_include_dirs
    LINK_PRIVATE diag_lib
)
