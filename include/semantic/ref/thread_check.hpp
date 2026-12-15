#pragma once

// Потоковые контракты (stdlib-модуль `thread`, pthread).
//
// `@[thread@]` — признак того, что функцию/метод БЕЗОПАСНО выполнять в отдельном потоке
// (независимо от типа возврата). Потоковая безопасность тела (все обращения к глобальному
// состоянию/ссылкам имеют `@[thread_safe@]`/`@[const@]`/синхронизирующую policy, все callee
// потокобезопасны) выводится и проверяется пост-проходом semantic/verify/function_attrs.
//
// Здесь — только:
//   * `@[thread@]` на ПАРАМЕТРЕ API-запуска — launch-контракт: аргумент обязан быть ссылкой на
//     функцию (`& name`) или лямбдой; в ТОЧКЕ ЗАПУСКА тело обязано возвращать `Void`, а параметры —
//     быть value/shared/weak с thread-safe policy или `@[thread_safe@]` (raw/native ссылки и unique
//     через границу pthread запрещены: тихая копия/время жизни);
//   * применимость атрибутов (`@[thread@]` — функция/метод/лямбда/launch-параметр;
//     `@[thread_safe@]` — маркер ТИПА при его определении).
//
// `@[thread_safe@]` — АТРИБУТ ТИПА (или маркер объявления/поля/параметра): обязательство
// межпоточной синхронизации доступа к данным.

#include "ast/ast_nodes.hpp"
#include "attrs/attr_pool.hpp"
#include "semantic/core/pass.hpp"
#include "types/type_id.hpp"

#include <string_view>

namespace trust {

/// Проверить launch-контракт цели: результат `Void`, параметры допускают переход через pthread.
/// `what` — как назвать функцию в диагностике (например "thread body function").
void checkThreadLaunchSignature(AnalysisContext& actx, const FuncDecl& fn, std::string_view what);

/// Проверить аргументы вызова: аргумент параметра `@[thread@]` обязан быть функцией/лямбдой,
/// её launch-контракт проверяется здесь же.
void checkThreadCallArgs(AnalysisContext& actx, const CallExpr& call);

/// Применимость потоковых атрибутов объявления: функция/метод/лямбда, `@[thread_safe@]` только
/// на типе/аннотации типа. Вызывается для каждого FuncDecl.
void checkThreadAttrApplicability(AnalysisContext& actx, const FuncDecl& fn);

/// Член класса может быть потокобезопасным (`@[thread@]` разрешён); launch-параметр экземплярного
/// члена по-прежнему бессмысленен (нет связанного метода) — явная диагностика вместо тихого игнора.
void checkThreadMemberApplicability(AnalysisContext& actx, const FuncDecl& fn);

/// Цель-функция/лямбда аргумента launch-параметра (`& name` или лямбда). nullptr — аргумент не
/// является ссылкой на функцию. Владелец формы — thread_check (единый разбор для launch/эффектов).
[[nodiscard]] const FuncDecl* threadTargetOf(const AstNodeBase* arg);

/// Атрибут на узле ИЛИ на узле его ТИПА: парсер может привязать `@[thread@]`/`@[thread_safe@]`
/// к любому из двух (`fn: @[thread@] F`, `K : @[const@] Int32`) — один факт в двух позициях.
[[nodiscard]] bool hasAttrOnNodeOrType(const AstNodeBase* node, const AstNodeBase* typeNode, const AttrPool& attrs, std::string_view name);

/// Атрибут параметра на самом Parameter или на его узле типа.
[[nodiscard]] bool paramHasAttr(const Parameter& pd, const AttrPool& attrs, std::string_view name);

/// Тип помечен `@[thread_safe@]` в своём определении (маркер типа, не произвольной аннотации).
[[nodiscard]] bool typeIsThreadSafe(AnalysisContext& actx, TypeId type);

} // namespace trust
