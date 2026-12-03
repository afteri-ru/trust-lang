#include "optimize/analysis/signature.hpp"

#include "ast/ast_nodes.hpp"
#include "semantic/semantic_model.hpp"
#include "types/type_system.hpp"

namespace trust::optimize {

const FunctionTypeData* declaredSignatureOf(const SemanticModel& model, const FuncDecl& fn) {
    const TypeId id = model.functionSignatureOf(fn);
    if (id == INVALID_TYPE_ID) {
        return nullptr;
    }
    const TypeReadModel& reg = model.typeSystem().read();
    return reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(id));
}

bool isUntypedPosition(TypeId paramType) noexcept {
    // В каноническом `FunctionTypeData` нетипизированный параметр кодируется `INVALID_TYPE_ID`
    // (типа нет), а не `Any`: аннотация `:Any` — ЯЗЫКОВОЙ тип и де-эрэйзу не подлежит.
    return paramType == INVALID_TYPE_ID;
}

} // namespace trust::optimize