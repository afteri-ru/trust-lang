#pragma once

// Применимость асинхронных маркеров объявления типа: `@[coroutine@]`/`@[awaitable@]` объявляют
// НАТИВНЫЙ протокол (`promise_type`/`operator co_await`), который предоставляет C++-реализация.
// Носитель — объявление нативного класса/шаблона; на record-типе / enum / variant / алиасе
// реализации нет — явная диагностика вместо молчаливого игнора (AGENTS п.5).
// Каноническая форма привязки к имени с ':' — ПОСЛЕ двоеточия: `: @[attribut@] Name ...`.

#include <initializer_list>
#include <string_view>

namespace trust {

class AstNodeBase;
class Context;

namespace semantic {

/// Проверяет ВСЕ носители объявления (Binary + имя слева + RHS): привязка возможна к любому из
/// них (`: @[x@] Name` пишет атрибут в имя слева). `what` — описание объявления для диагностики.
void reportAsyncMarksOnNonNativeType(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what);

/// Асинхронные метки недопустимы на переменной/поле, параметре функции и типе-использовании:
/// единственные носители протокола — объявление функции либо объявление нативного типа/шаблона.
/// Атрибут может быть привязан к нескольким носителям одной позиции — диагностика одна на атрибут.
void reportAsyncMarksOnInvalidCarrier(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what);

} // namespace semantic
} // namespace trust