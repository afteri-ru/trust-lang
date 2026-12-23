#pragma once

// Единое хранилище аргументных фактов результата разрешения вызова на узле-вызове ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]):
// `boundArguments`, `argumentCasts`, выведенные/явные типовые аргументы и признаки, производные от
// разрешения. Поля приватны — потребители читают только аксессоры; запись — через писательский
// API (семантика — единственный писатель). Второго хранилища этих фактов на узле нет.

#include "location/decl_id.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace trust {

class AstNodeBase;

/// Один привязанный аргумент вызова в каноническом порядке параметров. `value` — невладеющий узел:
/// для явного аргумента — `m_args`/`CallArgument::m_value`, для подставленного default — выражение
/// объявления-владельца, для материализованной семантикой формат-строки — узел callee
/// (`m_callee`: литерал формата либо выражение runtime-format-строки). `defaultDecl` (валиден) —
/// идентичность объявления, ЧЬЁ default-выражение подставлено; позиция записи = индекс слота
/// параметра. Признак default и его адрес — ОДНА запись, без параллельных векторов ([fact.no-ordinal-coupling]).
struct BoundArgument {
    const AstNodeBase* value = nullptr;
    DeclId defaultDecl{};

    [[nodiscard]] bool isDefault() const noexcept { return defaultDecl.isValid(); }
};

/// Результат разрешения аргументной части вызова (один владелец — узел-вызов).
class CallResolution {
  public:
    /// Применён ли binding аргументов (отличает отсутствие binding от пустого списка).
    [[nodiscard]] bool hasBoundArguments() const noexcept { return m_boundArguments.has_value(); }
    [[nodiscard]] std::size_t boundArgumentCount() const noexcept { return m_boundArguments.has_value() ? m_boundArguments->size() : 0; }
    [[nodiscard]] std::span<const BoundArgument> boundArguments() const noexcept {
        if (!m_boundArguments.has_value()) {
            return {};
        }
        return std::span<const BoundArgument>(*m_boundArguments);
    }
    [[nodiscard]] const BoundArgument* boundArgumentAt(std::size_t position) const noexcept {
        if (!m_boundArguments.has_value() || position >= m_boundArguments->size()) {
            return nullptr;
        }
        return &(*m_boundArguments)[position];
    }
    /// Список как владеемый контейнер (для API, принимающего `const std::vector&`); nullptr — binding нет.
    [[nodiscard]] const std::vector<BoundArgument>* boundArgumentList() const noexcept { return m_boundArguments.has_value() ? &*m_boundArguments : nullptr; }
    [[nodiscard]] std::span<const TypeId> argumentCasts() const noexcept { return m_argumentCasts; }
    [[nodiscard]] std::span<const TypeId> templateArguments() const noexcept { return m_templateArguments; }
    [[nodiscard]] bool isExplicitTemplateArgsRequired() const noexcept { return m_explicitTemplateArgsRequired; }
    [[nodiscard]] bool isNativeOverloadResolved() const noexcept { return m_nativeOverloadResolved; }

    // Писательский API: единственный путь изменения (вызывается семантикой).
    void setBoundArguments(std::optional<std::vector<BoundArgument>> boundArguments) noexcept { m_boundArguments = std::move(boundArguments); }
    void setArgumentCasts(std::vector<TypeId> casts) noexcept { m_argumentCasts = std::move(casts); }
    void setTemplateArguments(std::vector<TypeId> templateArguments) noexcept { m_templateArguments = std::move(templateArguments); }
    void clearTemplateArguments() noexcept { m_templateArguments.clear(); }
    void setExplicitTemplateArgsRequired(bool required) noexcept { m_explicitTemplateArgsRequired = required; }
    void setNativeOverloadResolved(bool resolved) noexcept { m_nativeOverloadResolved = resolved; }

    /// Ремап невладеющих `value` bound-аргументов (slot-engine клона/ремапа); читателям не нужен.
    template <typename Visitor>
    void visitBoundArgumentValues(Visitor&& visitor) {
        if (!m_boundArguments.has_value()) {
            return;
        }
        for (BoundArgument& argument : *m_boundArguments) {
            visitor(argument.value);
        }
    }

  private:
    std::optional<std::vector<BoundArgument>> m_boundArguments;
    std::vector<TypeId> m_argumentCasts;
    std::vector<TypeId> m_templateArguments;
    bool m_explicitTemplateArgsRequired{false};
    bool m_nativeOverloadResolved{false};
};

} // namespace trust
