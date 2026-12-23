#pragma once

// Единый владелец лексического поиска свободных функций/расширений для `x.f(y)` ([call.single-resolver]):
// предикат допустимой конверсии получателя и сбор перегрузок по имени (простое имя +
// namespace-суженное `<Type>::name`) из заданной лексической области (без ADL).

#include "semantic/core/pass.hpp"
#include "diag/diag.hpp"
#include "symbols/table/symbol.hpp"
#include "types/call.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class AstNodeBase;
class DeclNodeIndex;

/// Допустима ли конверсия получателя `receiver` в первый параметр `param` свободной функции
/// при вызове через `.` ([call.single-resolver]): точное совпадение, привязка ссылки, upcast к базовому классу.
/// Шаблонный параметр-получатель разрешён — связывание выполняется унификацией (точно).
/// Числовые промоушены, завёртки и `:Any`-получатель запрещены.
[[nodiscard]] bool extensionReceiverAllowed(const TypeReadModel& reg, TypeId receiver, TypeId param);

/// Единый предикат совпадения сигнатуры свободной функции-расширения с методом ([call.single-resolver],
/// цель `@[supersede@]`): допустимый получатель и совместимая сигнатура остальных параметров/возврата
/// (тот же владелец, что и у call-site).
[[nodiscard]] bool extensionSignatureMatchesMember(const TypeReadModel& reg, TypeId freeSig, TypeId memberSig, TypeId receiver);

/// Область имени типа (`Type::`), ассоциированная с canonical-владельцем типа: для шаблон-инстансов и
/// нативных шаблонов — имя владельца. Пусто — у типа нет имени/области. ЕДИНЫЙ владелец правила
/// сопоставления extension-namespace с типом (используется и поиском кандидатов, и проверкой
/// объявления `@[supersede@]`).
[[nodiscard]] std::string typeScopeNamespaceOf(const TypeReadModel& reg, TypeId type);

/// Резолв имени в выбранной лексической области: возвращает символ (nullptr — нет).
/// `ownerDecl` — узел-объявление типа-владельца (область объявления типа для type-scope поиска);
/// `typeScopeNamespace`/`name` — область имени типа-владельца и короткое имя члена (кодек ключа
/// `<область>::<имя>` принадлежит вызывающему резолверу, не этому модулю).
using ExtensionNameResolver = const Symbol* (*)(void* ctx, const AstNodeBase* ownerDecl, std::string_view typeScopeNamespace, std::string_view name);

/// Один кандидат-расширение: проекция перегрузки владельца (`CallableOverload`) + производные
/// сигнатура/область/trust-имя в ОДНОЙ записи ([fact.no-ordinal-coupling]: без параллельных контейнеров). Кандидат — член
/// типа, объявленный в области имени этого типа (`Type:: { f(recv: Type, ...) }`).
struct ExtensionCandidate {
    TypeId signature{INVALID_TYPE_ID};
    const CallableOverload* overload = nullptr;
    const AstNodeBase* declarationScope = nullptr;
    std::string qualifiedName;
};

/// ЕДИНЫЙ результат сборки free-extension-кандидатов ([call.single-resolver]): один контейнер записей;
/// overload-записи принадлежат владельцу (`SymbolTable`), копии `Symbol` нет.
struct ExtensionCandidateSet {
    std::vector<ExtensionCandidate> entries;

    [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
};

/// Первый отклонённый по конверсии получателя кандидат ([call.single-resolver], docs §receiver): тип получателя не
/// приводится к параметру-получателю свободной функции по допустимым правилам (exact/ref-binding/
/// upcast). Нужен для диагностики причины (`SemanticExtensionReceiver`).
struct ExtensionReceiverRejection {
    TypeId receiver{INVALID_TYPE_ID};
    TypeId param{INVALID_TYPE_ID};
    std::string functionName;
};

/// Диагностика `SemanticExtensionReceiver` по сохранённому отказу конверсии получателя.
void reportExtensionReceiverRejection(AnalysisContext& actx, MapperRange range, const ExtensionReceiverRejection& rejection);

/// Собрать применимые к получателю free-extension-кандидаты в заданной лексической области.
[[nodiscard]] bool collectExtensionCandidates(AnalysisContext& actx, std::string_view name, TypeId receiverType, const ExtensionNameResolver& resolveName,
                                              void* resolverCtx, ExtensionCandidateSet& out, ExtensionReceiverRejection* rejection = nullptr);
/// То же по готовой read-модели (для definition-site проверки из `TypeResolution`, где нет `AnalysisContext`).
/// `declNodes` — индекс `DeclId → узел` (владелец `Context`): область объявления резолвится по
/// идентичности перегрузки, а не копируется указателем ([call.single-entity-and-axes]).
[[nodiscard]] bool collectExtensionCandidates(const TypeReadModel& reg, std::string_view name, TypeId receiverType, const ExtensionNameResolver& resolveName,
                                              void* resolverCtx, const DeclNodeIndex* declNodes, ExtensionCandidateSet& out,
                                              ExtensionReceiverRejection* rejection = nullptr);
/// То же для активной (текущей) лексической области.
[[nodiscard]] bool collectExtensionCandidates(AnalysisContext& actx, std::string_view name, TypeId receiverType, ExtensionCandidateSet& out,
                                              ExtensionReceiverRejection* rejection = nullptr);

} // namespace trust
