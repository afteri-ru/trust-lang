// trust-solver: реализация SortMapper (см. include/solver/vc/sort_mapper.hpp).

#include "solver/vc/sort_mapper.hpp"

#include "session/run_services.hpp"
#include "target/target.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"
#include "types/group.hpp"

namespace trust {
namespace solver {

std::optional<SmtSort> SortMapper::sortOf(TypeId id) const {
    if (id == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeReadModel& reg = m_services.readTypes();
    const TypeId canon = reg.store().desugaredTypeId(id);
    const TypeKind kind = getTypeKind(canon);
    const Group g = typeGroupOf(kind);
    // Представление типа, у которого нет модельного сорта: неинтерпретированный сорт по имени.
    // Единая точка: символ без C++-ширины и прочие пользовательские типы используют её же.
    const auto uninterpreted = [&]() -> std::optional<SmtSort> {
        const std::string_view typeName = reg.store().nameOf(canon);
        if (typeName.empty()) {
            return std::nullopt;
        }
        SmtSort u;
        u.kind = SmtSortKind::kUninterpreted;
        u.name = std::string(typeName);
        return u;
    };
    SmtSort s;
    switch (g) {
    case Group::kLogical:
        s.kind = SmtSortKind::kBool;
        return s;
    case Group::kIntegers:
    case Group::kUnsigned:
        s.kind = SmtSortKind::kBitVec;
        s.bv_width = static_cast<uint32_t>((kind & kTypeKindDataMask) >> kTypeKindDataShift);
        return s;
    case Group::kChars: {
        // Символьная группа: Data — код семейства, а не ширина. Ширину даёт ЦЕЛЕВОЙ C++-факт
        // типа (`TargetContract::charWidthOf`); `wchar_t` — по целевому triple.
        const std::string_view cppName = m_services.target().typeCppFacts().cppNameOf(reg.store().cppFactsKeyOf(canon));
        if (const std::optional<std::uint32_t> width = m_services.target().charWidthOf(cppName)) {
            s.kind = SmtSortKind::kBitVec;
            s.bv_width = *width;
            return s;
        }
        // C++-тип ещё не реализован (например, `TChar` до provider-модуля): ширины нет —
        // представляем символ неинтерпретированным сортом по имени типа (не выдумываем ширину).
        return uninterpreted();
    }
    case Group::kNumbers:
        s.kind = SmtSortKind::kReal;
        return s;
    default: {
        // Параметризованный структурный массив Array<Elem> → (Array (BitVec 64) elem).
        if (reg.store().isArrayType(canon)) {
            const TypeId elemType = reg.store().arrayElementType(canon);
            if (elemType != INVALID_TYPE_ID) {
                const auto elemSort = sortOf(elemType);
                if (!elemSort) {
                    return std::nullopt;
                }
                SmtSort idx;
                idx.kind = SmtSortKind::kBitVec;
                idx.bv_width = 64;
                s.kind = SmtSortKind::kArray;
                s.domain = std::make_shared<SmtSort>(std::move(idx));
                s.range = std::make_shared<SmtSort>(*elemSort);
                return s;
            }
        }
        return uninterpreted();
    }
    }
}

std::optional<bool> SortMapper::integerSignOf(TypeId id) const {
    if (id == INVALID_TYPE_ID) {
        return std::nullopt; // тип неизвестен — ответа нет (не выдуманный «не знаковый»)
    }
    const TypeReadModel& reg = m_services.readTypes();
    switch (reg.groupOf(id)) {
    case Group::kIntegers:
        return true;
    case Group::kUnsigned:
        return false;
    default:
        return std::nullopt;
    }
}

} // namespace solver
} // namespace trust
