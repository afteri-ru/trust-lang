// Специализированные AST-узлы: IdentName и IdentType.
// Иерархия:
//   AstNodeBase
//     └-- IdentName    (kind = Ident, имя в text())
//          └-- IdentType (kind = TypeName, добавляет m_dims, m_params)

#pragma once

#include "ast/ident_name.hpp"
#include "ast/slots/slot_engine.hpp"
#include "ast/token.hpp"
#include <optional>
#include <string>
#include <vector>

namespace trust {

/// Типовой аргумент нативного шаблон-типа `Name<Arg...>`: владеемый узел аргумента и признак
/// pack-expansion (`:T...`). Один контейнер записей ([fact.no-ordinal-coupling]).
struct TemplateArg {
    AstNodePtr node;
    bool isPack = false;
};

/// IdentType - узел AST для хранения типа вида :Ident[...](...).
/// kind всегда ParserToken::Kind::TypeName.
/// Имя типа (то, что после ':') хранится в унаследованном text().
class IdentType : public IdentName {
  public:
    AST_SLOT_METHOD(IdentName, SLOTS_IdentType)
    IdentType()
    : IdentName(ParserToken::Kind::TypeName) {}

    explicit IdentType(std::string_view name)
    : IdentName(ParserToken::Kind::TypeName, name, nullptr) {}

    /// Терм-конструктор: имя читается из Term; правило имени (срез ведущего ':' и хвостового '^')
    /// применяет assignNameFromRaw в базовом IdentName.
    IdentType(TermPtr term, std::optional<std::vector<AstNodePtr>> dims = std::nullopt, std::optional<std::vector<AstNodePtr>> params = std::nullopt,
              AttrPool* pool = nullptr)
    : IdentName(term, ParserToken::Kind::TypeName, pool)
    , m_dims(std::move(dims))
    , m_params(std::move(params)) {}

    /// Uniform терм-конструктор генерируемой фабрики (kind всегда TypeName).
    /// При ctx != nullptr сам строит детей: m_dims из term->m_type (ARGS-терм `[...]`),
    /// m_params из term->m_args (call-аргументы `(...)`). Объявлен здесь, определён в token_type.cpp.
    IdentType(ParserToken::Kind /*k*/, TermPtr term, ConvertServices* ctx = nullptr);

    /// Read-only access to dims/params
    const auto& dims() const noexcept { return m_dims; }
    const auto& params() const noexcept { return m_params; }

    /// Истина, если это нативный шаблон-тип `vector<Int32>` (template-аргументы в m_templateArgs).
    /// Отличие от кортежных параметров `:Type(...)` (m_params).
    [[nodiscard]] bool isTemplate() const noexcept { return m_templateArgs.has_value(); }
    const auto& templateArgs() const noexcept { return m_templateArgs; }
    /// Устанавливает типовые аргументы нативного шаблона (visit_TYPE для `vector<Int32>`).
    void setTemplateArgs(std::vector<TemplateArg> args) { m_templateArgs = std::move(args); }

    /// Член-ТИП владельца-инстанса (`Map<K,V>::value_type`, в т.ч. цепочка `Owner<...>::A::B`):
    /// ЦЕПОЧКА имён членов слева-направо (внутренний `::` → внешний); владелец — сам узел
    /// (имя + типовые аргументы). Пусто — обычное имя типа. Единое представление member-type ref
    /// (без разбора текста: грамматика `t_member_core` кладёт имена в отдельный контейнер).
    void setMemberPath(std::vector<std::string> path) { m_memberPath = std::move(path); }
    [[nodiscard]] bool isMemberType() const noexcept { return !m_memberPath.empty(); }
    [[nodiscard]] const std::vector<std::string>& memberPath() const noexcept { return m_memberPath; }

    /// Материализованный семантикой тип аннотации с квалификаторами (const/reftype/policy/impl).
    /// Невалиден, если аннотация без квалификаторов. Кодоген рендерит его без повторного применения.
    mutable QualType resolvedState{};

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

  protected:
    std::optional<std::vector<AstNodePtr>> m_dims;   ///< Из [...] в `:TypeName[...](...)`
    std::optional<std::vector<AstNodePtr>> m_params; ///< Из (...) в `:TypeName[...](...)`
    /// Типовые аргументы нативного шаблона `Name<Arg...>` (наличие = шаблон-тип).
    std::optional<std::vector<TemplateArg>> m_templateArgs;
    /// Член-ТИП владельца-инстанса (`Owner<...>::A::B`); пусто — обычное имя типа.
    std::vector<std::string> m_memberPath;
};

} // namespace trust
