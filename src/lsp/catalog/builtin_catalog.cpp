#include "lsp/catalog/builtin_catalog.h"

#include "pipeline/pipeline.hpp" // единая точка semantic-прогона ([component.boundary])
#include "semantic/semantic_model.hpp"
#include "session/context.hpp"
#include "syntax/macro.h"
#include "syntax/predef_macro.hpp"
#include "types/reflect.hpp"
#include "types/type_system.hpp"
#include "utils/error.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

BuiltinCatalog::BuiltinCatalog() {
    m_ctx = std::make_unique<Context>(".");
    PipelineOpts opts;
    // LSP-каталог строится на частичном AST: диагностики не должны обрывать сбор имён/членов.
    opts.allow_semantic_on_errors = true;
    opts.input_file = "catalog.src";
    // Синтетический главный модуль грузит зонтичный `\std();`: реализация каждого builtin-типа
    // (`stdlib/builtin/*.src`) объявляет его API (`=`-тело) — единый источник членов для LSP.
    const MapperFile idx = m_ctx->source().addSource(opts.input_file, "\\\\std();\n");
    m_ctx->diag().clear();
    Pipeline pipeline(*m_ctx, opts);
    // Программный режим (не kAnalysis): резолвит экспорт импортов и даёт полную модель,
    // как реальный прогон; C++-бэкенд не запрашивается (provider-gate не нужен).
    PipelineResult result = pipeline.run(RunRequest{}, idx);
    EXPECT(result.semantics.has_value() && "builtin catalog: stdlib semantic run must produce a model");
    m_model = std::make_unique<SemanticModel>(std::move(*result.semantics));
    if (m_ctx->macro() != nullptr) {
        for (const std::string& name : m_ctx->macro()->MacroNames()) {
            m_dslMacros.insert(name);
        }
    }
}

BuiltinCatalog::~BuiltinCatalog() = default;

const BuiltinCatalog& BuiltinCatalog::instance() {
    static const BuiltinCatalog inst;
    return inst;
}

std::vector<std::string> BuiltinCatalog::typeNames() const {
    // Имена — проекция ядра (владелец `types`); члены вычисляются из прогона (`.src`).
    const std::vector<std::string_view> names = TypeSystem::builtinCore().typeNames();
    return std::vector<std::string>(names.begin(), names.end());
}

bool BuiltinCatalog::isBuiltinTypeName(std::string_view name) const {
    return TypeSystem::builtinCore().containsType(name);
}

std::vector<std::pair<std::string, bool>> BuiltinCatalog::membersOf(std::string_view typeName) const {
    std::vector<std::pair<std::string, bool>> members;
    EXPECT(m_model != nullptr && "builtin catalog: model is built in the constructor");
    const TypeSystem& types = m_model->typeSystem();
    const std::optional<TypeId> id = types.read().findType(typeName);
    if (!id.has_value()) {
        return members;
    }
    for (const MethodKey& key : types.read().methods().memberKeysOf(*id)) {
        members.emplace_back(key.name, true);
    }
    return members;
}

std::vector<std::string> BuiltinCatalog::predefMacros() {
    return syntax::PredefMacroResolver::predefMacroNames();
}

std::vector<std::string> BuiltinCatalog::reflectBuiltins() {
    return reflect::reflectBuiltinNames();
}

} // namespace trust
