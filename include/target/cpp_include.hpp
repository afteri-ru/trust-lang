#pragma once

// Разбор `@[include("header"[, "c++NN"[, "c++MM"]])@]` — запись заголовка с ОКНОМ целевого стандарта,
// в котором `#include` допустим ([target.facts-owner]). Заголовок может нести РАЗНЫЕ окна (несколько атрибутов
// `@[include@]` на носителе) — например, при переименовании заголовка между стандартами.
//
// Окно — понятие ЦЕЛЕВОГО стандарта, поэтому разбор лежит в `target` (`parseCppStandard`), а не в
// `attrs`: `attrs` — чистый слой значений/реестра БЕЗ зависимости от `target`. Единый владелец разбора
// аргументов `@[include@]` и вывода эффективного окна объявления ([fact.owner]): semantic/transpiler не дублируют.

#include "target/cpp_standard.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Окно целевого стандарта `[min, removed)`: пустое поле — граница не задана.
struct CppStdWindow {
    std::optional<CppStandard> min;     ///< нижняя граница (включительно), если задана
    std::optional<CppStandard> removed; ///< верхняя граница (исключительно), если задана
    [[nodiscard]] bool empty() const noexcept { return !min.has_value() && !removed.has_value(); }
};

/// Одна запись `@[include(...)@]`: заголовок (как записан) + окно целевого стандарта.
struct CppIncludeEntry {
    std::string header;  ///< имя/директива заголовка (форма — attrs::includeDirective)
    CppStdWindow window; ///< окно, в котором заголовок включается
};

/// Разбор аргументов `@[include(...)@]`: аргумент-написание уровня (`c++NN`, разбирается
/// `parseCppStandard`) — спецификатор окна (по порядку: `min`, затем опц. `removed`); прочие —
/// заголовки. Все заголовки ОДНОГО атрибута получают одно окно (разные окна — разные атрибуты).
/// Написание уровня зарезервировано за спецификатором окна (голое имя `c++NN` заголовком быть не
/// может). Пустые аргументы игнорируются.
[[nodiscard]] inline std::vector<CppIncludeEntry> parseIncludeEntries(const std::vector<std::string>& args) {
    std::vector<std::string> headers;
    std::vector<CppStandard> specs;
    for (const std::string& arg : args) {
        if (arg.empty()) {
            continue;
        }
        if (const std::optional<CppStandard> level = parseCppStandard(arg)) {
            specs.push_back(*level);
        } else {
            headers.push_back(arg);
        }
    }
    std::vector<CppIncludeEntry> entries;
    entries.reserve(headers.size());
    for (std::string& header : headers) {
        CppIncludeEntry entry;
        entry.header = std::move(header);
        if (!specs.empty()) {
            entry.window.min = specs[0];
        }
        if (specs.size() >= 2) {
            entry.window.removed = specs[1];
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

/// Активна ли запись при целевом стандарте `target` (`min ≤ target` и (`removed` нет или `target < removed`)).
/// Неизвестный целевой стандарт (`nullopt`) окно НЕ фильтрует (заголовок сохраняется — без выдуманного уровня).
[[nodiscard]] inline bool cppIncludeActiveAt(const CppIncludeEntry& entry, std::optional<CppStandard> target) noexcept {
    if (!target.has_value()) {
        return true;
    }
    if (entry.window.min.has_value() && !cppStandardAtLeast(*target, *entry.window.min)) {
        return false;
    }
    if (entry.window.removed.has_value() && cppStandardAtLeast(*target, *entry.window.removed)) {
        return false;
    }
    return true;
}

/// Похож ли аргумент `@[include@]` на спецификатор стандарта (`c++NN`). Нужен валидатору, чтобы
/// отвергнуть НЕизвестное написание уровня (`c++99`), которое иначе молча ушло бы как имя заголовка.
[[nodiscard]] inline bool looksLikeCppStandard(std::string_view arg) noexcept {
    return arg.size() >= 3 && arg[0] == 'c' && arg[1] == '+' && arg[2] == '+';
}

/// ЭФФЕКТИВНОЕ окно стандарта объявления: явный `@[cpp_std("min"[, "removed"])@]` ПЕРЕБИВАЕТ; при его
/// отсутствии окно ВЫВОДИТСЯ из окна `@[include("hdr","c++NN"[,"c++MM"])@]` (первая запись со стандартом) —
/// так дублирование `@[include(...,"c++17")@]` + `@[cpp_std("c++17")@]` не требуется. Оба вектора —
/// сырые аргументы соответствующих атрибутов носителя (`nullptr` — атрибута нет).
[[nodiscard]] inline CppStdWindow effectiveDeclStdWindow(const std::vector<std::string>* cppStdArgs, const std::vector<std::string>* includeArgs) {
    CppStdWindow window;
    if (cppStdArgs != nullptr && !cppStdArgs->empty() && !cppStdArgs->at(0).empty()) {
        window.min = parseCppStandard(cppStdArgs->at(0));
        if (cppStdArgs->size() >= 2 && !cppStdArgs->at(1).empty()) {
            window.removed = parseCppStandard(cppStdArgs->at(1));
        }
        return window;
    }
    if (includeArgs != nullptr) {
        for (const CppIncludeEntry& entry : parseIncludeEntries(*includeArgs)) {
            if (!entry.window.empty()) {
                return entry.window;
            }
        }
    }
    return window;
}

} // namespace trust
