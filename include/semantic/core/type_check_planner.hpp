#pragma once

// ЕДИНЫЙ планировщик проверки типа (`~`/`~~`/`~~~`/`<~`/`<~~`) для выражений и `match`.
// Вход — разобранные операнды/паттерн и отношение; выход — `TypeCheckPlan` (факт для кодогена)
// либо диагностика. Второго решения «статика/рантайм» у потребителей нет.

#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/call.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace trust {

class AnalysisContext;

enum class TypeCheckPatternForm : std::uint8_t {
    kType,           ///< образец-тип (резолвленный `TypeId`)
    kLiteralMembers, ///< литеральный словарь-образец требований к полям
    kRuntimeName,    ///< имя типа из строковой переменной (`-freflection`)
};

struct TypeCheckRequest {
    MapperRange range{};        ///< диапазон диагностики (паттерн/оператор)
    MapperRange warningRange{}; ///< диапазон `-Wdynamic-type-check`; пусто — как `range`
    TypeRelation relation{TypeRelation::kNominal};
    TypeId candidate{INVALID_TYPE_ID};
    TypeId pattern{INVALID_TYPE_ID};
    TypeCheckPatternForm form{TypeCheckPatternForm::kType};
    std::span<const MemberRequirementTag> literalRequirements{};
    std::string_view operatorSpelling{};
    std::optional<RefType> sourceRef{}; ///< вид ссылки ИСХОДНОГО операнда (ptr/shared → своя форма проверки)
    bool sourceGuarded{false};          ///< исходный операнд — синхронизированная (guarded) ссылка (policy/impl)
    bool sourcePointeeConst{false};     ///< исходный операнд — ссылка с pointee-const (шаблон даункаста `const T`)
};

struct TypeCheckDecision {
    TypeCheckPlan plan{};
    bool error{false};
};

/// Классифицирует сайт проверки. Ошибки и warning выдаёт сам (единственная точка решения).
[[nodiscard]] TypeCheckDecision planTypeCheck(AnalysisContext& actx, const TypeCheckRequest& request);

} // namespace trust