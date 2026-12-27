#pragma once

// Контракт C++-бэкенда (домен transpiler): целевые/артефактные value-типы и ролевые операции.
// Заголовок самостоятелен (не включает backend.hpp): host-оркестратор и плагин используют его через backend.hpp.

#include "ast/ast_nodes.hpp"
#include "ir/hir_module.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "representation/table.hpp"
#include "utils/error.hpp"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace trust::backend {

struct BackendServices;
struct StageContext;

struct PackageDeps {
    std::vector<std::string> packageHeaders;
    std::vector<std::string> linkLibs;
};

struct CppArtifact {
    MapperFile index;
    std::filesystem::path path;
    PackageDeps deps;
    std::string entryParams;
    bool sawEntry = false;
    bool saved = false;
};

/// Интерфейсная проекция модуля: узлы заголовка, публикуемые определения, идентичности
/// объявлений заголовка и кросс-пакетные `#include` пакетов-владельцев.
struct ModuleHeaderProjection {
    std::vector<AstNodePtr> headerNodes;
    std::vector<const AstNodeBase*> publishedDeclarations;
    std::set<DeclId> headerDeclIds;
    std::vector<std::string> packageIncludes;
};

struct HeaderArtifact {
    ModuleHeaderProjection projection;
    std::filesystem::path path;
    bool saved = false;
};

/// Классификатор заголовков ПАКЕТОВ (`module` → имя `.hppt` пакета): `#include` только кросс-пакетный.
/// Плоский callback (context + function pointer): без `std::function` в ABI-контракте.
struct PackageHeaderResolver {
    using Callback = std::string (*)(const void*, ModuleIndex);
    const void* ctx = nullptr;
    Callback fn = nullptr;

    [[nodiscard]] std::string operator()(ModuleIndex module) const {
        EXPECT(fn != nullptr && "package header resolver callback must be set");
        return fn(ctx, module);
    }
};

/// Экспортная запись, подготовленная host-семантикой для C++-проекции заголовка ([backend.no-reanalysis]):
/// узел, определение функции и qualified-имя. C++-политику применяет плагин.
struct CppHeaderExport {
    AstNodePtr node;
    AstNodePtr definition;
    std::string qualifiedName;
};

/// Пара «forward-объявление → определение» для прокидывания экспортного C++-имени/alias.
struct CppForwardName {
    AstNodePtr forward;
    AstNodePtr definition;
};

/// Вход C++-проекции заголовка модуля.
struct CppHeaderInput {
    ModuleIndex module{};
    std::vector<CppHeaderExport> exports;
    std::vector<CppForwardName> forwardNames;
    std::set<DeclId> suppressedDecls;
};

/// C++-цель/вход стадии: host готовит данные/политику записи ([backend.no-reanalysis]/[artifacts.source-map]), плагин применяет C++-политику.
struct CppTarget {
    MapperFile index;
    std::filesystem::path path;
    bool deferSave = false;
    const representation::RepresentationTable* representations = nullptr;
    const PackageHeaderResolver* packageHeaderOf = nullptr;
    const CppHeaderInput* mainHeaderInput = nullptr;
    /// Самодостаточная TU без пакетного заголовка (`#include` своего `.hppt` не эмитится,
    /// объявления и тела в одном `.cppt`): прямой `Pipeline::run(withCpp)`/in-memory LSP.
    bool selfContained = false;
    std::optional<std::string> entryFunctionName;
    std::string programRecord;
    std::string codegenArgsRecord;
};

/// Модуль пакетного вывода: HIR-единица + host-подготовленный вход проекции заголовка.
struct CppPackageUnit {
    ModuleIndex module{};
    const HirModule* hir = nullptr;
    bool isMain = false;
    bool hasOutOfLine = false;
    bool prependSelfInclude = false;
    CppHeaderInput headerInput;
};

/// Запрос пакетного C++-вывода: один `.hppt` + один `.cppt` на пакет компиляции ([artifacts.source-map]/[backend.boundary-by-tool]).
struct CppPackageRequest {
    const StageContext* stage = nullptr;
    const representation::RepresentationTable* representations = nullptr;
    const PackageHeaderResolver* packageHeaderOf = nullptr;
    std::filesystem::path headerPath;
    std::string headerName;
    MapperFile headerIdx{}; ///< валиден — заголовок пакета эмитится пакетной эмиссией
    MapperFile cpptIdx{};   ///< валиден — out-of-line юниты дописываются в `.cppt` пакета
    const std::vector<CppPackageUnit>* units = nullptr;
    /// `--emit-cpp`: самодостаточная TU (объявления+тела, без пакетного заголовка) в `cpptIdx`.
    bool standalone = false;
    std::optional<std::string> entryFunctionName;
};

struct CppPackageResult {
    PackageDeps deps;
};

/// Операции C++-кодогенератора вне стадии (плагин `cpp`): единый вход пакетного вывода.
struct CppCodegenOps {
    CppPackageResult (*generatePackage)(BackendServices&, const CppPackageRequest&) = nullptr;
};

/// Полнота таблиц операций проверяется рядом с определениями структур (единственный источник полей).
[[nodiscard]] inline bool cppCodegenOpsComplete(const CppCodegenOps& ops) noexcept {
    return ops.generatePackage != nullptr;
}

} // namespace trust::backend