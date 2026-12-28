// ЕДИНАЯ формула имени модуля в C++-идентификаторах. Один encoder обслуживает:
//   * предопределённый макрос `@_MODULE_NAME_`;
//   * имя entry-функции (`moduleEntryIdent`);
//   * модульную изоляцию C++-имён (префикс/namespace, этап B);
//   * проверку уникальности загруженных модулей.
// Слой `location` выбран потому, что encoder нужен и `syntax` (парсер/макросы), и `types`
// (C++-проекция имени типа), и `transpiler`, и `module_loader` — без зависимостей между ними.

#pragma once

#include "location/module_index.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace trust {

/// Провайдер логического имени модуля (реализация — `ModuleResolver`/`ModuleLoader`).
/// Нужен слоям, которые проецируют модуль в C++-имя (`types`, `transpiler`), не завися
/// от загрузчика: невладеющий указатель внедряется владельцем компиляции (Pipeline).
class ModuleNameLookup {
  public:
    ModuleNameLookup() = default;
    virtual ~ModuleNameLookup() = default;
    ModuleNameLookup(const ModuleNameLookup&) = delete;
    ModuleNameLookup& operator=(const ModuleNameLookup&) = delete;

    /// Логическое имя модуля (заголовок без `;` либо stem программы). Индекс обязан быть
    /// зарегистрированным (иначе реализация сообщает FAULT/EXPECT).
    [[nodiscard]] virtual std::string_view moduleLogicalName(ModuleIndex index) const = 0;
};

/// Кодирование логического пути файла в идентификатор: тип scope (`\` файл программы,
/// `\\` модуль, `\\\` пакет) входит в имя, разделитель `\` -> `_`; для СОСТАВНЫХ путей символ `_`
/// дополнительно кодируется как `__` (иначе `\\a\b_c` и `\\a_b\c` дали бы одно имя).
/// Однокомпонентное имя (`\\module`/stem) остаётся как есть.
/// Тип scope обязателен: без него проектный `\\a\b` и пакетный `\\\a\b` совпали бы
/// (`a_b`), а C++-символы двух разных модулей — столкнулись бы при линковке.
/// Остаточная неоднозначность (одинаковый путь из разных корней) диагностируется загрузчиком.
[[nodiscard]] inline std::string encodeModuleNameForIdent(std::string_view logicalPath) {
    std::size_t markers = 0;
    while (markers < logicalPath.size() && logicalPath[markers] == '\\') {
        ++markers;
    }
    const std::string_view path = logicalPath.substr(markers);
    if (path.find('\\') == std::string_view::npos) {
        return std::string(path);
    }
    std::string out;
    out.reserve(path.size() * 2 + 2);
    switch (markers) {
    case 2: // `\\module\file` — модуль
        out.append("m_");
        break;
    case 3: // `\\\pkg\...` — файл пакета
        out.append("p_");
        break;
    default: // `\file` — файл программы (не импортируемый модуль)
        break;
    }
    for (const char ch : path) {
        if (ch == '\\') {
            out.push_back('_');
        } else if (ch == '_') {
            out.append("__");
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

/// Суффикс entry-функции модуля (`_main_`): маркер точки входа в C++-имени `<enc>_main_`.
/// ЕДИНСТВЕННЫЙ владелец маркера ([fact.owner]): и построение имени, и распознавание входа — здесь.
[[nodiscard]] inline constexpr std::string_view moduleEntrySuffix() noexcept {
    return "_main_";
}

/// Имя entry-функции модуля в C++: `<кодированное имя модуля>_main_`.
/// ЕДИНСТВЕННАЯ формула: её строит DSL-макрос `main`, её же проверяет обёртка `_main.cppt`.
[[nodiscard]] inline std::string moduleEntryIdent(std::string_view logicalPath) {
    return encodeModuleNameForIdent(logicalPath) + std::string(moduleEntrySuffix());
}

/// Модуль ИМПОРТИРУЕМ (есть заголовок `\path…`): только такие юниты изолируются в C++.
/// Headerless root-программа (logicalName = stem без `\`) импортирована быть не может —
/// ссылаться на её символы некому, изоляция не нужна (генерируемый C++ проще).
[[nodiscard]] inline bool isImportableModuleName(std::string_view logicalPath) noexcept {
    return !logicalPath.empty() && logicalPath.front() == '\\';
}

/// Кодированное имя модуля в C++-идентификаторах (`<enc>`): база имени заголовка модуля и
/// entry-функции. Символы ABI модуля это имя НЕ содержит (модуль вне ABI) — оно служит только
/// структурной согласованности артефактов сборки. Пусто — неимпортируемый headerless root.
[[nodiscard]] inline std::string moduleEncodedName(std::string_view logicalPath) {
    if (!isImportableModuleName(logicalPath)) {
        return {};
    }
    return encodeModuleNameForIdent(logicalPath);
}

/// Расширения сгенерированных артефактов ([fact.owner]: ЕДИНСТВЕННЫЙ владелец). Суффикс `t` отличает
/// сгенерированные артефакты от настоящих C++-файлов. Повторять формулу в других компонентах запрещено.
inline constexpr std::string_view kModuleHeaderExtension = ".hppt";
inline constexpr std::string_view kTranslationUnitExtension = ".cppt";
/// Расширение карты исходников (source map) — sidecar-артефакт каждого сгенерированного TU
/// (`<tu>.mapt`). ЕДИНСТВЕННЫЙ владелец расширения.
inline constexpr std::string_view kSourceMapExtension = ".mapt";

/// ЕДИНСТВЕННАЯ формула имени сгенерированного заголовка модуля/пакета: `<enc>.hppt`.
[[nodiscard]] inline std::string moduleHeaderFileName(std::string_view encodedModule) {
    return std::string(encodedModule) + std::string(kModuleHeaderExtension);
}

/// ЕДИНСТВЕННАЯ формула имени сгенерированной единицы трансляции модуля/пакета: `<enc>.cppt`.
[[nodiscard]] inline std::string translationUnitFileName(std::string_view encodedModule) {
    return std::string(encodedModule) + std::string(kTranslationUnitExtension);
}

/// Имя агрегированного ПАКЕТА stdlib: объединённые интерфейсы/определения ВСЕХ stdlib-модулей
/// (один TU на пакет). Имена строятся ОБЩЕЙ формулой по имени пакета (см. `moduleHeaderFileName`/
/// `translationUnitFileName`): `stdlib.hppt` / `stdlib.cppt`.
inline constexpr std::string_view kStdlibPackageName = "stdlib";

/// Один компонент имени модуля: непустой, начинается со строчной латинской буквы, символы
/// `[a-z0-9_]`, `_` не первая/последняя. Ведущая цифра запрещена: компонент проецируется в
/// C++-идентификатор (`<stem>_main_`), который не может начинаться с цифры.
/// ЕДИНСТВЕННЫЙ владелец правила компонента; используется и для полного логического пути,
/// и для stem headerless-программы (проецируется в C++-идентификатор entry `<stem>_main_`).
[[nodiscard]] inline bool isValidModuleNameComponent(std::string_view component) noexcept {
    if (component.empty() || component.front() == '_' || component.back() == '_' || std::isdigit(static_cast<unsigned char>(component.front()))) {
        return false;
    }
    for (const char c : component) {
        if (!(c == '_' || std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)))) {
            return false;
        }
    }
    return true;
}

/// Проверяет логическое имя модуля: 2 или 3 ведущих '\' (модуль/пакет), затем компоненты
/// через '\'. Каждый компонент проверяется `isValidModuleNameComponent`; пустые компоненты
/// запрещены (иначе один файл достижим разными написаниями). Один ведущий '\' — файл
/// программы, не модуль.
[[nodiscard]] inline bool isValidModuleLogicalName(std::string_view name) noexcept {
    std::size_t pos = 0;
    while (pos < name.size() && name[pos] == '\\') {
        ++pos;
    }
    if (pos < 2 || pos > 3 || pos == name.size()) {
        return false;
    }
    const std::string_view rest = name.substr(pos);
    std::size_t start = 0;
    for (std::size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '\\') {
            if (!isValidModuleNameComponent(rest.substr(start, i - start))) {
                return false;
            }
            start = i + 1;
        }
    }
    return true;
}

} // namespace trust
