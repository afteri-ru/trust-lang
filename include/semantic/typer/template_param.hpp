#pragma once
// ЕДИНЫЙ путь интернирования типового параметра объявления: имя + владелец/позиция + ГРАНИЦА
// (`T:Bound`). ГРАНИЦА (bound) задаёт ДОПУСТИМОЕ МНОЖЕСТВО типов параметра — это не только сужение:
// внутри выражения границы `+` расширяет множество, `-` сужает; проверка — членство `X ∈ Bound`.
// Граница — тип-набор (`TypeSetTypeData`), входит в identity параметра (`TemplateParamTag::bound`).
// Поэтому ВСЕ потребители обязаны получать TypeId параметра ЗДЕСЬ: иначе два пути дадут разные ключи
// (второе хранилище факта — нарушение [fact.owner]).

#include "ast/ast_nodes.hpp"
#include "types/call/binders.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace trust {

class TypeResolution;
class TypeSystem;

namespace semantic {

/// Имя СКРЫТОГО типового параметра, которым представляется набор в позиции параметра
/// (`f(x:combi)` ≡ `<__type_set:combi> f(x:__type_set)`). Префикс `__` зарезервирован за
/// компилятором, поэтому объявить такой параметр вручную нельзя.
inline constexpr std::string_view kTypeSetParamName = "__type_set";

/// TypeId типового параметра по узлу-биндеру объявления (`TemplateParam`: имя в `text()`, граница в
/// `m_type`). `owner`/`depth`/`index` — C++-модель владения (INVALID/0/0 — generic-функции; record_id
/// и позиция — record/class-шаблоны). Граница нормализуется: имя типа-класса оборачивается в
/// одно-веточный набор, именованный набор берётся как есть, inline-набор собирается из веток.
[[nodiscard]] TypeId templateParamTypeId(const TypeResolution& types, TypeSystem& reg, const TemplateParam& binder, TypeId owner, uint32_t depth,
                                         uint32_t index);

/// Результат разбора ЯВНЫХ шаблонных аргументов формы `:f<...>` (IdentType с templateArgs) по
/// биндерам объявления: типовые параметры получают привязки, value-аргументы остаются в AST
/// (использует кодоген). Единственный владелец правила «позиция аргумента → биндер».
struct ExplicitTemplateArgBinding {
    TemplateBindings bindings; ///< привязки ТИПОВЫХ параметров (в порядке биндеров)
    std::size_t provided{0};   ///< сколько аргументов записано в форме
    std::size_t expected{0};   ///< минимум обязательных аргументов (pack допускает больше)
    bool arityOk{true};        ///< число аргументов соответствует биндерам
    bool resolved{true};       ///< все типовые аргументы разрешились в тип
};

/// Разобрать явные шаблонные аргументы `ident` для функции `callee` (value-параметры пропускаются;
/// типовой pack забирает остаток аргументов).
[[nodiscard]] ExplicitTemplateArgBinding bindExplicitTemplateArgs(const TypeResolution& types, const FuncDecl& callee, const IdentType& ident);

/// Дописать инстанцированные типовые аргументы в порядке биндеров (value-параметры пропускаются,
/// type-pack разворачивается) — единый источник для `CallResolution::templateArguments` (`CallExpr` и
/// `RefMakeExpr`) адреса generic-функции.
void appendResolvedTemplateArgs(const TypeResolution& types, TypeSystem& reg, const FuncDecl& callee, const TemplateBindings& bindings,
                                std::vector<TypeId>& out);

/// TypeId набора, если аннотация ЯВЛЯЕТСЯ набором (именованный тип-набор `:combi` либо inline
/// `:(:A + :B)`); INVALID — аннотация не набор либо не разрешилась. ЕДИНЫЙ владелец факта
/// «аннотация → тип-набор»: им пользуются и граница `T:Bound`, и разворот набора в позиции параметра
/// (второго построения набора из узла быть не должно).
[[nodiscard]] TypeId annotationTypeSetId(const TypeResolution& types, const AstNodeBase& typeNode);

/// Является ли `param` скрытым типовым параметром набора (`f(x:combi)`) — для диагностик вызова:
/// пользователь не писал такого имени, поэтому сообщение говорит о наборе, а не о параметре.
[[nodiscard]] bool isTypeSetParam(const TypeReadModel& reg, TypeId param);

/// Тип ЗНАЧЕНИЯ value-параметра шаблона (`<N:Int32>`): аннотация биндера (`m_type`) резолвится в
/// КОНКРЕТНЫЙ встроенный значимый тип (числа/логический/символ) — параметр является compile-time
/// ЗНАЧЕНИЕМ этого типа, а НЕ типовым параметром с границей `T:Bound`. nullopt — типовой параметр
/// (граница-набор/класс/структура) либо аннотации нет. ЕДИНЫЙ владелец различения «value-параметр
/// vs граница» ([fact.single-derivation]): им пользуются scope резолва, проверка использования, регистрация в скоупе и
/// кодоген шапки шаблона.
[[nodiscard]] std::optional<TypeId> valueTemplateParamType(const TypeResolution& types, const TemplateParam& binder);

} // namespace semantic
} // namespace trust
