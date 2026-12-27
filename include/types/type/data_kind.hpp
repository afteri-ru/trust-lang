#pragma once
// TypeData-variant, TypeDataKind и типизированные дискриминаторы идентичности (StructuralTag).
// Часть модели данных типов: самостоятельным контрактом НЕ является (umbrella —
// types/type_data.hpp). Набор include повторяет umbrella, чтобы часть компилировалась
// независимо от порядка включения.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "attrs/attr.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "types/call/callable_info.hpp"
#include "types/group.hpp"
#include "types/type/data_payload.hpp"
#include "types/type/ref_type.hpp"
#include "types/type_id.hpp"

namespace trust {

using TypeData = std::variant<SimpleTypeData, FunctionTypeData, ClosureTypeData, TensorTypeData, MemberPointerTypeData, RefTypeData, PackExpansionTypeData,
                              TupleTypeData, EnumTypeData, VariantTypeData, NativeTemplateTypeData, NativeClassTypeData, RecordTypeData, TemplateParamTypeData,
                              TypeSetTypeData, RequirementTypeData, TemplateValueTypeData>;

enum class TypeDataKind : uint8_t {
    kSimple,
    kFunction,
    kClosure,
    kTensor,
    kMemberPointer,
    kRefType,
    kPackExpansion,
    kTuple,
    kEnum,
    kVariant,
    kNativeTemplate,
    kNativeClass,
    kRecord,
    kTemplateParam,
    kTypeSet,
    kRequirement,
    kTemplateValue,
};

/// Slot layout of a function signature: parameter count, C-variadic slot, pack position.
/// Return type and the trust bit are identity parts OUTSIDE the layout (see FunctionTypeData).
struct SlotLayoutTag {
    uint32_t paramCount{0};
    bool hasVariadic{false};
    uint8_t paramPackPosition{0};

    friend bool operator==(const SlotLayoutTag&, const SlotLayoutTag&) = default;
};

/// Language key of a native-template instantiation: the abstract template it instantiates
/// (`std::pair<T>` != `std::tuple<T>` by their abstract template, NOT by a C++ name — the C++ name
/// is a target fact, not part of language identity: [target.facts-owner], §4 ARCHITECTURE.md).
struct NativeTemplateTag {
    TypeId templateOf{INVALID_TYPE_ID};

    friend bool operator==(const NativeTemplateTag&, const NativeTemplateTag&) = default;
};

/// Static tensor shape (`empty` = dynamic/unknown). Same reasoning as `TemplateValueTag`.
struct TensorShapeTag {
    std::vector<uint64_t> shape;

    friend bool operator==(const TensorShapeTag&, const TensorShapeTag&) = default;
};

/// Структура НАБОРА допустимых типов: разбиение упорядоченного списка членов по веткам (число членов
/// каждой ветки: первый — начальный тип, остальные — исключения `-`) + ОТНОШЕНИЕ каждой ветки. Сами
/// члены-типы живут в `TypeKey::children` В КАНОНИЧЕСКОМ порядке (ветки и исключения отсортированы по
/// identity-коду), поэтому порядок записи набора в исходнике в identity не входит. Группировка и
/// отношение — не-типовые факты identity, поэтому они здесь (типизированный тег), а НЕ в
/// `TypeKeyChild::name` (строковое кодирование было бы second serialized representation).
struct TypeSetShapeTag {
    std::vector<uint32_t> branchSizes;          // число членов ветки (root + conjuncts + exclusions)
    std::vector<BoundRelation> branchRelations; // предикат каждой ветки
    /// Число КОНЪЮНКТОВ ветки (группа `op (X, Y, …)` после root); 0 — обычная ветка. В identity
    /// обязательно: иначе `<~(:A,:B)>` и `<~(:A)>` совпали бы ([fact.owner]/[fact.identity]).
    std::vector<uint32_t> branchConjunctCounts;

    friend bool operator==(const TypeSetShapeTag&, const TypeSetShapeTag&) = default;
};

/// Identity типового параметра: владелец-шаблон + позиция (depth, index) — C++-модель
/// TemplateTypeParmDecl. Уникальность даёт ПРИНАДЛЕЖНОСТЬ параметра своему шаблону (`owner`), а не
/// только имя: `A<T>` и `B<T>` имеют разные `owner`, поэтому их `T` — разные TypeId. Имя — только
/// для диагностик; для не-scoped параметров (owner=INVALID, generic-функции) продолжает жить в
/// TypeKeyChild::name, поэтому интернирование по имени сохраняется.
struct TemplateParamTag {
    TypeId owner{INVALID_TYPE_ID};
    uint32_t depth{0};
    uint32_t index{0};
    /// ГРАНИЦА `T:Bound` (bound): TypeId типа-набора, задающего допустимое множество типов параметра;
    /// INVALID = без границы. Входит в identity: `<T:Integer>` и `<T>` — разные TypeId параметра.
    TypeId bound{INVALID_TYPE_ID};

    friend bool operator==(const TemplateParamTag&, const TemplateParamTag&) = default;
};

/// Языковой ключ типа замыкания: уникальная идентичность лямбды (`DeclId`). Различает closure-типы
/// с одинаковой сигнатурой (номинальность, как closure class в C++).
struct ClosureTag {
    uint64_t nominal{0};

    friend bool operator==(const ClosureTag&, const ClosureTag&) = default;
};

/// Идентичность УЗЛА-ЗНАЧЕНИЯ аргумента шаблона (`TemplateValueTypeData`): не-типовой факт identity —
/// канонический текст значения. type-детей у узла нет, поэтому литерал живёт в теге (как
/// `TensorShapeTag::shape`), а не в `TypeKeyChild::name`.
struct TemplateValueTag {
    std::string literal;

    friend bool operator==(const TemplateValueTag&, const TemplateValueTag&) = default;
};

/// Typed identity discriminator DERIVED from TypeData (never a caller responsibility).
/// `std::monostate` - identity is fully expressed by kind/children.
using StructuralTag = std::variant<std::monostate, SlotLayoutTag, NativeTemplateTag, TensorShapeTag, TemplateParamTag, TypeSetShapeTag, RequirementShapeTag,
                                   ClosureTag, TemplateValueTag>;

} // namespace trust
