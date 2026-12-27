#pragma once

// Публичный контракт ЗАМЫКАНИЯ НАБОРА ТИПОВ (владелец — `types`): дедуп + сведение по ПОЛИТИКЕ.
// Потребители (semantic, optimize) не пересчитывают замкнутость сами ([fact.single-derivation]): политика выбирает,
// какое сведение допустимо, а причина отказа возвращается данными ([write-point-check]).

#include "types/group.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_read.hpp"
#include "types/type_subtype.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace trust {

/// Политика замыкания набора типов — часть контракта владельца (`types`), а не потребителя.
enum class UnionReduction : std::uint8_t {
    kMaximalTypes,       ///< дедуп + ширинное сведение ВСЕХ групп (вывод типа переменной, semantic)
    kRepresentableTypes, ///< сведение ТОЛЬКО арифметики; член обязан быть by-value хранимым значением
};

/// Причина, по которой набор не замкнут либо невыразим как representation.
enum class UnionRejection : std::uint8_t {
    kNone,           ///< набор замкнут
    kEmpty,          ///< нет членов
    kOpenMember,     ///< INVALID/Auto/Any — набор открыт (→ Any)
    kMemberIsSet,    ///< член сам является набором: вложенный набор не альтернатива значения
    kNonStorable,    ///< у члена нет by-value C++-представления (native ref/rref, требование, пакет)
    kNominalSubtype, ///< члены связаны подтипом (иерархия записей): одно by-value хранилище срезало бы значение
    kNotInterned,    ///< интернер отверг набор (нарушен инвариант состава)
};

struct UnionClosure {
    std::optional<TypeId> type; ///< `nullopt` — набор невыразим/открыт; причина в `rejection`
    UnionRejection rejection = UnionRejection::kNone;
};

/// Узкий мутабельный порт канонизатора набора (capability-narrowing): чтение типов + интернирование
/// набора. Неявный конструктор от `TypeSystem&` сохраняет существующие вызовы `closedUnionOf(reg, ...)`;
/// инвариант «тот же реестр, что у модели» обеспечивает вызывающий (единственный владелец — `Pipeline`).
class UnionClosurePort {
  public:
    UnionClosurePort(TypeSystem& registry) noexcept
    : m_registry(&registry) {}

    [[nodiscard]] const TypeReadModel& readTypes() const noexcept { return m_registry->read(); }
    [[nodiscard]] TypeId internTypeSet(std::string_view name, const std::vector<TypeSetBranchData>& branches) {
        return m_registry->interner().getOrCreateTypeSetType(name, branches);
    }

  private:
    TypeSystem* m_registry;
};

/// Член by-value представления обязан быть ХРАНИМЫМ объектным C++-типом: нативные `ref`/`rref` —
/// ссылки (`std::variant<T&>` невалиден, параметр-ссылка не принимает rvalue), требование/пакет
/// значением не бывают. Обёртки `Shared/Weak/Unique` и указатели — значения.
[[nodiscard]] inline bool isValueStorable(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId c = reg.store().desugaredTypeId(id);
    const std::optional<RefType> refKind = typeRefOf(c);
    // Нативная ссылка (`T&`/`T&&`) — не хранимое by-value значение C++ (`std::variant<T&>` невалиден).
    if (refKind.has_value() && refOwnershipOf(*refKind) == RefOwnership::kNativeRef) {
        return false;
    }
    return !reg.store().isTypeDataKind(c, TypeDataKind::kRequirement) && !reg.store().isTypeDataKind(c, TypeDataKind::kPackExpansion);
}

/// Члены набора-значения (головы номинальных веток) либо сам тип — единственная точка раскрытия.
[[nodiscard]] inline std::vector<TypeId> unionMemberTypes(const TypeReadModel& reg, TypeId type) {
    if (isTypeSetType(type, reg)) {
        std::vector<TypeId> members;
        const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(type));
        if (set != nullptr) {
            for (const TypeSetBranchData& branch : set->branches) {
                if (branch.relation == BoundRelation::kNominal) {
                    members.push_back(branch.root);
                }
            }
        }
        if (!members.empty()) {
            return members;
        }
    }
    return {type};
}

/// Свести множество типов к одному общему типу либо к ЗАМКНУТОМУ набору (variant) по ПОЛИТИКЕ:
///  * дедуп; `kMaximalTypes` — ширинное сведение всех групп; `kRepresentableTypes` — только
///    арифметических (value-preserving), записи-иерархии НЕ сводятся (срезка), не-by-value члены
///    отвергаются;
///  * 1 элемент → он (общий тип); ≥2 несравнимых → интернированный набор-тип (variant);
///  * `nullopt` + `rejection` — открыт/невыразим (причина локальна у вызывающего, [write-point-check]).
[[nodiscard]] inline UnionClosure closedUnionOf(UnionClosurePort port, const std::vector<TypeId>& types, UnionReduction reduction) {
    if (types.empty()) {
        return {std::nullopt, UnionRejection::kEmpty};
    }
    const bool representable = reduction == UnionReduction::kRepresentableTypes;
    const TypeReadModel& read = port.readTypes();
    std::vector<TypeId> distinct;
    for (const TypeId t : types) {
        if (isOpenRepresentationMember(t, read)) {
            return {std::nullopt, UnionRejection::kOpenMember};
        }
        const TypeId c = read.store().desugaredTypeId(t);
        if (representable) {
            if (isTypeSetType(c, read)) {
                return {std::nullopt, UnionRejection::kMemberIsSet};
            }
            if (!isValueStorable(c, read)) {
                return {std::nullopt, UnionRejection::kNonStorable};
            }
        }
        if (std::find(distinct.begin(), distinct.end(), c) == distinct.end()) {
            distinct.push_back(c);
        }
    }
    // Оставляем несравнимые максимальные типы: убираем x, если x <: y.
    std::vector<TypeId> members;
    for (const TypeId x : distinct) {
        bool dominated = false;
        for (const TypeId y : distinct) {
            if (x == y || !isSubtypeOf(read, x, y)) {
                continue;
            }
            if (!representable || isArithmeticGroup(typeGroupOf(x))) {
                dominated = true;
                break;
            }
            // Иерархия записей: by-value хранилище срезало бы значение при копировании в базу.
            return {std::nullopt, UnionRejection::kNominalSubtype};
        }
        if (!dominated) {
            members.push_back(x);
        }
    }
    if (members.size() == 1) {
        return {members.front(), UnionRejection::kNone}; // сводится к одному — общий тип, не вариант
    }
    std::vector<TypeSetBranchData> branches;
    branches.reserve(members.size());
    for (const TypeId m : members) {
        branches.push_back(TypeSetBranchData{m, {}, BoundRelation::kNominal});
    }
    const TypeId set = port.internTypeSet("", branches);
    if (set == INVALID_TYPE_ID) {
        return {std::nullopt, UnionRejection::kNotInterned}; // EXPECT-инвариант набора нарушен — отказ
    }
    return {set, UnionRejection::kNone};
}

} // namespace trust
