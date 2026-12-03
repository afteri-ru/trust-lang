#pragma once

// Объявленные (пользовательские) операторы: единая точка разрешения member/free форм.
// Операнды передаются в ИСХОДНОМ порядке (получатель первый); member-форма не получает
// неявный `this`, free-форма получает все операнды. Для нативных шаблонов-инстансов
// (`Iterator<T>`) сигнатуры инстанцируются по каноническому типу получателя.

#include "types/type_read.hpp"
#include "location/location.hpp"
#include "semantic/core/pass.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include <optional>
#include <span>
#include <string_view>

namespace trust {

class TypeSystem;

/// Формы-специфичные тексты неуспеха разрешения (`[]`/`()`); определение — `typer/overload_call.hpp`.
struct CallFailureText;

} // namespace trust

namespace trust::semantic {

/// Тип может объявлять оператор (record/native class/native template, канонически).
[[nodiscard]] bool isUserOperatorType(const TypeReadModel& reg, TypeId type);

/// Выбранная перегрузка объявленного оператора: возврат + сигнатура + форма.
/// Для СВОБОДНОЙ формы заполняется `namespacePath` объявления: у оператора нет идентификатора,
/// поэтому C++-имя — trust-namespace (`<ns>::operator…`; имя модуля в C++-символ не входит),
/// вызов всегда эмитится квалифицированно (member-форма — пусто).
struct ResolvedUserOperator {
    TypeId returnType{INVALID_TYPE_ID};
    TypeId signature{INVALID_TYPE_ID};
    bool member{false};
    bool native{false};             ///< нативный свободный оператор (C++-символ — сам оператор, ADL)
    std::string_view namespacePath; ///< trust-namespace объявления (интернированный view; "" = корень)
};

/// ЕДИНЫЙ писатель факта «выбранный оператор» на узел (R1/R2): `Binary`/`RefTakeExpr` заполняются
/// одинаково — `signature` пишется ВСЕГДА (в т.ч. для единственной перегрузки, единый explicit-диспетч),
/// форма — member при `resolved.member`, иначе free.
template <typename Node>
inline void applyResolvedOperator(Node& node, const ResolvedUserOperator& resolved) {
    node.resolvedOperator.signature = resolved.signature;
    node.resolvedOperator.form = resolved.member ? OperatorForm::Member : OperatorForm::Free;
    node.resolvedOperator.native = resolved.native;
    node.resolvedOperator.namespacePath = resolved.namespacePath;
}
/// `operator()` - только member-форма (реестр `op::OperatorInfo::allowFree == false`): достаточно
/// выбранной сигнатуры (формы free у `()` не бывает).
inline void applyResolvedOperator(CallExpr& node, TypeId signature) {
    node.resolvedOperator.signature = signature;
    node.resolvedOperator.form = OperatorForm::Member;
    node.resolvedOperator.namespacePath = {};
}

/// Разрешает объявленный оператор symbol (символ+арность) для операндов operands (получатель
/// первый, `operands[0]`). `postfix` - только для `++`/`--`. `failure` — формы-специфичные тексты
/// неуспеха (`[]`/`()`); `what` — описание вызываемого для диагностик вывода типовых параметров.
/// При отсутствии/неоднозначности выдаёт диагностику и возвращает nullopt; для не-user типов без
/// объявленного оператора - nullopt без диагностики (решает вызывающий путь).
[[nodiscard]] std::optional<ResolvedUserOperator> resolveUserOperator(AnalysisContext& actx, std::string_view symbol, op::Arity arity,
                                                                      std::span<const TypeId> operands, bool postfix, MapperRange range,
                                                                      const CallFailureText* failure = nullptr, std::string_view what = {});

} // namespace trust::semantic
