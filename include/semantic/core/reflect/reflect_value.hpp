#pragma once

// Материализация результатов встроенных рефлекторов (`_name_(...)`) обычными языковыми значениями.
// ЕДИНСТВЕННЫЙ владелец «значение рефлектора» ([fact.single-derivation]): оркестратор (`reflect_expander`) строит результат
// только этими строителями, второго пути упаковки результата нет.
//
// Значения полностью вычислены на компиляции (строковые/целочисленные литералы, массивы, словари,
// `:MetaInfo`); кодоген получает уже готовые константы.

#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"

#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace trust::reflect_internal {

/// `std::string` — строковый литерал результата.
[[nodiscard]] AstNodePtr makeStringLiteral(std::string value);

/// `std::array<std::string, N>` — литерал массива строк (элементы-ElementMember без имени).
/// Элементный тип задаётся аннотацией `]:std::string`: пустой список не должен вырождаться в
/// `Array<Any>` (иначе рефлектор без аргументов терял бы тип элемента).
[[nodiscard]] AstNodePtr makeStringArray(std::vector<std::string> values);

/// `:MetaInfo` отражаемого типа: identity типа + каноническое имя известны на компиляции;
/// кодоген эмитит `trust::MetaInfo{ TypeId, "Name" }` (`visit_TypeInfoRef`) — без рантайм-дескриптора.
[[nodiscard]] AstNodePtr makeTypeInfoRef(TypeId type, std::string name);

/// `:Dict<std::string, MetaInfo>` — карта «имя → типовая идентичность типа» (значения — `:MetaInfo`, не строки).
[[nodiscard]] AstNodePtr makeMetaInfoMap(std::vector<std::tuple<std::string, TypeId, std::string>> entries);

/// `:Array<MetaInfo>` — массив типовых идентичностей (identity + каноническое имя).
[[nodiscard]] AstNodePtr makeMetaInfoArray(std::vector<std::pair<TypeId, std::string>> types);

/// Логический литерал `1:Bool`/`0:Bool` — каноническая запись Bool в языке.
[[nodiscard]] AstNodePtr makeBoolLiteral(bool value);

/// `:Int64` — целочисленный литерал (значение перечислителя).
[[nodiscard]] AstNodePtr makeIntLiteral(std::string value);

} // namespace trust::reflect_internal
