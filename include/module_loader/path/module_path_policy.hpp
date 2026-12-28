// Чистая политика путей модулей: резолв модуля (файл `.src`) по корням поиска и обход
// модулей пакета. Без `Context`, без реестра модулей и без диагностик: ошибка возвращается
// строкой, решение о её фатальности принимает загрузчик (`reportFatal` — единственная точка).
#pragma once

#include "location/module_path.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust::module_path {

namespace fs = std::filesystem;

/// Резолв модуля: один файл и корень поиска, в котором он найден.
struct TargetFiles {
    std::vector<fs::path> files;
    fs::path scopeRoot;
    std::string error;
};

/// Канонизация пути: ошибка канонизации не делает уже найденный путь невалидным — остаётся он же.
[[nodiscard]] fs::path canonicalPath(const fs::path& path);

/// Канонизирует путь и добавляет в список, если такого ещё нет (единственная канонизация-дедуп).
void appendUniqueCanonical(std::vector<fs::path>& out, const fs::path& path);

/// Модули пакета: `.src` корня и каталогов первого уровня (скрытые каталоги пропускаются),
/// результат сортируется.
[[nodiscard]] std::vector<fs::path> collectPackageFiles(const fs::path& root, std::string& out_error);

/// Резолв модуля по корням поиска: модуль — файл, каталог целью импорта не является
/// (0 кандидатов / >1 — ошибка).
[[nodiscard]] TargetFiles resolveModuleFile(const ModulePath& path, const std::vector<fs::path>& roots);

/// Дополнительные корни из переменной окружения (`:`-разделённый список), порядок сохраняется.
void appendEnvList(std::vector<fs::path>& out, const char* env_name);

} // namespace trust::module_path
