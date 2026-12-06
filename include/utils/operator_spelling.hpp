#pragma once

// ЕДИНЫЙ источник строк-глифов операторов TrustLang. Таблицы `ast/binary_op.hpp`
// (enum-opcode <-> глиф) и `types/call/operator_registry.hpp` (глиф <-> dunder/C++-конструкция) —
// проекции над этими константами. Заголовок листовой (только <string_view>), доступен обоим слоям.

#include <string_view>

namespace trust::spell {

// Арифметика.
inline constexpr std::string_view kAdd = "+";
inline constexpr std::string_view kSub = "-";
inline constexpr std::string_view kMul = "*";
inline constexpr std::string_view kDiv = "/";
inline constexpr std::string_view kIntDiv = "//";
inline constexpr std::string_view kMod = "%";

// Составное присваивание.
inline constexpr std::string_view kAddAssign = "+=";
inline constexpr std::string_view kSubAssign = "-=";
inline constexpr std::string_view kMulAssign = "*=";
inline constexpr std::string_view kDivAssign = "/=";
inline constexpr std::string_view kIntDivAssign = "//=";
inline constexpr std::string_view kModAssign = "%=";

// Присваивание/определение/прочее.
inline constexpr std::string_view kAssign = "=";
inline constexpr std::string_view kSwap = ":=:";
inline constexpr std::string_view kTypeInherits = "~";
inline constexpr std::string_view kTypeFields = "~~";
inline constexpr std::string_view kTypeFieldsStrict = "~~~";
inline constexpr std::string_view kTypeIface = "<~";
inline constexpr std::string_view kTypeIfaceStrict = "<~~";
inline constexpr std::string_view kLogicalAnd = "&&";
inline constexpr std::string_view kLogicalOr = "||";
inline constexpr std::string_view kLogicalNot = "!";
inline constexpr std::string_view kDeclare = ":=";
inline constexpr std::string_view kTypeCreate = "::=";
inline constexpr std::string_view kTypeAlias = "::-";
inline constexpr std::string_view kAppend = "[]=";
// `[]:=` — внутренний ключ оператора ЗАПИСИ по подписке (`_setitem_`). Синтаксис в выражениях —
// `lhs[k] = v` (подписка в позиции LHS присваивания); отдельного глифа-токена НЕТ, строка служит
// только ключом реестра (символ+арность → dunder).
inline constexpr std::string_view kSetItem = "[]:=";

inline constexpr std::string_view kMember = ".";
// Safe-dot `?.` — безопасный доступ к полю `Optional<record>` (результат — Optional<поле>).
inline constexpr std::string_view kSafeMember = "?.";
inline constexpr std::string_view kIndexOpen = "[";

// Сравнения.
inline constexpr std::string_view kEq = "==";
inline constexpr std::string_view kEqExact = "===";
inline constexpr std::string_view kNe = "!=";
inline constexpr std::string_view kNeExact = "!==";
inline constexpr std::string_view kLt = "<";
inline constexpr std::string_view kGt = ">";
inline constexpr std::string_view kLe = "<=";
inline constexpr std::string_view kGe = ">=";

// Бинарные (точечная нотация).
inline constexpr std::string_view kBitAnd = ".&.";
inline constexpr std::string_view kBitOr = ".|.";
inline constexpr std::string_view kBitXor = ".^.";
inline constexpr std::string_view kBitNot = ".~.";
inline constexpr std::string_view kShl = ".<.";
// `.>>.` — сдвиг по знаку типа (signed -> арифметический, unsigned -> логический).
inline constexpr std::string_view kShr = ".>>.";
// `.>.` — всегда логический (беззнаковый) сдвиг; не дубль `.>>.`.
inline constexpr std::string_view kShrAlt = ".>.";

// Каст по НОМИНАЛЬНОМУ отношению (`~>` — value или исход; `~>?` — Optional<T>).
// В семействе `~`: `~` проверяет, `~>` приводит. Предмет каста — только номинал (не поля `~~` и не
// интерфейс `<~`); строгая форма того же номинала — `~~>` (точный тип).
inline constexpr std::string_view kCast = "~>";
inline constexpr std::string_view kCastSafe = "~>?";
// Точный каст (строгая форма каст-семьи): результат — тип-цель, только если динамический тип
// источника РОВНО цель (`typeid`-identity, не подтип). `~~>` — провал → исход; `~~>?` — Optional.
inline constexpr std::string_view kCastExact = "~~>";
inline constexpr std::string_view kCastExactSafe = "~~>?";

// Coalescing `a ?? b`: значение левого `Optional<T>` либо правый операнд (значение-по-умолчанию).
// Не путать с постфиксным `?` (маркер optional-ОБЪЯВЛЕНИЯ `x? := ...`): `??` — двухсимвольный токен.
inline constexpr std::string_view kCoalesce = "??";

// Операторные символы перегружаемых операторов.
inline constexpr std::string_view kCall = "()";
inline constexpr std::string_view kIndex = "[]";
inline constexpr std::string_view kInc = "++";
inline constexpr std::string_view kDec = "--";

} // namespace trust::spell
