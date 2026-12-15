#pragma once

// Зона «политика допустимости»: какие объявления НЕ допускаются к изменению представления.
// Зона отдельная и именованная: сюда добавляется будущая функциональность (внешний ABI, линковка),
// не смешивая её с анализом вызовов и cost-model.

#include "location/decl_id.hpp"
#include "optimize/analysis/binding.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace trust {

class AttrPool;
class FuncDecl;

} // namespace trust

namespace trust::optimize {

/// Причина недопустимости; `kNone` — объявление можно де-эрэйзить/специализировать.
/// ОДИН X-macro список: enum и текст причины (второй таблицы «причина → текст» нет).
#define INELIGIBILITY_LIST(M)                                                                                              \
    M(None, "")                                                                                                            \
    M(ExternalAbi, "the function has an external C/C++ ABI (@[export@]/native); representation derivation is not applied") \
    M(InterfacePublished, "the function is published by a module header; the interface keeps language types")              \
    M(Operator, "the operator signature is fixed by the language")                                                         \
    M(Template, "the function is generic (a C++ template); parameter representations are not derived")                     \
    M(PackShape, "variadic/parameter-pack arity is not fixed")                                                             \
    M(NoDefinition, "the function has no definition")                                                                      \
    M(UnnamedParameter, "the parameter has no name")                                                                       \
    M(OpaqueCppBody, "the function body contains a C++ embed; names it uses are not observable")

enum class Ineligibility : std::uint8_t {
#define INELIGIBILITY_ENUM(name, text) k##name,
    INELIGIBILITY_LIST(INELIGIBILITY_ENUM)
#undef INELIGIBILITY_ENUM
};

/// Условия объявления, действующие на ВСЕ узлы одной функции (forward-объявление и определение).
/// `publishedDecls` — объявления, публикуемые заголовком модуля (`nullptr` — нет фактов интерфейса).
[[nodiscard]] Ineligibility declarationIneligibility(const FuncDecl& fn, const AttrPool& attrs, const std::set<DeclId>* publishedDecls) noexcept;

/// Текст причины для диагностики (единственный потребитель `enum` — сообщение в точке).
[[nodiscard]] std::string_view ineligibilityReason(Ineligibility reason);

/// Причина недопустимости тела/сигнатуры; `position` задана, если причина локальна для позиции.
struct BodyIneligibility {
    Ineligibility reason = Ineligibility::kNone;
    std::optional<std::size_t> position;
};
/// Причина недопустимости ТЕЛА/СИГНАТУРЫ группы (после объявления): нет тела, вариадик/пак,
/// безымянный параметр. `positions` — позиции-кандидаты (уже вычислены владельцем политики).
/// Решение — данные: диагностику и запись политики делает `admitDeclaration`.
[[nodiscard]] BodyIneligibility bodyIneligibility(const FunctionGroup& group, const std::vector<std::size_t>& positions);

/// Политика группы (декларация/тело): решает, какие позиции — кандидаты (`candidatePositions`),
/// и допускает ли группа к решению (`isAdmitted`). Недопустимость хотя бы одного узла делает группу
/// нерешаемой. Пустой набор кандидатов — «решать нечего», а не отказ.
void admitDeclaration(FunctionGroup& group, const AttrPool& attrs, const std::set<DeclId>* publishedDecls, DiagnosticEngine& diag, const Options& options);

/// Применить факты использования: наблюдённые/дефолтные позиции выбывают; непозиционные
/// использования (адрес/косвенный вызов/захват) и C++-вставка в теле делают группу нерешаемой.
/// Единственный решатель допуска (зона `eligibility`), причина — в точке.
/// ⚠ Позиция, выбывшая из набора кандидатов, — НЕ решение стадии: сообщается только аудитом
/// (`arg-type-widen`); порог `arg-type-limit` к ней не применяется (он — про выбранный уровень).
void admitUsage(FunctionGroup& group, const std::unordered_set<const AstNodeBase*>& referencedDecls, DiagnosticEngine& diag, const Options& options);

} // namespace trust::optimize