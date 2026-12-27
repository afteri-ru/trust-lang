#pragma once

// Реестр ПЕРЕГРУЖАЕМЫХ ОПЕРАТОРОВ TrustLang - ЕДИНЫЙ источник сопоставления:
//   системное имя (dunder) <-> символ оператора.
// Один источник для валидации (semantic) и кодогенерации (transpiler); C++-написание
// (`operator<symbol>`) — целевой кодек контракта бэкенда (`TargetContract::cppOperatorName`, [target.facts-owner]).
// Объявление оператора - обычная функция с системным именем:
//   `_eq_(o:T):Bool := { ... };` (member - в теле класса/struct, free - на верхнем уровне).
// Символ (`==`, `[]`, `()`, ...) остаётся ТОЛЬКО синтаксическим сахаром в выражениях и в
// диагностике; идентичность перегрузки - системное имя. Операторы, отсутствующие в
// kImplementedOperators, объявлять НЕЛЬЗЯ (silent fallback запрещён, AGENTS п.5).
// Строки-глифы задаются в ОДНОМ месте - `utils/operator_spelling.hpp` (`trust::spell`).

#include "utils/operator_spelling.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace trust::op {

// Арность оператора (число операндов; неявный *this у member-форм не считается).
enum class Arity : uint8_t {
    kUnary,      // один операнд
    kBinary,     // два операнда (сравнения)
    kCall,       // operator() - произвольное число аргументов
    kIndex,      // operator[] - вариадический: 1..N индексов (multidim-subscript)
    kIndexWrite, // operator[] write (`_setitem_`): N индексов + ЗНАЧЕНИЕ (запись по подписке)
    kIncDec,     // ++/--: prefix (0 member / 1 free) и postfix (1 member / 2 free)
    kDot,        // operator. (`.`): имя члена строковым литералом (1 параметр member)
};

struct OperatorInfo {
    std::string_view symbol;       // символ-сахар в выражениях == C++-написание ("==", "[]", "()")
    std::string_view functionName; // системное имя-идентичность ("_eq_", "_getitem_", ...)
    Arity arity;                   // число операндов
    bool allowMember;              // допустима форма-метод в теле класса/struct
    bool allowFree;                // допустима свободная форма на верхнем уровне модуля
};

// O(symbol, function_name, arity, allow_member, allow_free)
// Строка-глиф хранится ОДИН раз (symbol) и берётся из `trust::spell`; C++-написание
// (`operator<symbol>`) и число параметров ВЫВОДЯТСЯ из неё.
// `()`/`[]` - только member. `++`/`--` - member (member-форма) и свободные (свободная форма
// требует получатель-изменяемую ссылку `T&`, C++ free `operator++(T&)`/`operator++(T&, int)`).
// `*` - member и free.
#define TRUST_OPERATOR_IMPLEMENTED(O)                                                   \
    O(spell::kEq, "_eq_", Arity::kBinary, true, true)                  /* ==  */        \
    O(spell::kNe, "_ne_", Arity::kBinary, true, true)                  /* !=  */        \
    O(spell::kLt, "_lt_", Arity::kBinary, true, true)                  /* <   */        \
    O(spell::kGt, "_gt_", Arity::kBinary, true, true)                  /* >   */        \
    O(spell::kLe, "_le_", Arity::kBinary, true, true)                  /* <=  */        \
    O(spell::kGe, "_ge_", Arity::kBinary, true, true)                  /* >=  */        \
    O(spell::kEqExact, "_eqexact_", Arity::kBinary, true, true)        /* === */        \
    O(spell::kNeExact, "_neexact_", Arity::kBinary, true, true)        /* !== */        \
    O(spell::kCall, "_call_", Arity::kCall, true, false)               /* ()  */        \
    O(spell::kIndex, "_getitem_", Arity::kIndex, true, false)          /* [] */         \
    O(spell::kMember, "_dot_", Arity::kDot, true, false)               /* .  */         \
    O(spell::kAppend, "_appenditem_", Arity::kBinary, true, false)     /* []= append */ \
    O(spell::kSetItem, "_setitem_", Arity::kIndexWrite, true, false)   /* []=write */   \
    O(spell::kMul, "_deref_", Arity::kUnary, true, true)               /* *x  */        \
    O(spell::kInc, "_inc_", Arity::kIncDec, true, true)                /* ++  */        \
    O(spell::kDec, "_dec_", Arity::kIncDec, true, true)                /* --  */        \
    O(spell::kAdd, "_add_", Arity::kBinary, true, true)                /* +   */        \
    O(spell::kSub, "_sub_", Arity::kBinary, true, true)                /* -   */        \
    O(spell::kMul, "_mul_", Arity::kBinary, true, true)                /* *   */        \
    O(spell::kDiv, "_div_", Arity::kBinary, true, true)                /* /   */        \
    O(spell::kIntDiv, "_floordiv_", Arity::kBinary, true, true)        /* //  */        \
    O(spell::kMod, "_mod_", Arity::kBinary, true, true)                /* %   */        \
    O(spell::kBitAnd, "_and_", Arity::kBinary, true, true)             /* .&. */        \
    O(spell::kBitOr, "_or_", Arity::kBinary, true, true)               /* .|. */        \
    O(spell::kBitXor, "_xor_", Arity::kBinary, true, true)             /* .^. */        \
    O(spell::kShl, "_shl_", Arity::kBinary, true, true)                /* .<. */        \
    O(spell::kShr, "_shr_", Arity::kBinary, true, true)                /* .>>. */       \
    O(spell::kShrAlt, "_lshr_", Arity::kBinary, true, true)            /* .>. */        \
    O(spell::kSub, "_neg_", Arity::kUnary, true, true)                 /* -x  */        \
    O(spell::kAdd, "_pos_", Arity::kUnary, true, true)                 /* +x  */        \
    O(spell::kBitNot, "_invert_", Arity::kUnary, true, true)           /* .~.x */       \
    O(spell::kAddAssign, "_iadd_", Arity::kBinary, true, true)         /* +=  */        \
    O(spell::kSubAssign, "_isub_", Arity::kBinary, true, true)         /* -=  */        \
    O(spell::kMulAssign, "_imul_", Arity::kBinary, true, true)         /* *=  */        \
    O(spell::kDivAssign, "_idiv_", Arity::kBinary, true, true)         /* /=  */        \
    O(spell::kIntDivAssign, "_ifloordiv_", Arity::kBinary, true, true) /* //= */        \
    O(spell::kModAssign, "_imod_", Arity::kBinary, true, true)         /* %=  */

inline constexpr OperatorInfo kImplementedOperators[] = {
#define TRUST_OPERATOR_ENTRY(symbol, function_name, arity, allow_member, allow_free) OperatorInfo{symbol, function_name, arity, allow_member, allow_free},
    TRUST_OPERATOR_IMPLEMENTED(TRUST_OPERATOR_ENTRY)
#undef TRUST_OPERATOR_ENTRY
};

inline constexpr size_t kImplementedOperatorCount = sizeof(kImplementedOperators) / sizeof(kImplementedOperators[0]);

// --- Единый примитив доступа к таблице по двум ключам (symbol/functionName) + проекции полей. ---
// Поиск, сборка C++-имени и классификация IncDec определены РОВНО один раз и переиспользуются.
namespace detail {

[[nodiscard]] inline const OperatorInfo* findBySymbol(std::string_view symbol) noexcept {
    for (const OperatorInfo& op : kImplementedOperators) {
        if (op.symbol == symbol) {
            return &op;
        }
    }
    return nullptr;
}

[[nodiscard]] inline const OperatorInfo* findByFunction(std::string_view functionName) noexcept {
    for (const OperatorInfo& op : kImplementedOperators) {
        if (op.functionName == functionName) {
            return &op;
        }
    }
    return nullptr;
}

[[nodiscard]] inline const OperatorInfo* findBySymbolAndArity(std::string_view symbol, Arity arity) noexcept {
    for (const OperatorInfo& op : kImplementedOperators) {
        if (op.symbol == symbol && op.arity == arity) {
            return &op;
        }
    }
    return nullptr;
}

[[nodiscard]] inline bool isIncDecOf(const OperatorInfo* op) noexcept {
    return op != nullptr && op->arity == Arity::kIncDec;
}

} // namespace detail

/// Системная функция оператора (`_eq_`, `_getitem_`, ...). nullptr - имя не системное.
[[nodiscard]] inline const OperatorInfo* findByFunctionName(std::string_view functionName) noexcept {
    return detail::findByFunction(functionName);
}

/// Имя вида `_..._` (ведущие и хвостовые двойные подчёркивания) - системное пространство имён.
/// Единственный владелец предиката - `utils::isCompilerReservedName` ([fact.owner]).
[[nodiscard]] inline bool isSystemName(std::string_view name) noexcept {
    return utils::isCompilerReservedName(name);
}

/// Системное имя зарегистрировано как оператор.
[[nodiscard]] inline bool isOperatorFunctionName(std::string_view name) noexcept {
    return detail::findByFunction(name) != nullptr;
}

[[nodiscard]] inline bool isImplementedOperator(std::string_view symbol) noexcept {
    return detail::findBySymbol(symbol) != nullptr;
}

/// Символ по системному имени (`_eq_` → "=="). Пусто - имя не оператор.
[[nodiscard]] inline std::string_view symbolOfFunction(std::string_view functionName) noexcept {
    const OperatorInfo* op = detail::findByFunction(functionName);
    return op != nullptr ? op->symbol : std::string_view{};
}

/// Системное имя по символу (`==` → "_eq_"). Пусто - символ не реализован.
[[nodiscard]] inline std::string_view functionNameOfSymbol(std::string_view symbol) noexcept {
    const OperatorInfo* op = detail::findBySymbol(symbol);
    return op != nullptr ? op->functionName : std::string_view{};
}

/// Системное имя по символу И АРНОСТИ: различает совпадающие по глифу операторы разной арности
/// (`*` бинарный `_mul_` / унарный `_deref_`; `-` бинарный `_sub_` / унарный `_neg_`).
[[nodiscard]] inline std::string_view functionNameOfSymbolOfArity(std::string_view symbol, Arity arity) noexcept {
    const OperatorInfo* op = detail::findBySymbolAndArity(symbol, arity);
    return op != nullptr ? op->functionName : std::string_view{};
}

/// Запись оператора по символу И АРНОСТИ (nullptr — комбинации нет).
[[nodiscard]] inline const OperatorInfo* findOperatorOfArity(std::string_view symbol, Arity arity) noexcept {
    return detail::findBySymbolAndArity(symbol, arity);
}

/// `++`/`--`: prefix и postfix различаются наличием dummy-параметра.
[[nodiscard]] inline bool isIncDecOperator(std::string_view symbol) noexcept {
    return detail::isIncDecOf(detail::findBySymbol(symbol));
}

[[nodiscard]] inline bool isIncDecFunction(std::string_view functionName) noexcept {
    return detail::isIncDecOf(detail::findByFunction(functionName));
}

/// Dunder-имя индексного оператора (`_getitem_`) - без символьного литерала на call-site.
[[nodiscard]] inline std::string_view indexFunctionName() noexcept {
    return functionNameOfSymbol(spell::kIndex);
}

/// Dunder-имя оператора наращивания (`_appenditem_`) - append `[]=`.
[[nodiscard]] inline std::string_view appendFunctionName() noexcept {
    return functionNameOfSymbol(spell::kAppend);
}

/// Dunder-имя оператора ЗАПИСИ по подписке (`_setitem_`) - `lhs[k] = v`.
[[nodiscard]] inline std::string_view setItemFunctionName() noexcept {
    return functionNameOfSymbol(spell::kSetItem);
}

/// Dunder-имя оператора вызова (`_call_`).
[[nodiscard]] inline std::string_view callFunctionName() noexcept {
    return functionNameOfSymbol(spell::kCall);
}

/// Dunder-имя оператора точки (`_dot_`): перегружаемый доступ к члену (fallback к полям/методам).
[[nodiscard]] inline std::string_view dotFunctionName() noexcept {
    return functionNameOfSymbol(spell::kMember);
}

/// Имя логической конверсии — имя целевого типа `Bool` (единый механизм конверсии по
/// целевому типу: `Bool(): Bool := ...;`). ЕДИНЫЙ источник имени для семантики, валидации
/// и кодогена ([fact.owner]/[fact.canonicalizer]). Конверсия объявляется member-методом без параметров, возвращающим `Bool`.
[[nodiscard]] inline std::string_view boolConversionFunctionName() noexcept {
    return "Bool";
}

/// Dunder-имя printable-формы записи (`_data_`) — ЕДИНЫЙ источник имени ([fact.owner]): метод класса
/// (модуль reflection), отдающий данные для форматной печати (может включать ПРИВАТНЫЕ поля).
/// Объявляется пользователем как обычный метод-член (как `Bool`); кодоген зовёт его в точке печати.
[[nodiscard]] inline std::string_view printDataFunctionName() noexcept {
    return "_data_";
}

/// Ожидаемое число ПАРАМЕТРОВ объявления. Arity считает ОПЕРАНДЫ: member-форма имеет неявный
/// *this (на один параметр меньше), free-форма - все операнды. nullopt - не фиксировано
/// (вариадические формы `()`/`[]` — проверку минимальной арности делает валидация).
[[nodiscard]] inline std::optional<size_t> operatorParamCount(Arity arity, bool isMember) noexcept {
    switch (arity) {
    case Arity::kUnary:
        return isMember ? 0u : 1u;
    case Arity::kBinary:
        return isMember ? 1u : 2u;
    case Arity::kIndex:
        return std::nullopt; // operator[] - вариадический (1..N); минимум проверяет валидация объявления
    case Arity::kIndexWrite:
        return std::nullopt; // operator[] write (`_setitem_`) - N индексов + значение; минимум - ниже
    case Arity::kCall:
        return std::nullopt; // operator() - произвольное число аргументов
    case Arity::kIncDec:
        return std::nullopt; // prefix/postfix - разное число параметров (обрабатывается отдельно)
    case Arity::kDot:
        return 1u; // `_dot_` member-only (allowFree=false): единственный параметр — имя члена
    }
    return std::nullopt;
}

/// Минимальное число ПАРАМЕТРОВ объявления для вариадической формы (member `[]`/`()`).
/// nullopt - форма не вариадическая (ограничение задаёт `operatorParamCount`).
[[nodiscard]] inline std::optional<size_t> operatorMinParamCount(Arity arity, bool isMember) noexcept {
    if (arity == Arity::kIndex) {
        return 1u; // `[]` принимает хотя бы один индекс (C++23 multidim - тоже >=1)
    }
    if (arity == Arity::kIndexWrite) {
        // `_setitem_`: N индексов (>=1) + значение; member - без неявного *this, free - с получателем.
        return isMember ? 2u : 3u;
    }
    return std::nullopt;
}

} // namespace trust::op
