#pragma once

// ЕДИНСТВЕННЫЙ источник встроенных рефлекторов компилятора (`_name_(...)`).
//
// Рефлектор — НЕ идентификатор программы: объявить `_name_` нельзя (пространство `_..._`
// зарезервировано, см. `types/call/operator_registry.hpp::isSystemName`); значение/тип он
// получает только на компиляции из фактов владельцев (`TypeStore`, `AttrPool`, `Symbol`).
//
// X-macro: X(EnumName, "surface_spelling", ArgKind, ("description")) — из него производятся enum,
// таблицы имён/описаний, справка и LSP. Хранится ОДНО
// поверхностное имя (`fields`); reserved-форма (`_fields_`) — производная проекция.
// Второй список имён запрещён (R1).
//
// ArgKind:
//   kTypeOrValue   - один аргумент: тип (`:T`) или значение (его статический тип);
//   kType          - один аргумент-тип, ОБЯЗАТЕЛЬНО с сигилом `:` (иначе -Wreflect-arg);
//   kTypeOrDecl    - `:T` резолвится как символ объявления (достижим абстрактный шаблон);
//   kDecl          - один аргумент: имя, разрешимое в объявление;
//   kDeclAndString - два аргумента: объявление и строковый литерал (имя атрибута);
//   kTypeAndField  - два аргумента: тип-объявление (`:T`) и строковый литерал (имя поля record);
//   kTypeFieldAttr - три аргумента: тип-объявление (`:T`), имя поля record и имя атрибута (строки);
//   kOperatorSymbol - один аргумент: литерал системного имени оператора (`==`, `[]`, ...).

#define TRUST_REFLECT_BUILTINS(X)                                                                                                                       \
    X(TypeName, "typename", ReflectArgKind::kTypeOrValue, ("Static type name of a value or a type (Trust form)"))                                      \
    X(Fields, "fields", ReflectArgKind::kTypeOrValue,                                                                                                  \
      ("Own fields of a record type: field name -> type name, in declaration order (forward declarations are an error)"))                              \
    X(FieldNames, "fieldnames", ReflectArgKind::kTypeOrValue, ("Own field names of a record type, in declaration order"))                               \
    X(AllFields, "allfields", ReflectArgKind::kTypeOrValue,                                                                                            \
      ("All fields of a record type including bases: field name -> type name (own fields first, then bases depth-first)"))                             \
    X(Bases, "bases", ReflectArgKind::kType, ("Direct base types of a record type, in declaration order (type argument with ':' sigil)"))              \
    X(Methods, "methods", ReflectArgKind::kType, ("Own method/member keys of a record type, lexicographically (overloads collapse into one key)"))      \
    X(EnumeratorNames, "enumeratornames", ReflectArgKind::kType, ("Enumerator names of an enum type, in declaration order"))                            \
    X(AlternativeNames, "alternativenames", ReflectArgKind::kType,                                                                                    \
      ("Alternative (payload/bare) member names of a variant type, in declaration order"))                                                            \
    X(TemplateParams, "templateparams", ReflectArgKind::kTypeOrDecl,                                                                                   \
      ("Template parameter names of a type or of a template declaration (empty array for a non-template)"))                                            \
    X(Attributes, "attributes", ReflectArgKind::kDecl, ("Attribute names attached to a declaration (variable/function/type), in attachment order"))     \
    X(Attribute, "attribute", ReflectArgKind::kDeclAndString,                                                                                          \
      ("Arguments of one attribute of a declaration: attribute(decl, \"name\") -> Array<StrChar> (absent attribute is an error)"))                 \
    X(HasAttribute, "hasattribute", ReflectArgKind::kDeclAndString,                                                                                    \
      ("Whether a declaration has the named attribute: hasattribute(decl, \"name\") -> Bool"))                                                         \
    X(FieldAttributes, "fieldattributes", ReflectArgKind::kTypeAndField,                                                                               \
      ("Attribute names of a record field: fieldattributes(:T, \"field\") -> Array<StrChar> (attachment order; unknown field is an error)"))           \
    X(FieldAttribute, "fieldattribute", ReflectArgKind::kTypeFieldAttr,                                                                                \
      ("Arguments of one attribute of a record field: fieldattribute(:T, \"field\", \"name\") -> Array<StrChar> (absent attribute is an error)"))       \
    X(HasFieldAttribute, "hasfieldattribute", ReflectArgKind::kTypeFieldAttr,                                                                          \
      ("Whether a record field has the named attribute: hasfieldattribute(:T, \"field\", \"name\") -> Bool"))                                           \
    X(FuncName, "funcname", ReflectArgKind::kOperatorSymbol,                                                                                          \
      ("System (dunder) name of an operator symbol: funcname(`==`) -> \"_eq_\" (unknown symbol is an error)"))