#pragma once

// Встроенные имена для автодополнения LSP. Каталог НЕ хранит копию встроенного домена:
// типы/методы/члены вычисляются из общего иммутабельного ядра (`TypeSystem::builtinCore()`)
// при каждом обращении, предопределённые макросы — проекция статического реестра парсера.
// Единственный кэш — имена DSL-макросов: их разбор (`pipeline::loadDslMacros`) дорог и не
// выводится из ядра; кэш неизменяем с момента старта процесса (инвалидации не требует).
// Пользовательские имена живут в таблице анализатора (`SymbolIndex`).

#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

class BuiltinCatalog {
  public:
    /// Единственный экземпляр (ленивый, thread-safe magic static).
    static const BuiltinCatalog& instance();

    /// Канонические имена встроенных типов (порядок регистрации ядра — детерминирован).
    [[nodiscard]] static std::vector<std::string> typeNames();
    /// true — имя принадлежит встроенному типу.
    [[nodiscard]] static bool isBuiltinTypeName(std::string_view name);
    /// Члены встроенного типа: (имя, isFunction). Пусто — имя не встроенный тип.
    /// Дедупликация/сортировка — у потребителя (автодополнение).
    [[nodiscard]] static std::vector<std::pair<std::string, bool>> membersOf(std::string_view typeName);

    /// Имена предопределённых макросов (`@__...__`) — проекция реестра парсера.
    [[nodiscard]] static std::vector<std::string> predefMacros();

    /// Имена встроенных рефлекторов компилятора (форма `__<имя>__`) — проекция реестра `types`.
    [[nodiscard]] static std::vector<std::string> reflectBuiltins();

    /// Имена DSL-макросов (первый терм группы, без `@`); доки — в хранилище прогона (`Context::macroDoc`).
    [[nodiscard]] const std::set<std::string>& dslMacros() const noexcept { return m_dslMacros; }

  private:
    BuiltinCatalog();

    std::set<std::string> m_dslMacros;
};

} // namespace trust
