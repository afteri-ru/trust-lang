#pragma once

// ЕДИНСТВЕННЫЙ маппинг нейтральных диагностических ключей таблицы `RefType × операция`
// (`types/type/ref_operation.hpp`) на `semantic::ErrorId`. Второй таблицы «ключ → ErrorId» нет.

#include "semantic/diag.hpp"
#include "types/type/ref_operation.hpp"

namespace trust::semantic {

[[nodiscard]] inline ErrorId errorIdOf(RefOpDiagnostic diagnostic) {
    switch (diagnostic) {
    case RefOpDiagnostic::kNone:
        break;
    case RefOpDiagnostic::kNotApplicable:
        FAULT("RefOpDiagnostic::kNotApplicable has no diagnostic: the operation does not apply to this RefType");
    case RefOpDiagnostic::kWriteNotAllowed:
        return ErrorId::SemanticCannotWrite;
    case RefOpDiagnostic::kDerefNotReference:
        return ErrorId::SemanticOperatorDereference;
    case RefOpDiagnostic::kCopyRefToValue:
        return ErrorId::SemanticCannotCopy;
    case RefOpDiagnostic::kCopyUnique:
        return ErrorId::SemanticCannotCopyAn;
    case RefOpDiagnostic::kBindMutableRefToConst:
        return ErrorId::SemanticCannotTake;
    case RefOpDiagnostic::kWeakFromValue:
        return ErrorId::SemanticCannotInitializeWeak;
    case RefOpDiagnostic::kWeakFromShared:
        return ErrorId::SemanticWeakFromShared;
    case RefOpDiagnostic::kWeakRequiresShared:
        return ErrorId::SemanticWeakRequiresShared;
    case RefOpDiagnostic::kWeakToShared:
        return ErrorId::SemanticWeakToShared;
    case RefOpDiagnostic::kMixNativeSmart:
        return ErrorId::SemanticCannotMixNative;
    case RefOpDiagnostic::kOwnershipMismatch:
        return ErrorId::SemanticReferenceOwnership;
    case RefOpDiagnostic::kLockMismatch:
        return ErrorId::SemanticLockMismatch;
    case RefOpDiagnostic::kPointeeMismatch:
        return ErrorId::SemanticReferencePointee;
    case RefOpDiagnostic::kNativeRefDeref:
        return ErrorId::SemanticNativeRefDeref;
    case RefOpDiagnostic::kReferenceMember:
        return ErrorId::SemanticReferenceMember;
    case RefOpDiagnostic::kPromoteRequiresUnique:
        return ErrorId::SemanticPromoteRequiresUnique;
    case RefOpDiagnostic::kDemoteRequiresShared:
        return ErrorId::SemanticDemoteRequiresShared;
    case RefOpDiagnostic::kMatchBindUnsupported:
        return ErrorId::SemanticMatchBindingUnsupported;
    }
    FAULT("no semantic ErrorId for RefOpDiagnostic {}", static_cast<int>(diagnostic));
}

} // namespace trust::semantic
