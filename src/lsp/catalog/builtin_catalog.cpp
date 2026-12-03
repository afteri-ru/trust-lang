#include "lsp/catalog/builtin_catalog.h"

#include "pipeline/pipeline.hpp" // единственная реализация загрузки DSL (фасад pipeline, R33)
#include "session/context.hpp"
#include "syntax/macro.h"
#include "syntax/predef_macro.hpp"
#include "types/reflect.hpp"
#include "types/type_system.hpp"
#include "utils/error.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

BuiltinCatalog::BuiltinCatalog() {
    Context ctx(".");
    const PipelineOpts opts;
    loadDslMacros(ctx, opts);
    const std::shared_ptr<Macro> macro = ctx.macro();
    EXPECT(macro != nullptr && "builtin catalog: DSL loading must install the macro processor");
    for (const std::string& name : macro->MacroNames()) {
        m_dslMacros.insert(name);
    }
}

const BuiltinCatalog& BuiltinCatalog::instance() {
    static const BuiltinCatalog inst;
    return inst;
}

std::vector<std::string> BuiltinCatalog::typeNames() {
    // Имена — проекция ядра (владелец `types`); дескрипторы каталог не читает (§4/R49).
    const std::vector<std::string_view> names = TypeSystem::builtinCore().typeNames();
    return std::vector<std::string>(names.begin(), names.end());
}

bool BuiltinCatalog::isBuiltinTypeName(std::string_view name) {
    return TypeSystem::builtinCore().containsType(name);
}

std::vector<std::pair<std::string, bool>> BuiltinCatalog::membersOf(std::string_view typeName) {
    return TypeSystem::builtinCore().membersOf(typeName);
}

std::vector<std::string> BuiltinCatalog::predefMacros() {
    return syntax::PredefMacroResolver::predefMacroNames();
}

std::vector<std::string> BuiltinCatalog::reflectBuiltins() {
    return reflect::reflectBuiltinNames();
}

} // namespace trust
