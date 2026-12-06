// Узкий интерфейс загрузки модулей для парсера (низкий слой, БЕЗ зависимостей от
// ModuleLoader/Parser). Аналог Clang `ExternalASTSource`: интерфейс объявлен в нижнем слое,
// реализация (ModuleLoader) - выше. Благодаря этому syntax/ast не зависят ни от `session`,
// ни от `module_loader`.

#pragma once

#include "location/module_name.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "diag/diag.hpp"
#include "diag/diag_set.hpp"

#include <optional>
#include <cstddef>
#include <string_view>
#include <vector>

namespace trust {

// Error-код компоненты module_api (единый формат: стабильный id, severity фиксирована Error, не -W).
#define MODULE_API_ERROR_LIST(M) M(ModuleNot, 13500, "Module '{}' is not loaded")

TRUST_ERROR_SET(module_api, ErrorId, MODULE_API_ERROR_LIST)

#undef MODULE_API_ERROR_LIST

/// ЕДИНАЯ диагностика «модуль не загружен» для сайтов импорта:
/// текст/severity задаются в одной точке (парсер, конвертер Term→AST, загрузчик).
inline void reportModuleNotLoaded(DiagnosticEngine& diag, MapperRange range, std::string_view spelling) {
    diag.reportError(module_api::ErrorId::ModuleNot, range, spelling);
}

class ModuleResolver : public ModuleNameLookup {
  public:
    ModuleResolver() = default;
    ~ModuleResolver() override = default;

    ModuleResolver(const ModuleResolver&) = delete;
    ModuleResolver& operator=(const ModuleResolver&) = delete;

    /// Загрузить файл или группу файлов по идентификатору (идемпотентно).
    /// Обычный импорт возвращает один индекс, групповой (`\\module()`) — несколько.
    [[nodiscard]] virtual std::vector<ModuleIndex> resolveModules(std::string_view moduleId, MapperRange range) = 0;

    /// Индекс УЖЕ загруженного модуля по spelling-идентификатору сайта импорта.
    /// НЕ загружает и не парсит (scope активного модуля).
    [[nodiscard]] virtual std::optional<ModuleIndex> findLoaded(std::string_view moduleId) const = 0;

    /// Проверить, загружен ли модуль по идентификатору (без загрузки).
    [[nodiscard]] virtual bool isModuleLoaded(std::string_view moduleId) const = 0;

    /// Логическое имя модуля (заголовок без `;` или stem программы). Индекс обязан быть
    /// зарегистрированным (иначе EXPECT). ЕДИНСТВЕННАЯ реализация — `ModuleLoader`.
    [[nodiscard]] std::string_view moduleLogicalName(ModuleIndex index) const override = 0;

    /// Число зарегистрированных модулей (для перебора при разрешении namespace-области).
    [[nodiscard]] virtual std::size_t moduleCount() const noexcept = 0;

    /// Модуль принадлежит ПАКЕТУ stdlib (пакет компиляции `stdlib`; иначе — пакет программы).
    /// Определяет ЗАГОЛОВОК ПАКЕТА модуля: артефакты агрегируются — один `.hppt`/`.cppt` на пакет.
    /// ЕДИНСТВЕННЫЙ владелец признака — загрузчик (корень stdlib).
    [[nodiscard]] virtual bool isStdlibModule(ModuleIndex index) const = 0;

    /// Видит ли @p importer protected-имена (`_::`) модуля @p owner: тот же файл, та же группа
    /// проекта или тот же пакет.
    [[nodiscard]] virtual bool canAccessProtected(ModuleIndex importer, ModuleIndex owner) const = 0;

    /// Модуль, в чьём теле сейчас идёт разбор (верх стека загрузки). Нужен для области
    /// module-алиасов; вне загрузки — FAULT.
    [[nodiscard]] virtual ModuleIndex currentModuleIndex() const = 0;
};

} // namespace trust
