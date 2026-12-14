#pragma once

// ЕДИНЫЙ источник классификации проверок безопасности операций: один предикат «какая проверка
// нужна узлу» для кодогена и верификатора. Политика (флаги вроде `-foverflow-check`) остаётся у
// потребителя; классификация опирается на ФАКТЫ семантики (`Binary::m_overflowCheck`,
// `RefTakeExpr::m_lowering`), а не на повторный вывод по типам/скоупам.
// Область ответственности — только проверки, которые реально выполняет рантайм-код:
//   * переполнение знаковой машинной арифметики (`+ - *`, `+= -= *=`);
//   * деление/остаток целых на ноль (и `INT_MIN / -1`);
//   * разыменование `ptr`/`unique` (проверка nullptr).
// Проверки, которых у кодогена пока нет (границы индексов, сужение), классификатор НЕ выдумывает:
// они появятся вместе с обязательствами (см. backlog `solver-verification-completion.md`).

#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"

#include <cstdint>

namespace trust {

/// Вид проверки безопасности, требуемой узлом.
enum class RuntimeCheckKind : std::uint8_t {
    kNone = 0,
    kIntOverflow, ///< знаковое `+ - *` / `+= -= *=`: результат вне диапазона типа приёмника
    kDivZero,     ///< целочисленное `//`/`//=`/`%`/`%=`: нулевой делитель (и `INT_MIN / -1`)
    kDerefNull,   ///< `*ptr` / `*unique`: указатель равен null
};

/// Классификация проверки для узла. Значение `kNone` — узел не порождает рантайм-проверку.
[[nodiscard]] inline RuntimeCheckKind runtimeCheckOf(const AstNodeBase& node) noexcept {
    if (node.is<RefTakeExpr>()) {
        const auto& take = static_cast<const RefTakeExpr&>(node);
        switch (take.m_lowering) {
        case RefTakeExpr::TakeLowering::Direct:
        case RefTakeExpr::TakeLowering::UniqueDirect:
            return RuntimeCheckKind::kDerefNull; // `trust::checked_deref(...)`
        case RefTakeExpr::TakeLowering::StaticUnique:
        case RefTakeExpr::TakeLowering::UserOperator:
        case RefTakeExpr::TakeLowering::SharedLocked:
        case RefTakeExpr::TakeLowering::WeakUpgrade:
        case RefTakeExpr::TakeLowering::ReferenceDirect:
        case RefTakeExpr::TakeLowering::OptionalUnwrap:
            // shared/weak: `*(ref.lock())` — сам `lock()/lock_const()` проверяет null/истечение,
            // отдельная проверка кодогеном не добавляется. weak-upgrade (`from_shared_ptr(lock_shared())`)
            // возвращает пустую shared-ссылку на истёкшей weak (проверка — при разыменовании результата).
            // dependent ref (`T&`) — не null. Optional-unwrap (`(op).value()`) — встроенная проверка
            // пустоты (бросает исключение), отдельной проверки кодоген не добавляет.
            return RuntimeCheckKind::kNone;
        }
        return RuntimeCheckKind::kNone;
    }
    if (!node.is<Binary>()) {
        return RuntimeCheckKind::kNone;
    }
    const auto& binary = static_cast<const Binary&>(node);
    const ParserToken::Kind kind = binary.kind();
    if (kind != ParserToken::Kind::MathOp && kind != ParserToken::Kind::AssignOp) {
        return RuntimeCheckKind::kNone; // сравнения/логика/индексация/поля проверок не несут
    }
    if (isOverflowCheckableOp(binary.m_op) && binary.m_overflowCheck.value_or(false)) {
        return RuntimeCheckKind::kIntOverflow;
    }
    switch (binary.m_op) {
    case BinaryOp::IntDiv:
    case BinaryOp::IntDivAssign:
    case BinaryOp::Mod:
    case BinaryOp::ModAssign:
        return RuntimeCheckKind::kDivZero;
    default:
        return RuntimeCheckKind::kNone;
    }
}

/// Форма рантайм-ЗАЩИТЫ арифметического узла — ЕДИНЫЙ владелец решения «нужна ли защита и какая».
/// Кодоген ветвится по значению, не пересчитывая «signed machine int + флаг» по месту.
enum class ArithmeticGuardForm : std::uint8_t {
    kNone = 0, ///< без защиты: обычная эмиссия операции
    kOverflow, ///< знаковая машинная арифметика: `TargetContract::cppOverflowBuiltin`
};

/// Форма защиты с учётом поведенческой политики (`-foverflow-check`; владелец флага — transpiler).
/// Классификация — по ФАКТУ семантики (`Binary::m_overflowCheck`), не по повторному выводу типов.
/// `++`/`--` включены явно: их opcode вне `isOverflowCheckableOp` (`runtimeCheckOf` = kNone), но
/// семантика классифицирует ±1 (`m_overflowCheck`) — защита тем же целевым примитивом.
[[nodiscard]] inline ArithmeticGuardForm arithmeticGuardFormOf(const Binary& b, bool overflowCheckEnabled) noexcept {
    if (!overflowCheckEnabled) {
        return ArithmeticGuardForm::kNone;
    }
    if (runtimeCheckOf(b) == RuntimeCheckKind::kIntOverflow) {
        return ArithmeticGuardForm::kOverflow;
    }
    if (isIncDecOp(b.m_op) && b.m_overflowCheck.value_or(false)) {
        return ArithmeticGuardForm::kOverflow;
    }
    return ArithmeticGuardForm::kNone;
}

/// Может ли выполнение узла бросить исключение, наблюдаемое во время исполнения. ЕДИНЫЙ владелец
/// (R1): потребители (эффекты тела/чистота, верификатор) не классифицируют по виду узла/opcode сами.
/// Источники: рантайм-проверки (`runtimeCheckOf`), индексация владеющего контейнера (`.at()` →
/// out_of_range), распаковка варианта (any_cast → bad_any_cast), добавление во владеющий
/// контейнер/строку (`Append` → аллокация), `++`/`--`/унарный минус с `m_overflowCheck`.
[[nodiscard]] inline bool throwsAtRuntime(const AstNodeBase& node) noexcept {
    if (runtimeCheckOf(node) != RuntimeCheckKind::kNone) {
        return true;
    }
    switch (node.kind()) {
    case ParserToken::Kind::ArrayAccess:
        return true;
    case ParserToken::Kind::DestructureDecl:
        return true;
    default:
        break;
    }
    if (node.is<Binary>()) {
        const auto& binary = static_cast<const Binary&>(node);
        if (binary.m_overflowCheck.value_or(false)) {
            return true;
        }
        if (binary.m_op == BinaryOp::Append) {
            return true;
        }
    }
    return false;
}

} // namespace trust
