#pragma once

// Применимость асинхронных маркеров объявления типа: `@[coroutine@]`/`@[awaitable@]` объявляют
// НАТИВНЫЙ протокол (`promise_type`/`operator co_await`), который предоставляет C++-реализация.
// Носитель — объявление нативного класса/шаблона; на record-типе / enum / variant / алиасе
// реализации нет — явная диагностика вместо молчаливого игнора (AGENTS п.5).
// Каноническая форма привязки к имени с ':' — ПОСЛЕ двоеточия: `: @[attribut@] Name ...`.

#include "types/type_id.hpp"

#include <initializer_list>
#include <string_view>

namespace trust {

class AstNodeBase;
class ClassDecl;
class Context;
class AnalysisContext;

namespace semantic {

/// Проверяет ВСЕ носители объявления (Binary + имя слева + RHS): привязка возможна к любому из
/// них (`: @[x@] Name` пишет атрибут в имя слева). `what` — описание объявления для диагностики.
void reportAsyncMarksOnNonNativeType(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what);

/// Асинхронные метки недопустимы на переменной/поле, параметре функции и типе-использовании:
/// единственные носители протокола — объявление функции либо объявление нативного типа/шаблона.
/// Атрибут может быть привязан к нескольким носителям одной позиции — диагностика одна на атрибут.
void reportAsyncMarksOnInvalidCarrier(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what);

/// Результат проверки capability `static_view` по поверхности объявления нативного типа/шаблона.
struct StaticViewShape {
    bool ok = false;
    std::string reason;
};

/// ЕДИНЫЙ предикат capability `static_view`: `@[dependent@]` + const `.size^(): UInt64` +
/// const `.data^(): ptr const Elem^`. `nativeDeclaration` — объявление нативного типа (`::-`/`=`).
[[nodiscard]] StaticViewShape checkStaticViewShape(AnalysisContext& actx, TypeId cls, const ClassDecl& ncd, bool nativeDeclaration);

} // namespace semantic
} // namespace trust