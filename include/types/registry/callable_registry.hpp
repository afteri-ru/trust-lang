#pragma once

// Единственный контейнер записей вызываемых сущностей ([call.single-entity-and-axes]/D-C2): ключ — `CallableId` (=`DeclId`).
// Запись тегирования: `CallableOverload` (объявленная перегрузка) либо `BuiltinOp` (встроенная
// компиляторная операция). `Symbol::overloads` и `MethodInfo::overloads` хранят только `CallableId`
// (индексы поиска); `MethodRef` — value-проекция записей для одного запроса (не хранилище).
// Владелец — `TypeSystem` (прогон); ядро встроенных записей сидится из `BuiltinTypeCore::callables`
// при конструировании и `reset()` (восстановление к builtin-состоянию).

#include "types/call/callable_info.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace trust {

class CallableRegistry {
  public:
    /// Одна запись реестра ([call.single-entity-and-axes]): объявленная перегрузка ЛИБО builtin-операция — иных состояний
    /// тип не допускает (тегированный sum-type, [call.single-entity-and-axes]).
    using Record = std::variant<CallableOverload, BuiltinOp>;

    /// Регистрация объявленной перегрузки по её идентичности `record.decl` (upsert запрещён -
    /// изменение через update/replace; повторная регистрация — дефект владельца).
    CallableId add(CallableOverload record);
    /// Регистрация синтетической объявленной перегрузки (идемпотентно): отсутствует — добавляется;
    /// уже есть с той же сигнатурой — no-op; другой вид/сигнатура под тем же `DeclId` — FAIL.
    void ensureOverload(CallableOverload record);
    /// Регистрация встроенной операции; повтор с другой операцией под тем же `DeclId` — коллизия
    /// синтетического id (FAIL), повтор той же операции идемпотентен.
    void addBuiltin(BuiltinOp record);
    /// Замена записи при смене идентичности (forward→definition): старая запись удаляется,
    /// новая кладётся под `record.decl`; возвращает новый `CallableId`.
    CallableId replace(CallableId oldId, CallableOverload record);
    /// Обновить существующую запись перегрузки под тем же `record.decl` (identity не меняется).
    void update(CallableOverload record);
    void erase(CallableId id) noexcept;
    /// Идентичность зарегистрирована (перегрузка или builtin-операция).
    [[nodiscard]] bool contains(CallableId id) const noexcept;
    /// Зарегистрирована ОБЪЯВЛЕННАЯ перегрузка (для потребителей `get`/`find`).
    [[nodiscard]] bool containsOverload(CallableId id) const noexcept;
    /// Запись ОБЪЯВЛЕННОЙ перегрузки; nullptr — не перегрузка/не зарегистрирована.
    [[nodiscard]] const CallableOverload* find(CallableId id) const noexcept;
    /// Запись обязана существовать (EXPECT с диагностикой).
    [[nodiscard]] const CallableOverload& get(CallableId id) const;
    /// Запись ВСТРОЕННОЙ операции; nullptr — не builtin/не зарегистрирована.
    [[nodiscard]] const BuiltinOp* builtinOpOf(CallableId id) const noexcept;
    /// Понижение аргументов вызова выбранной сущности (запись `Callable`).
    /// ЕДИНЫЙ аксессор для семантики и кодогена ([fact.owner]). `kDeclared` допустим только для формы без
    /// callable (`kAggregate`/неразрешённый `kIndirect`, т.е. невалидный `id`); для валидного
    /// `DeclId` отсутствие записи — контрактное нарушение (`EXPECT`), а не тихий fallback ([diag.fail-closed]).
    [[nodiscard]] ArgumentLowering argumentLoweringOf(CallableId id) const;
    /// Полная запись по идентичности; nullptr — не зарегистрирована.
    [[nodiscard]] const Record* recordOf(CallableId id) const noexcept;
    /// Namespace-путь свободной перегрузки, заполняемый из ключа регистрации (только если пуст).
    void setNamespacePathIfEmpty(CallableId id, std::string_view path);
    /// Value-проекция записей перегрузок в порядке `ids` (для `MethodRef::entries` одного запроса).
    [[nodiscard]] std::vector<CallableOverload> project(std::span<const CallableId> ids) const;
    /// Снимок/восстановление seed-состояния (ядро встроенных записей; см. `reset()`).
    void resetFrom(const CallableRegistry& source);
    void clear() noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return m_records.size(); }

  private:
    std::map<CallableId, Record> m_records;
};

} // namespace trust
