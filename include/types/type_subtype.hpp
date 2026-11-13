#pragma once
// Типовое отношение ПОДТИПА (`sub <: root`): подмножество значений одного типа в другом.
// ЕДИНСТВЕННЫЙ владелец отношения (R1): используется проверкой наборов типов (`semantic`) и
// проверкой ограничения типового параметра (`T:Bound`, `types`). Правила:
//   * равенство (после канонизации) — всегда подтип;
//   * Record-классы: root ∈ baseClasses*(sub) (транзитивное наследование);
//   * одна Group: подтип только при равенстве, КРОМЕ числовых групп, где порядок задаёт ШИРИНА
//     (Data = биты): `:Int8 <: :Int32`; абстрактный корень группы (Data=0) — широчайший.

#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"

#include <vector>

namespace trust {

[[nodiscard]] inline bool isSubtypeOf(const TypeReadModel& reg, TypeId sub, TypeId root) {
    if (sub == INVALID_TYPE_ID || root == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId sc = reg.store().desugaredTypeId(sub);
    const TypeId rc = reg.store().desugaredTypeId(root);
    if (sc == rc) {
        return true;
    }
    // Record-классы: root в транзитивных базовых классах sub.
    if (reg.store().isRecordType(rc) && reg.store().isRecordType(sc)) {
        std::vector<TypeId> pending;
        for (const BaseClass& base : reg.store().basesOf(sc)) {
            pending.push_back(base.type);
        }
        while (!pending.empty()) {
            const TypeId b = reg.store().desugaredTypeId(pending.back());
            pending.pop_back();
            if (b == rc) {
                return true;
            }
            for (const BaseClass& bb : reg.store().basesOf(b)) {
                pending.push_back(bb.type);
            }
        }
        return false;
    }
    const TypeKind sk = getTypeKind(sc);
    const TypeKind rk = getTypeKind(rc);
    if (typeGroupOf(sk) != typeGroupOf(rk)) {
        return false;
    }
    // Одна арифметическая группа: порядок задаёт ШИРИНА (Data, биты) - `:Int8` уже `:Int32`.
    if (isArithmeticGroup(typeGroupOf(sk))) {
        const uint8_t sd = typeDataOf(sk);
        const uint8_t rd = typeDataOf(rk);
        if (rd == 0) {
            return true; // абстрактный корень группы (Data=0) - широчайший
        }
        if (sd == 0) {
            return false;
        }
        return sd <= rd;
    }
    // Прочие группы: подтип только при равенстве (уже проверено выше) - иначе разные типы.
    return false;
}

} // namespace trust
