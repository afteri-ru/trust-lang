#pragma once

// Встроенные имена для автодополнения LSP. Члены встроенных типов вычисляются из РЕАЛЬНОГО
// semantic-прогона stdlib (модули `\std();` загружаются через `Pipeline` один раз на процесс):
// единственный источник API встроенных типов — `.src`-реализации, поэтому каталог не читает ядро
// типов напрямую. Предопределённые макросы — проекция статического реестра парсера.
// Пользовательские имена живут в таблице анализатора (`SymbolIndex`).

#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

class Context;
class SemanticModel;

class BuiltinCatalog {
  public:
    /// Единственный экземпляр (ленивый, thread-safe magic static). Конструирование прогоняет
    /// semantic-pipeline над `\std();` и держит модель до конца процесса.
    static const BuiltinCatalog& instance();
    ~BuiltinCatalog();

    /// Канонические имена встроенных типов (порядок регистрации ядра — детерминирован).
    [[nodiscard]] std::vector<std::string> typeNames() const;
    /// true — имя принадлежит встроенному типу.
    [[nodiscard]] bool isBuiltinTypeName(std::string_view name) const;
    /// Члены встроенного типа из загруженных `.src`-реализаций: (имя, isFunction).
    /// Пусто — имя не встроенный тип.
    [[nodiscard]] std::vector<std::pair<std::string, bool>> membersOf(std::string_view typeName) const;

    /// Имена предопределённых макросов (`@_..._`) — проекция реестра парсера.
    [[nodiscard]] static std::vector<std::string> predefMacros();

    /// Имена встроенных рефлекторов компилятора (форма `__<имя>__`) — проекция реестра `types`.
    [[nodiscard]] static std::vector<std::string> reflectBuiltins();

    /// Имена DSL-макросов (первый терм группы, без `@`); доки — в хранилище прогона (`Context::macroDoc`).
    [[nodiscard]] const std::set<std::string>& dslMacros() const noexcept { return m_dslMacros; }

  private:
    BuiltinCatalog();
    BuiltinCatalog(const BuiltinCatalog&) = delete;
    BuiltinCatalog& operator=(const BuiltinCatalog&) = delete;

    /// Контекст прогона (владеет картой исходников; модель держит типы shared_ptr-ом).
    std::unique_ptr<Context> m_ctx;
    /// Модель semantic-прогона stdlib — владелец загруженных членов встроенных типов.
    std::unique_ptr<SemanticModel> m_model;
    std::set<std::string> m_dslMacros;
};

} // namespace trust
