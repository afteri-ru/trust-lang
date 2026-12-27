// Целевой кодек C++-имени оператора ([target.facts-owner]/[fact.canonicalizer]): единственный владелец C++-написания перегружаемого
// оператора. Генерации суффиксов/манглинга имён здесь нет: C++-имена различает C++-ABI.
#include "target/target.hpp"
#include "utils/error.hpp"
#include "utils/operator_spelling.hpp"

#include <string>
#include <string_view>

namespace trust {

namespace {

// ЕДИНСТВЕННАЯ таблица C++-кодека оператора: только ОТКЛОНЕНИЯ от умолчания.
// Умолчание (строки НЕ перечисляются): C++-имя — `operator<symbol>`, инфиксный C++-глиф = symbol,
// делегатор `operator…` генерируется. `target` не хранит полный набор операторов (владелец — `types`).
// O(symbol, dunder, operatorFormGlyph, infixToken)
//   dunder           — языковая идентичность оператора БЕЗ `operator<>`-формы (пусто у операторов с
//                      формой); именованная реализация — `cppOperatorImplName(dunder)`.
//   operatorFormGlyph == "" ⇒ `operator<>`-формы НЕТ (делегатор не генерируется; вызов — по dunder).
//   infixToken        == "" ⇒ инфиксной эмиссии нет. У `===`/`!==` формы нет, но скаляры сравниваются
//                      встроенным C++ → infixToken `==`/`!=` (две РАЗНЫЕ проекции, потому два столбца).
// У `.>.` (`_lshr_`) `operator<>`-формы НЕТ: C++ не различает арифметический/логический `>>` —
// это ОДИН `operator>>`. Чтобы `.>.` и `.>>.` могли сосуществовать на одном типе (в C++ два
// одинаковых `operator>>` — redefinition), `.>.` реализуется именованной реализацией `trust::_lshr_`
// (как `//`/`===`); инфиксный глиф `>>` сохранён (встроенная эмиссия сдвига машинных целых).
#define TRUST_CPP_OPERATOR_TABLE(O)                \
    O(spell::kBitAnd, "", "&", "&")                \
    O(spell::kBitOr, "", "|", "|")                 \
    O(spell::kBitXor, "", "^", "^")                \
    O(spell::kBitNot, "", "~", "~")                \
    O(spell::kShl, "", "<<", "<<")                 \
    O(spell::kShr, "", ">>", ">>")                 \
    O(spell::kShrAlt, "_lshr_", "", ">>")          \
    O(spell::kIntDiv, "_floordiv_", "", "")        \
    O(spell::kIntDivAssign, "_ifloordiv_", "", "") \
    O(spell::kEqExact, "_eqexact_", "", "==")      \
    O(spell::kNeExact, "_neexact_", "", "!=")      \
    O(spell::kAppend, "_appenditem_", "", "")      \
    O(spell::kSetItem, "_setitem_", "", "")        \
    O(spell::kMember, "_dot_", "", "")

struct CppOpRow {
    std::string_view symbol;
    std::string_view dunder;
    std::string_view operatorFormGlyph;
    std::string_view infixToken;
};

constexpr CppOpRow kCppOpRows[] = {
#define TRUST_CPP_OPERATOR_ROW(symbol, dunder, operator_glyph, infix) CppOpRow{symbol, dunder, operator_glyph, infix},
    TRUST_CPP_OPERATOR_TABLE(TRUST_CPP_OPERATOR_ROW)
#undef TRUST_CPP_OPERATOR_ROW
};

const CppOpRow* cppOpRowOf(std::string_view symbol) noexcept {
    for (const CppOpRow& row : kCppOpRows) {
        if (row.symbol == symbol) {
            return &row;
        }
    }
    return nullptr;
}

// C++-глиф `operator<>`-формы (пусто — оператора в C++ НЕТ). Умолчание — сам trust-глиф.
std::string_view operatorFormGlyphOf(std::string_view symbol) noexcept {
    const CppOpRow* row = cppOpRowOf(symbol);
    return row != nullptr ? row->operatorFormGlyph : symbol;
}

// Инфиксный C++-глиф для встроенной эмиссии (может отсутствовать). Умолчание — сам trust-глиф.
std::string_view infixTokenOf(std::string_view symbol) noexcept {
    const CppOpRow* row = cppOpRowOf(symbol);
    return row != nullptr ? row->infixToken : symbol;
}

} // namespace

bool TargetContract::cppOperatorHasCppForm(std::string_view symbol) noexcept {
    // В C++ нет `operator//`, `operator//=`, `operator===`, `operator!==`: такие операторы
    // реализуются именованной функцией, делегатор `operator…` не генерируется.
    return !operatorFormGlyphOf(symbol).empty();
}

std::string_view TargetContract::cppOperatorGlyph(std::string_view symbol) noexcept {
    return infixTokenOf(symbol);
}

std::string_view TargetContract::cppOverflowBuiltin(ArithOverflowOp op) noexcept {
    // Таблица генерируется из ЕДИНОГО X-macro `TRUST_ARITH_OVERFLOW_BUILTINS` (target.hpp): значения
    // enum и C++-написание builtin (GCC/Clang) — один источник. Кодоген эмитит их для проверяемой
    // формы `+`/`-`/`*`, `+=`/`-=`/`*=`, `++`/`--` и защиты `INT_MIN / -1`.
    switch (op) {
#define TRUST_ARITH_OVERFLOW_CASE(name, cpp) \
    case ArithOverflowOp::name:              \
        return cpp;
        TRUST_ARITH_OVERFLOW_BUILTINS(TRUST_ARITH_OVERFLOW_CASE)
#undef TRUST_ARITH_OVERFLOW_CASE
    }
    return {};
}

std::string TargetContract::cppOperatorName(std::string_view symbol) {
    const std::string_view glyph = operatorFormGlyphOf(symbol);
    if (!glyph.empty()) {
        return "operator" + std::string(glyph);
    }
    // `operator<>`-формы нет: точка вызова — именованная реализация (владелец имени — `dunder`).
    const CppOpRow* row = cppOpRowOf(symbol);
    EXPECT(row != nullptr && !row->dunder.empty() && "cppOperatorName: an operator without a C++ operator form needs a dunder");
    return cppOperatorImplName(row->dunder);
}

std::string TargetContract::cppOperatorImplName(std::string_view functionName) {
    // Реализация оператора носит СВОЁ системное имя (dunder `_add_`) — идентичность
    // «namespace + имя», без искусственного префикса `trust_`. Свободные реализации эмитятся
    // в `namespace trust` (обёртка кодогена), поэтому ведущее `_` не является зарезервированным
    // в глобальной области; двойное `__` в dunder отсутствует (реестр — `types`).
    EXPECT(functionName.size() > 2 && functionName.front() == '_' && functionName.back() == '_' &&
           "cppOperatorImplName: operator implementation name must be a dunder");
    return std::string(functionName);
}

} // namespace trust
