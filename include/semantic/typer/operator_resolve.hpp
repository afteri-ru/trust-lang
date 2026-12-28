#pragma once

// Объявленные (пользовательские) операторы: единая точка разрешения ВСЕХ операторных форм
// (member/free, `[]`/`[]=`/`()`/`.`, бинарные/унарные). Операнды передаются в ИСХОДНОМ порядке
// (получатель первый); member-форма не получает неявный `this`, free-форма получает все операнды.
// Результат — полный `CallOutcome` конвейера (`resolveCallSite`); финиш — `finishUserOperator`
// (единый `finalizeCallSite`), отдельной сборки факта выбора здесь нет ([call.single-resolver]).

#include "types/type_read.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/overload_call.hpp"
#include "ast/nodes/expr_nodes.hpp"
#include "utils/error.hpp"
#include "types/call.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace trust {

class TypeSystem;

} // namespace trust

namespace trust::semantic {

/// Тип может объявлять оператор (record/native class/native template, канонически).
[[nodiscard]] bool isUserOperatorType(const TypeReadModel& reg, TypeId type);

/// Тип возврата выбранной сигнатуры оператора: производное от `FunctionTypeData::returnType`
/// (единственный владелец — сигнатура, [fact.owner]): отдельной копии типа возврата нет.
[[nodiscard]] inline TypeId operatorResultTypeOf(const TypeReadModel& reg, TypeId signature) {
    if (signature == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(signature));
    return fd != nullptr ? fd->returnType : INVALID_TYPE_ID;
}

/// ЕДИНЫЙ резолвер объявленного оператора (`[call.single-resolver]`): `symbol`+`arity` →
/// каноническое имя, кандидаты member ∪ free (по объявлению), `resolveCallSite`. `operands` —
/// операнды в исходном порядке (`operands[0]` — получатель) как записи сайта (тип+узел);
/// `declaredRaw` — сырые узлы ОБЪЯВЛЕННЫХ аргументов (без получателя; для binding
/// named/default member-форм `[]`/`()`/`[]=`), `nullptr` — binding не применяется. `postfix` —
/// только для `++`/`--`. `form`/`owner`/`ownerStyle` — типизированная форменная диагностика
/// (`[]`/`()` → `kOperatorMember` с типом-владельцем). При отсутствии/неоднозначности выдаёт
/// диагностику и возвращает nullopt; для не-user типов без объявленного оператора — nullopt без
/// диагностики (решает вызывающий путь).
[[nodiscard]] std::optional<CallOutcome> resolveUserOperator(AnalysisContext& actx, std::string_view symbol, op::Arity arity,
                                                             std::span<const CallArgSite> operands, const std::vector<AstNodePtr>* declaredRaw, bool postfix,
                                                             MapperRange range, CallDiagnosticForm form = CallDiagnosticForm::kOperator,
                                                             std::string_view owner = {}, CallOwnerStyle ownerStyle = CallOwnerStyle::kOfType);

/// Форменный отказ многоточия для операторных форм без разворота (`[]`/`[]=`): явная диагностика
/// `SemanticEllipsis` вместо дохождения узла-многоточия до кодогена ([ice.only-unreachable]).
/// true — многоточие обнаружено (диагностика выдана, элементы-многоточия удалены из `raw`).
[[nodiscard]] bool rejectOperatorEllipsis(AnalysisContext& actx, MapperRange range, std::vector<AstNodePtr>& raw, std::string_view symbol);

/// ЕДИНЫЙ финиш разрешённого объявленного оператора на узле-носителе (`Binary`/`RefTakeExpr`):
/// `finalizeCallSite` (выбор + аргументные факты + проверка привязки не-const нативной ссылки) и
/// материализация array-литералов объявленных аргументов к типам параметров сигнатуры
/// (`coerceLiteral` — target-directed коэрция литерала-массива, владелец — `ContainerTyper`).
template <typename Node, typename CoerceLiteral>
[[nodiscard]] inline FinalizedCall finishUserOperator(AnalysisContext& actx, Node& node, const CallOutcome& out, CoerceLiteral&& coerceLiteral) {
    FinalizedCall finalized = finalizeCallSite(actx, node, out);
    if (finalized.effectiveSignature == INVALID_TYPE_ID) {
        return finalized;
    }
    const TypeReadModel& reg = actx.registry().read();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(finalized.effectiveSignature));
    if (fd == nullptr) {
        return finalized;
    }
    const std::vector<const AstNodeBase*> values = operatorDeclaredArgumentValues(node);
    for (std::size_t i = 0; i < values.size() && i < fd->paramTypes.size(); ++i) {
        const AstNodeBase* value = values[i];
        if (value == nullptr || value->kind() != ParserToken::Kind::ArrayInit) {
            continue;
        }
        const TypeId target = fd->paramTypes[i];
        if (!reg.store().isArrayType(getUnqualifiedType(target))) {
            continue;
        }
        coerceLiteral(*const_cast<DictLiteralNode*>(static_cast<const DictLiteralNode*>(value)), target);
    }
    return finalized;
}

/// Состояние разрешения перегружаемого `.` (`_dot_(name: std::string): T`) для получателя-типа:
/// `kNotDeclared` — тип не объявляет `_dot_`; `kFailed` — диагностика уже выдана (нет подходящей
/// перегрузки/невалидный результат); `kResolved` — выбранная перегрузка в `resolved`.
enum class DotOperatorState : std::uint8_t { kNotDeclared, kFailed, kResolved };

struct DotOperatorResolution {
    DotOperatorState state = DotOperatorState::kNotDeclared;
    CallOutcome outcome{};
};
/// ЕДИНЫЙ резолвер перегружаемого `.` (fallback к полям/методам): имя члена — compile-time
/// литерал; ошибки выдаются здесь (диагностика до кодогена), вызывающий различает только
/// `kNotDeclared` (обычный путь/ошибка «нет члена») и остальные состояния.
[[nodiscard]] DotOperatorResolution resolveDotOperator(AnalysisContext& actx, TypeId receiverType, std::string_view memberName, MapperRange range);

} // namespace trust::semantic
