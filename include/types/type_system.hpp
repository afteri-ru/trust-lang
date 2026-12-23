#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "types/type/data_payload.hpp"
#include "types/call/binders.hpp"
#include "types/registry/annotation_facts.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/registry/builtin_type_core.hpp"
#include "types/registry/callable_registry.hpp"
#include "types/call/callable_info.hpp"
#include "types/func/fn_identity.hpp"
#include "types/group.hpp"
#include "types/registry/named_type_registrar.hpp"
#include "types/registry/method_table.hpp"
#include "types/names/storage_key.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/type_id.hpp"
#include "types/registry/type_identity_scope.hpp"
#include "types/registry/type_name_index.hpp"
#include "types/registry/type_code_cache.hpp"
#include "types/registry/type_printer.hpp"
#include "types/registry/type_store.hpp"
#include "utils/string_view_hash.hpp"
#include "attrs/attr.hpp"
#include "location/location.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"

namespace trust {

// Forward declarations
class DiagnosticEngine;
class FunctionIdentity;
class Options;

/// Протокол frame-типы задаёт её promise в C++-реализации: `SingleValue` — `co_return` со
/// значением/без (return_value/return_void), `Sequence` — поток (`co_yield`/yield_value).
enum class FrameProtocol : std::uint8_t { SingleValue, Sequence };

class TypeSystem {
  public:
    explicit TypeSystem(DiagnosticEngine& diag, const Options& opts);

    /// Сброс к builtin-состоянию (пользовательские/структурные типы очищаются); вызывается
    /// на каждый запуск семантики. ЕДИНСТВЕННЫЙ вызывающий — прогон семантики; смешение
    /// «reset() + новый экземпляр» запрещено ([types.owner-of-form]/[fact.lazy-projection]). Инкрементирует поколение реестра.
    void reset();

    /// Поколение реестра: снимок (`SemanticModel`) действителен, пока поколение не изменилось.
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }

    // Корень владеет зонами и lifecycle; саму операцию выполняет зона-владелец.
    // Чтение потребителями — через TypeReadModel.
    [[nodiscard]] TypeStore& store() noexcept { return m_store; }
    [[nodiscard]] const TypeStore& store() const noexcept { return m_store; }
    [[nodiscard]] TypeNameIndex& names() noexcept { return m_names; }
    [[nodiscard]] const TypeNameIndex& names() const noexcept { return m_names; }
    [[nodiscard]] NamedTypeRegistrar& registrar() noexcept { return m_registrar; }
    [[nodiscard]] const NamedTypeRegistrar& registrar() const noexcept { return m_registrar; }
    [[nodiscard]] StructuralInterner& interner() noexcept { return m_interner; }
    [[nodiscard]] MethodTable& methods() noexcept { return m_methods; }
    [[nodiscard]] const MethodTable& methods() const noexcept { return m_methods; }
    /// Единый реестр записей вызываемых сущностей ([call.single-entity-and-axes]/D-C2): запись — только через зоны-владельцы
    /// регистрации (`MethodTable`, `DeclarationRegistry`); чтение — `TypeReadModel::callables()`.
    [[nodiscard]] CallableRegistry& callables() noexcept { return m_callables; }
    [[nodiscard]] const CallableRegistry& callables() const noexcept { return m_callables; }
    [[nodiscard]] BuiltinRegistry& builtins() noexcept { return m_builtins; }
    [[nodiscard]] const BuiltinRegistry& builtins() const noexcept { return m_builtins; }
    [[nodiscard]] const TypePrinter& printer() const noexcept { return m_printer; }
    /// Кеш канонических кодов типов (per-instance, очищается `reset()`).
    [[nodiscard]] TypeCodeCache& typeCodes() const noexcept { return m_codes; }
    /// Единая точка C++-идентичности сигнатур (читает зоны; состояния не имеет).
    [[nodiscard]] const FunctionIdentity& identity() const noexcept { return m_identity; }
    /// Read-модель над зонами (capability-narrowing для чтения).
    [[nodiscard]] const TypeReadModel& read() const noexcept { return m_read; }

    /// Общее иммутабельное ядро встроенных типов (ленивый, thread-safe, один экземпляр на процесс):
    /// единственный аксессор ИМЁН встроенных типов без прогона/реестра (LSP-каталог); члены (API)
    /// объявляют `.src`-реализации и живут в per-instance overlay `MethodTable`. Ядро неизменяемо —
    /// мутабельного доступа не выдаёт; per-instance состояние (пользовательские типы) — в экземпляре `TypeSystem`.
    [[nodiscard]] static const BuiltinTypeCore& builtinCore();

    // Собираются семантикой из ВСЕХ проанализированных объявлений, ВКЛЮЧАЯ модули, пришедшие
    // импортом: их AST не входит в корневой AST программы, поэтому borrow/thread-анализ берёт метки
    // из зоны `annotations()` (см. types/registry/annotation_facts.hpp).
    [[nodiscard]] TypeAnnotationFacts& annotations() noexcept { return m_annotations; }
    [[nodiscard]] const TypeAnnotationFacts& annotations() const noexcept { return m_annotations; }

    // Три НЕЗАВИСИМЫХ факта «асинхронного вида» типа: frame-тип с протоколом (`@[coroutine@]`),
    // ожидаемость (capability `awaitable` либо `@[awaitable@]` для не-frame awaiter'ов) и протокол
    // потока (capability `yieldable`) — часть frame-факта. Хранятся в TypeSystem, а не в AST — AST
    // импортируемых модулей не входит в корневой; ключ — TypeId абстрактного шаблона/класса.
    void markCoroutineFrameType(TypeId id, FrameProtocol protocol = FrameProtocol::SingleValue) { m_coroutineFrameTypes[id] = protocol; }
    void markAwaitableType(TypeId id) { m_awaitableTypes.insert(id); }
    /// Capability `static_view` (невладеющий view над статическими данными); хранится в TypeStore.
    void markStaticViewType(TypeId id) { m_store.markStaticViewType(id); }
    [[nodiscard]] bool isCoroutineFrameType(TypeId id) const;
    /// Ожидаемость НЕ производна от frame-типа: генераторы — frame, но `operator co_await` у них нет.
    [[nodiscard]] bool isAwaitableType(TypeId id) const;
    /// Frame-тип, чей promise поддерживает `co_yield` (поток значений): только у него `|^| v |^|`.
    [[nodiscard]] bool isYieldableFrameType(TypeId id) const;
    /// Тип результата frame-типы: типовой аргумент 0 экземпляра; у не-шаблонного frame — `Void`;
    /// INVALID — тип не frame. Не зависит от awaitability (нужен проверкам формы `co_return`).
    [[nodiscard]] TypeId frameResultTypeOf(TypeId id) const;
    /// Результат `co_await`: результат frame-типы либо типовой аргумент 0 шаблонного awaiter'а;
    /// у не-шаблонного awaiter-объекта результата нет (`Void`); INVALID — тип не awaitable.
    [[nodiscard]] TypeId awaitedTypeOf(TypeId id) const;

    // ДЕКЛАРАТИВНЫЕ УСЛОВИЯ ТЕЛА record-шаблона ([type-param.bound-single-clause]): `@[comptime@] <name> := <param> <op> <образец>`.
    // ЕДИНСТВЕННЫЙ владелец факта (инвалидация — reset()); хранится вне AST (AST импортируемых
    // модулей не входит в корневой), ключ — TypeId абстрактного шаблона.
    void addTemplateCondition(TypeId templateId, TemplateCondition condition);
    [[nodiscard]] const std::vector<TemplateCondition>& templateConditionsOf(TypeId templateId) const;

    // Пакет — ОТДЕЛЬНЫЙ структурный узел PackExpansion(pattern), а НЕ флаг в
    // TemplateParamTypeData: TypeKey не содержит TypeData, поэтому флаг в data не различал бы
    // `T` и `T...`. Group::kEllipsis занят runtime-вариадиками (`...` в вызовах/прототипах),
    // поэтому типовая pack-expansion имеет собственную группу Group::kPackExpansion.

    // Интернирование — зона StructuralInterner (`interner().getOrCreate*`); алгоритмы
    // подстановки — `types/subst` (принимают TypeWriteContext{read, interner}).

    // Регистрация абстрактного шаблона — зона NamedTypeRegistrar (registerNativeTemplate).

    // Регистрация — зона NamedTypeRegistrar (registerNativeClass); C++-struct НЕ генерируется
    // (cppName + include on-use), методы — MethodTable::addMethod.
  private:
    friend class NamedTypeRegistrar;
    friend class MethodTable;
    friend class StructuralInterner;

    DiagnosticEngine& m_diag;
    const Options& m_opts;

    /// Зоны состояния (единственные владельцы): дескрипторы/identity — TypeStore, имена — TypeNameIndex.
    /// Объявлены ДО зависимых зон; конструктор связывает их (TypeNameIndex читает TypeStore).
    TypeStore m_store;
    TypeNameIndex m_names;
    /// Зона встроенных определений/рантайм-символов (владеет per-instance таблицами).
    /// Объявлена до печати: принтер читает реализации встроенных типов.
    BuiltinRegistry m_builtins;
    /// Зона печати имён (projection only); читает TypeStore/BuiltinRegistry + провайдер модулей.
    TypePrinter m_printer;
    /// Кеш канонических кодов типов (владелец — корень; коды вычисляет FunctionIdentity).
    mutable TypeCodeCache m_codes;
    /// Идентичность сигнатур: читает зоны, состояния не имеет.
    FunctionIdentity m_identity;
    /// Зона создания именованных типов (транзакции reserve→push→bind); ссылается на контекст.
    NamedTypeRegistrar m_registrar;
    /// Единый реестр записей вызываемых сущностей ([call.single-entity-and-axes]/D-C2); объявлен до `MethodTable`, который
    /// держит ссылку и пишет записи при регистрации методов.
    CallableRegistry m_callables;
    /// Зона методов типа (запись — friend TypeStore/TypeSystem); читает TypeStore и идентичность.
    MethodTable m_methods;
    /// @[dependent@]/@[thread_safe@]-метки объявлений (см. одноимённую зону); очищаются reset().
    /// Объявлена до `m_read`: read-модель отдаёт её read-only аксессор (`annotations()`).
    TypeAnnotationFacts m_annotations;
    /// Read-модель над зонами (view; используется зонами, которым нужны только чтения).
    TypeReadModel m_read;
    /// Зона структурного интернирования (владеет TypeKey-таблицей); пишет через store/names.
    StructuralInterner m_interner;

    /// Метки асинхронного вида типа (TypeId абстрактного шаблона/класса); очищаются reset().
    /// Две метки одного факта «ожидаемость» (capability `awaitable` и `@[awaitable@]`) пишут в ОДИН set.
    /// Frame-тип хранит и протокол: `Sequence` невозможен без frame-метки (одно хранилище).
    std::map<TypeId, FrameProtocol> m_coroutineFrameTypes;
    std::set<TypeId> m_awaitableTypes;
    /// Условия тела record-шаблонов ([type-param.bound-single-clause]); ключ — TypeId абстрактного шаблона; очищаются reset().
    std::map<TypeId, std::vector<TemplateCondition>> m_templateConditions;

    /// Поколение реестра: инкрементируется КАЖДЫМ `reset()` (единственная точка инвалидации
    /// производных снимков). Читатели снимка (`SemanticModel`) сверяют поколение и падают
    /// (`EXPECT`) при обращении к устаревшему — молчаливые данные запрещены ([fact.lazy-projection]).
    std::uint64_t m_generation = 0;
};

} // namespace trust

// Предикаты категории типа определены через полный TypeSystem, поэтому включаются после класса.
#include "types/registry/type_predicates.hpp"
#include "types/union_closure.hpp"
