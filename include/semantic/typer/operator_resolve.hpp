#pragma once

// Объявленные (пользовательские) операторы: единая точка разрешения member/free форм.
// Операнды передаются в ИСХОДНОМ порядке (получатель первый); member-форма не получает
// неявный `this`, free-форма получает все операнды. Для нативных шаблонов-инстансов
// (`Iterator<T>`) сигнатуры инстанцируются по каноническому типу получателя.

#include "types/type_read.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "semantic/core/pass.hpp"
#include "utils/error.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include <cstdint>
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

/// Выбранная перегрузка оператора. Идентичность — `decl` (`DeclId`, R68); форма member/free
/// переносится в `CallSelection`; `methodOwner` — владелец member-объявления (делегат на базе).
struct ResolvedUserOperator {
    TypeId returnType{INVALID_TYPE_ID};
    TypeId signature{INVALID_TYPE_ID};
    DeclId decl{};
    TypeId methodOwner{INVALID_TYPE_ID}; ///< владелец member-объявления (`MethodRef::owner`); INVALID — free
    bool member{false};
};

/// ЕДИНЫЙ писатель факта «выбранный оператор» на узел (R1/R2/R68): `selection` узла получает
/// `callee` (`DeclId`), эффективную сигнатуру и форму (member/free); второй записи нет.
template <typename Node>
inline void applyResolvedOperator(Node& node, const ResolvedUserOperator& resolved) {
    EXPECT(resolved.decl.isValid() && "applyResolvedOperator: chosen operator has no DeclId (R68)");
    applyCallSelection(node, resolved.decl, resolved.signature, CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator},
                       resolved.member ? resolved.methodOwner : INVALID_TYPE_ID);
}

/// Разрешает объявленный оператор symbol (символ+арность) для операндов operands (получатель
/// первый, `operands[0]`). `postfix` - только для `++`/`--`. `failure` — формы-специфичные тексты
/// неуспеха (`[]`/`()`); `what` — описание вызываемого для диагностик вывода типовых параметров.
/// При отсутствии/неоднозначности выдаёт диагностику и возвращает nullopt; для не-user типов без
/// объявленного оператора - nullopt без диагностики (решает вызывающий путь).
[[nodiscard]] std::optional<ResolvedUserOperator> resolveUserOperator(AnalysisContext& actx, std::string_view symbol, op::Arity arity,
                                                                      std::span<const TypeId> operands, bool postfix, MapperRange range,
                                                                      const CallFailureText* failure = nullptr, std::string_view what = {});

/// Состояние разрешения перегружаемого `.` (`_dot_(name: StrChar): T`) для получателя-типа:
/// `kNotDeclared` — тип не объявляет `_dot_`; `kFailed` — диагностика уже выдана (нет подходящей
/// перегрузки/невалидный результат); `kResolved` — выбранная перегрузка в `resolved`.
enum class DotOperatorState : std::uint8_t { kNotDeclared, kFailed, kResolved };

struct DotOperatorResolution {
    DotOperatorState state = DotOperatorState::kNotDeclared;
    ResolvedUserOperator resolved{};
};
/// ЕДИНЫЙ резолвер перегружаемого `.` (fallback к полям/методам): имя члена — compile-time
/// литерал; ошибки выдаются здесь (диагностика до кодогена), вызывающий различает только
/// `kNotDeclared` (обычный путь/ошибка «нет члена») и остальные состояния.
[[nodiscard]] DotOperatorResolution resolveDotOperator(AnalysisContext& actx, TypeId receiverType, std::string_view memberName, MapperRange range);

} // namespace trust::semantic
