#pragma once

// ЕДИНСТВЕННЫЙ источник встроенных рефлекторов компилятора (`_name_(...)`).
//
// Рефлектор — НЕ идентификатор программы: объявить `_name_` нельзя (пространство `_..._`
// зарезервировано, см. `types/call/operator_registry.hpp::isSystemName`); значение/тип он
// получает только на компиляции из фактов владельцев (`TypeStore`, `AttrPool`, `Symbol`).
//
// Модель — «хэндл сущности» (аналог C++26 `std::meta::info`): рефлексия адресует СУЩНОСТЬ
// (тип / объявление / член) через хэндл-выражения (`type_of_`, `decl_of_`, `member_of_`), а
// запросы-рефлекторы (`name_of_`, `annotations_of_`, `access_of_`, …) единообразно применимы к
// сущности. Хэндл не существует в рантайме: он ОБЯЗАН быть аргументом запроса.
//
// X-macro: X(EnumName, "surface_spelling", ArgKind, ("description")) — из него производятся enum,
// таблицы имён/описаний, справка и LSP. Хранится ОДНО поверхностное имя (`name_of`);
// reserved-форма (`_name_of_`) — производная проекция. Второй список имён запрещён ([fact.owner]).
//
// ArgKind:
//   kEntity          - один аргумент-сущность: значение (его тип), тип (`:T`) либо хэндл
//                      (`member_of_(...)`/`decl_of_(...)`);
//   kEntityAndString - сущность + строковый литерал (имя атрибута);
//   kDecl            - имя объявления, разрешимое в объявление (`decl_of_`);
//   kTypeAndField    - тип-объявление (`:T`) + имя члена-строки (`member_of_`);
//   kOperatorSymbol  - литерал системного имени оператора (`==`, `[]`, ...).

#define TRUST_REFLECT_BUILTINS(X)                                                                                                                           \
    X(TypeOf, "type_of", ReflectArgKind::kEntity, ("Type entity of a subject (value/type/entity) as a MetaInfo handle"))                                    \
    X(DeclOf, "decl_of", ReflectArgKind::kDecl,                                                                                                             \
      ("Declaration entity handle by name (variable/function/type): decl_of(name) -> MetaInfo (valid only as a query argument)"))                           \
    X(MemberOf, "member_of", ReflectArgKind::kTypeAndField,                                                                                                 \
      ("Member entity handle of a record/enum/variant by name: member_of(:T, \"name\") -> MetaInfo (valid only as a query argument)"))                      \
    X(NameOf, "name_of", ReflectArgKind::kEntity, ("Name of a reflected entity (type/declaration/member)"))                                                 \
    X(Structure, "structure", ReflectArgKind::kEntity,                                                                                                      \
      ("Static structure of a type: record -> Name{field: Type, ...} (incl. private); variant -> Name{member[: Type], ...}; enum -> Name{member, ...}; "    \
       "otherwise the type name"))                                                                                                                          \
    X(Annotations, "annotations_of", ReflectArgKind::kEntity, ("Attribute names attached to a reflected entity, in attachment order"))                      \
    X(Annotation, "annotation_of", ReflectArgKind::kEntityAndString,                                                                                        \
      ("Arguments of one attribute of a reflected entity: annotation_of(entity, \"name\") -> Array<StrChar> (absent attribute is an error)"))               \
    X(HasAnnotation, "has_annotation", ReflectArgKind::kEntityAndString,                                                                                    \
      ("Whether a reflected entity has the named attribute: has_annotation(entity, \"name\") -> Bool"))                                                     \
    X(AccessOf, "access_of", ReflectArgKind::kEntity,                                                                                                       \
      ("Visibility of a record field: access_of(member_of(:T, \"field\")) -> StrChar (\"public\"/\"protected\"/\"private\")"))                              \
    X(IsAlternative, "is_alternative", ReflectArgKind::kEntity,                                                                                             \
      ("Whether a member is a value alternative of a variant (payload/bare), rather than a constant member"))                                               \
    X(ValueOf, "value_of", ReflectArgKind::kEntity, ("Value (Int64) of an enumerator member"))                                                              \
    X(IsRecord, "is_record", ReflectArgKind::kEntity, ("Whether the entity's type is a record (struct/class) type: is_record(:T) -> Bool"))                 \
    X(IsEnum, "is_enum", ReflectArgKind::kEntity, ("Whether the entity's type is an enum type: is_enum(:T) -> Bool"))                                       \
    X(IsVariant, "is_variant", ReflectArgKind::kEntity, ("Whether the entity's type is a variant type: is_variant(:T) -> Bool"))                            \
    X(IsTemplate, "is_template", ReflectArgKind::kEntity, ("Whether the entity's type is a template (has template parameters): is_template(:T) -> Bool"))   \
    X(DataMembers, "data_members_of", ReflectArgKind::kEntity,                                                                                              \
      ("Own data members of a record type: field name -> type identity MetaInfo, in declaration order"))                                                    \
    X(DataMemberNames, "data_member_names_of", ReflectArgKind::kEntity, ("Own data member names of a record type, in declaration order"))                   \
    X(AllDataMembers, "all_data_members_of", ReflectArgKind::kEntity,                                                                                       \
      ("All data members of a record type including bases: field name -> type identity MetaInfo (own first, then bases depth-first)"))                      \
    X(Methods, "methods_of", ReflectArgKind::kEntity, ("Own method/member keys of a record type, lexicographically (overloads collapse into one key)"))     \
    X(Enumerators, "enumerators_of", ReflectArgKind::kEntity, ("Enumerator names of an enum type, in declaration order"))                                   \
    X(Alternatives, "alternatives_of", ReflectArgKind::kEntity, ("Alternative (payload/bare) member names of a variant type, in declaration order"))        \
    X(Bases, "bases_of", ReflectArgKind::kEntity, ("Direct base types of a record type, in declaration order"))                                             \
    X(TemplateParams, "template_parameters_of", ReflectArgKind::kEntity, ("Template parameter names of a type (empty array for a non-template)"))           \
    X(FuncName, "operator_name_of", ReflectArgKind::kOperatorSymbol,                                                                                        \
      ("System (dunder) name of an operator symbol: operator_name_of(`==`) -> \"_eq_\" (unknown symbol is an error)"))                                      \
    X(IsField, "is_field", ReflectArgKind::kEntity, ("Whether a member is a data field of a record: is_field(member_of(:T, \"f\")) -> Bool"))               \
    X(IsMethod, "is_method", ReflectArgKind::kEntity, ("Whether a member is a method of a record: is_method(member_of(:T, \"m\")) -> Bool"))                \
    X(IsEnumerator, "is_enumerator", ReflectArgKind::kEntity,                                                                                               \
      ("Whether a member is an enumerator of an enum type: is_enumerator(member_of(:E, \"X\")) -> Bool"))                                                   \
    X(IsConstantMember, "is_constant_member", ReflectArgKind::kEntity,                                                                                      \
      ("Whether a variant member is a constant member (has a value), rather than a value alternative: is_constant_member(member_of(:V, \"m\")) -> Bool"))   \
    X(IsScopedEnum, "is_scoped_enum", ReflectArgKind::kEntity,                                                                                              \
      ("Whether the entity's type is a scoped/wrapped enum (:Enum with non-integer value type): is_scoped_enum(:E) -> Bool"))                               \
    X(IsCompleteType, "is_complete_type", ReflectArgKind::kEntity,                                                                                          \
      ("Whether the entity's type is complete (record shape materialized; a forward declaration is incomplete): is_complete_type(:T) -> Bool"))             \
    X(ParentOf, "parent_of", ReflectArgKind::kEntity,                                                                                                       \
      ("Owning type of a reflected member as a MetaInfo handle: parent_of(member_of(:T, \"m\")) -> MetaInfo (a non-member entity is an error)"))            \
    X(ReturnTypeOf, "return_type_of", ReflectArgKind::kEntity,                                                                                              \
      ("Declared return type of a function declaration: return_type_of(decl_of(f)) -> MetaInfo (a non-function entity is an error)"))                       \
    X(ParametersOf, "parameters_of", ReflectArgKind::kEntity,                                                                                               \
      ("Declared parameter TYPES of a function declaration as an array: parameters_of(decl_of(f)) -> Array<MetaInfo> (a non-function entity is an error)")) \
    X(StaticDataMembers, "static_data_members_of", ReflectArgKind::kEntity,                                                                                 \
      ("Static data members of a record declaration: member name -> type identity MetaInfo (declaration order; empty for none)"))
