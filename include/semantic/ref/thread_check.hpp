#pragma once

// Анализатор потоковых контрактов (stdlib-модуль `thread`, pthread):
//   * `@[thread]` на функции — тело потока: результат обязан быть `Void`; каждый параметр — value,
//     либо `shared`/`weak` с thread-safe политикой доступа (`AccessMutex`/`AccessRwMutex`) или с
//     явным обязательством `@[thread_safe]`; raw/native ссылки и `unique` через границу pthread
//     запрещены (тихая копия/время жизни); доступ к ВНЕШНЕЙ переменной (program-storage/захват) без
//     маркера — `-Wthread-external-access` (Error); вызов функции без контракта `@[thread]`/
//     `@[func_pure]`/`@[func_const]` — `-Wthread-unsafe-call` (Warning);
//   * `@[thread]` на параметре API-запуска — аргумент обязан быть ссылкой на функцию (`& name`)
//     или лямбдой с тем же контрактом; обработчик ошибки тела (guarded-задача) — тоже параметр
//     `@[thread]` и проверяется как тело («0 аргументов» обеспечивает C++ `static_assert`);
//   * `@[thread_safe]` — АТРИБУТ ТИПА (тип переменной/поля/параметра): обязательство
//     межпоточной синхронизации доступа к данным этого типа. В теле потока для ссылочного
//     параметра он снимает требование политики доступа; `shared`/`weak` с thread-safe политикой
//     эквивалентны. Противоречие с `AccessSingleThread` (types/type/REFType.md §13.3) — ошибка.
//
// ⚠ Проверка эффектов покрывает СВОБОДНЫЕ функции и доступ к внешним переменным: `obj.method()`
// не диагностируется здесь (MethodTable хранит DeclId, а не узел объявления), а маркер поля
// через `obj.field` читается на типе ОБЪЕКТА/переменной, не на самом поле.

#include "ast/ast_nodes.hpp"
#include "semantic/core/pass.hpp"

#include <string_view>

namespace trust {

/// Проверить объявление `@[thread]`-функции: результат/параметры/доступ к program-storage.
/// `what` — как назвать функцию в диагностике (например "thread body function").
void checkThreadBodyParams(AnalysisContext& actx, const FuncDecl& fn, std::string_view what);

/// Проверить аргументы вызова: аргумент параметра `@[thread]` обязан быть функцией/лямбдой,
/// её контракт проверяется здесь же.
void checkThreadCallArgs(AnalysisContext& actx, const CallExpr& call);

/// Применимость потоковых атрибутов объявления: тело/лямбда/метод, `@[thread_safe]` только в теле.
/// Вызывается для каждого FuncDecl.
void checkThreadAttrApplicability(AnalysisContext& actx, const FuncDecl& fn);

/// Член класса не может быть телом/launch-API потока: явная диагностика вместо тихого игнора.
void checkThreadMemberApplicability(AnalysisContext& actx, const FuncDecl& fn);

} // namespace trust
