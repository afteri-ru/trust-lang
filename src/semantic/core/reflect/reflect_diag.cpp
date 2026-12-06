#include "semantic/core/reflect/reflect_diag.hpp"

#include "diag/diag.hpp"
#include "diag/severity.hpp"
#include "location/module_name.hpp"
#include "semantic/core/pass.hpp"

#include <string>
#include <utility>

namespace trust::reflect_internal {

std::string builtinDiagLabel(reflect::ReflectId id) {
    return "compiler builtin '" + std::string(reflect::reflectName(id)) + "'";
}

std::string builtinDiagPrefix(reflect::ReflectId id) {
    return builtinDiagLabel(id) + " ";
}

std::string quotedBuiltinName(reflect::ReflectId id) {
    return "'" + std::string(reflect::reflectName(id)) + "'";
}

ReflectExpandResult fail(AnalysisContext& actx, AstNodePtr& node, semantic::DiagId id, std::string message) {
    const MapperRange range = node ? node->range() : MapperRange{};
    actx.ctx().diag().report(Severity::Error, range, id, "{}", message);
    node = std::make_shared<ErrorExpr>(std::move(node));
    return ReflectExpandResult::kFailed;
}

ReflectExpandResult failSilent(AstNodePtr& node) {
    node = std::make_shared<ErrorExpr>(std::move(node));
    return ReflectExpandResult::kFailed;
}

} // namespace trust::reflect_internal
