#pragma once
// Типовое отношение ПОДТИПА (`sub <: root`): подмножество значений одного типа в другом.
// ЕДИНСТВЕННЫЙ владелец отношения (R1): используется проверкой наборов типов (`semantic`) и
// проверкой ограничения типового параметра (`T:Bound`, `types`). Правила:
//   * равенство (после канонизации) — всегда подтип;
//   * Record-классы: root ∈ baseClasses*(sub) (транзитивное наследование);
//   * одна Group: подтип только при равенстве, КРОМЕ числовых групп, где порядок задаёт ШИРИНА
//     (Data = биты): `:Int8 <: :Int32`; абстрактный корень группы (Data=0) — широчайший.

#include "types/access_policy.hpp"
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
    const Group sg = typeGroupOf(sk);
    const Group rg = typeGroupOf(rk);
    if (sg != rg) {
        // РАЗНЫЕ группы: корень — абстрактная КАТЕГОРИЙНАЯ умбрелла (`:Arithmetics`)? Тогда подтип =
        // принадлежность КАТЕГОРИИ корня — сравнение НАБОРОВ категорий (`categoryMaskOf`). Умбрелла —
        // свойство группы, вычисляемое ЕДИНОЙ классификацией `group.hpp` (`isCategoryUmbrellaGroup`).
        return isCategoryUmbrellaGroup(rg) && (categoryMaskOf(sg) & categoryMaskOf(rg)) != 0;
    }
    // ОДНА группа: подтип = сравнение ЗАКОДИРОВАННЫХ свойств типа (`Data`). Какие группы трактуют
    // `Data` как меру/код семейства — свойство кодирования типов (владелец — `group.hpp`), здесь
    // переиспользуются готовые предикаты; имена групп в отношение НЕ вписаны.
    const uint8_t sd = typeDataOf(sk);
    const uint8_t rd = typeDataOf(rk);
    if (isArithmeticGroup(sg)) {
        return rd == 0 || (sd != 0 && sd <= rd); // мера: абстрактный корень (0) широчайший, иначе ширина
    }
    if (isCharStringFamilyGroup(sg)) {
        return rd == 0; // код семейства (не мера): широчайший только абстрактный корень
    }
    return false; // внутригруппового отношения нет — подтип только при равенстве (обработано выше)
}

// Ковариантность ССЫЛОК — ЕДИНЫЙ владелец правила (R1/R2): `shared<D>`→`shared<B>`, `ptr<D>`→`ptr<B>`
// при `D <: B` (семантика `std::shared_ptr<D>`→`std::shared_ptr<B>`: control block сохраняется,
// динамический тип объекта НЕ срезается; это upcast указателя, а не by-value копия).
// Используется И рангом перегрузки (позиция аргумента), И проверкой присваивания/инициализации/
// возврата (`checkAssignmentNarrowing`) — второго определения правила нет.
[[nodiscard]] inline bool isCovariantRefConversion(const TypeReadModel& reg, TypeId from, TypeId to) {
    const TypeId fc = reg.store().desugaredTypeId(from);
    const TypeId tc = reg.store().desugaredTypeId(to);
    const RefType fk = typeRefOf(fc);
    const RefType tk = typeRefOf(tc);
    if (fk != tk || (fk != RefType::kShared && fk != RefType::kPtr)) {
        return false;
    }
    // Эффективный замок должен СОВПАДАТЬ у источника и цели: тогда ковариантный upcast сохраняет
    // общий control block (один замок на объект, `trust::AccessShared`). Разные механизмы доступа
    // (разные политики/impl) или политика только у одного конца — запрещено (fail-closed: нет
    // тихого слайсинга, нет гонки на двух замках). У обычных `shared`/`ptr` замка нет (оба INVALID),
    // поэтому ковариантность определяется подтипом pointee.
    if (effectiveLockOf(reg.store(), fc) != effectiveLockOf(reg.store(), tc)) {
        return false;
    }
    const TypeId fp = reg.store().getPointeeType(fc);
    const TypeId tp = reg.store().getPointeeType(tc);
    if (fp == INVALID_TYPE_ID || tp == INVALID_TYPE_ID) {
        return false;
    }
    // Только СТРОГИЙ подтип (pointee должны различаться): identity (`shared<A>`→`shared<A>`) — не
    // ковариантность, иначе терялась бы каноническая identity-форма (`return a;`, `{a}`).
    if (reg.store().desugaredTypeId(fp) == reg.store().desugaredTypeId(tp)) {
        return false;
    }
    return isSubtypeOf(reg, fp, tp);
}

} // namespace trust
