// Проекция ССЫЛОК имя→объявление для LSP (go-to-definition/hover по использованию).
// Единственный источник решения «куда разрешилось имя» — материализованные семантикой факты:
// `IdentName::resolvedDecl` (выбранная перегрузка/объявление) и `IdentName::resolvedTypeId`
// (для имён типов — диапазон объявления из реестра). Source map не расширяется.
#pragma once

#include "types/type_read.hpp"
#include "ast/token.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "types/type_system.hpp"

#include <functional>
#include <string>
#include <vector>

namespace trust {

class SourceMapWriter;

/// Одна ссылка: диапазон ИМЕНИ-ссылки и диапазон объявления-цели (оба — входные файлы этой же
/// компиляции, writer-домен offsets). Целевой файл определяется `decl.begin.fileIdx()`.
struct SymbolReference {
    MapperRange ref;
    MapperRange decl;
};

class DeclNodeIndex;
using ReferenceIndex = std::vector<SymbolReference>;

/// Цель перехода для ссылки на модуль (диапазон в файле модуля; пустой — нет цели).
using ModuleTargetRangeOf = std::function<MapperRange(ModuleIndex)>;

/// Цель перехода для extension-namespace: диапазон объявления типа (parent, name) в файлах прогона.
using NamespaceTypeTargetRangeOf = std::function<MapperRange(std::string_view parent, std::string_view name)>;

/// Собирает ссылки ТОЛЬКО текущего файла (`rootFile`): остальные файлы открываются как корень
/// собственной транспиляции, а память LSP ограничена размером редактируемого файла.
/// `source` расширяет диапазон ссылки до конца qualified-токена: AST-диапазон модульной ссылки
/// может покрывать только префикс, а текст нормализован семантикой до короткого имени.
/// `moduleTargetRangeOf` даёт цель для импорта модуля (файл модуля в карте исходников).
void collectReferences(AstNodeBase& root, MapperFile rootFile, const TypeReadModel& types, const SourceMapWriter& source, ReferenceIndex& out,
                       const ModuleTargetRangeOf& moduleTargetRangeOf = {}, const NamespaceTypeTargetRangeOf& namespaceTypeTargetRangeOf = {},
                       const DeclNodeIndex* declNodes = nullptr);

} // namespace trust
