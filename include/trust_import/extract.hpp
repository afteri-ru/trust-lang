// Извлечение модели из C++-заголовка прямым C++ API clang: `CompilerInstance` +
// `ASTFrontendAction` + `ASTConsumer`. `ClangTool` не используется намеренно — он не даёт
// нужных данных и вносит свой слой над AST. Один прогон = один стандарт C++.
#pragma once

#include <string>
#include <vector>

#include "trust_import/model.hpp"
#include "trust_import/standards.hpp"

namespace trust_import {

/// Параметры одного прогона.
struct ExtractRequest {
    std::string m_header_path;               ///< входной заголовок
    CppStandard m_standard;                  ///< -std=<standard>
    std::vector<std::string> m_clang_args;   ///< дополнительные аргументы (-I/-D/...)
    std::vector<std::string> namespaces;     ///< ограничение обхода пространствами имён (пусто — все)
    std::vector<std::string> m_import_roots; ///< все корни модуля (для различения своих заголовков)
};

/// Результат извлечения: сущности одного стандарта и признак успешного разбора.
struct ExtractResult {
    bool parsed = false;
    std::vector<Entity> m_entities;
    std::vector<AttributeFinding> m_findings;
};

/// Прогон заголовка под заданным стандартом. Системные и транзитивные заголовки отсекаются
/// фильтром `SourceManager::isInMainFile`; в модель попадают только объявления этого корня.
[[nodiscard]] ExtractResult extractEntities(const ExtractRequest& request);

/// Каталог ресурсов clang (`<llvm>/lib/clang/<version>`): нужен драйверу для поиска встроенных
/// заголовков. Пустой результат — ресурсы не найдены (ошибка конфигурации).
[[nodiscard]] std::string findClangResourceDir();

} // namespace trust_import