#pragma once

// Отображение материализованных семантикой lowering-фактов на нейтральный каталог операций
// представления (R63). Это ЕДИНСТВЕННОЕ место сопоставления фактов AST → `RepresentationOperation`;
// бэкенды не строят собственных перечней операций (R1).

#include "analysis/representation_operations.hpp"
#include "analysis/runtime_checks.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"

#include <optional>

namespace trust {

[[nodiscard]] inline RepresentationOperation representationOperationOf(RefTakeExpr::TakeLowering lowering) {
    switch (lowering) {
    case RefTakeExpr::TakeLowering::StaticUnique:
        return RepresentationOperation::DerefStaticUnique;
    case RefTakeExpr::TakeLowering::UniqueDirect:
        return RepresentationOperation::DerefUniqueChecked;
    case RefTakeExpr::TakeLowering::SharedLocked:
        return RepresentationOperation::DerefSharedLocked;
    case RefTakeExpr::TakeLowering::WeakUpgrade:
        return RepresentationOperation::DerefWeakUpgrade;
    case RefTakeExpr::TakeLowering::ReferenceDirect:
        return RepresentationOperation::DerefReferenceDirect;
    case RefTakeExpr::TakeLowering::Direct:
        return RepresentationOperation::DerefPtrChecked;
    case RefTakeExpr::TakeLowering::OptionalUnwrap:
        return RepresentationOperation::DerefOptionalUnwrap;
    case RefTakeExpr::TakeLowering::UserOperator:
        return RepresentationOperation::DerefUserOperator;
    }
    FAULT("unknown RefTakeExpr::TakeLowering value {}", static_cast<int>(lowering));
}

[[nodiscard]] inline std::optional<RepresentationOperation> representationOperationOf(LogicalConversion conversion) {
    switch (conversion) {
    case LogicalConversion::None:
        return std::nullopt;
    case LogicalConversion::Identity:
    case LogicalConversion::NotZero:
        return RepresentationOperation::LogicalConversionNumeric;
    case LogicalConversion::NonEmpty:
        return RepresentationOperation::LogicalConversionString;
    case LogicalConversion::HasValue:
        return RepresentationOperation::LogicalConversionOptional;
    case LogicalConversion::RuntimeAny:
        return RepresentationOperation::LogicalConversionAny;
    case LogicalConversion::UserConversion:
        return RepresentationOperation::LogicalConversionUser;
    }
    FAULT("unknown LogicalConversion value {}", static_cast<int>(conversion));
}

[[nodiscard]] inline std::optional<RepresentationOperation> representationOperationOf(RuntimeCheckKind check) {
    switch (check) {
    case RuntimeCheckKind::kNone:
        return std::nullopt;
    case RuntimeCheckKind::kIntOverflow:
        return RepresentationOperation::CheckedArithmeticOverflow;
    case RuntimeCheckKind::kDivZero:
        return RepresentationOperation::CheckedDivZero;
    case RuntimeCheckKind::kDerefNull:
        return RepresentationOperation::DerefPtrChecked;
    }
    FAULT("unknown RuntimeCheckKind value {}", static_cast<int>(check));
}

/// Операция представления, которую несёт узел AST (по материализованным семантикой фактам).
/// `nullopt` — узел не является операцией представления/понижения (или её lowering не материализован).
[[nodiscard]] inline std::optional<RepresentationOperation> representationOperationOf(const AstNodeBase& node) {
    if (node.is<RefTakeExpr>()) {
        return representationOperationOf(node.as<RefTakeExpr>()->m_lowering);
    }
    if (node.is<RefMakeExpr>()) {
        const RefMakeExpr& make = *node.as<RefMakeExpr>();
        switch (make.m_lowering) {
        case RefMakeExpr::MakeLowering::kWeak:
            return RepresentationOperation::RefMakeWeak;
        case RefMakeExpr::MakeLowering::kDependent:
            return RepresentationOperation::RefMakeDependent;
        case RefMakeExpr::MakeLowering::kFunctionPointer:
        case RefMakeExpr::MakeLowering::kUnset:
            return std::nullopt;
        }
        FAULT("unknown RefMakeExpr::MakeLowering value {}", static_cast<int>(make.m_lowering));
    }
    if (node.is<Binary>()) {
        const Binary& binary = *node.as<Binary>();
        if (const auto conv = representationOperationOf(binary.m_logicalConversion)) {
            return conv;
        }
        if (const auto check = representationOperationOf(runtimeCheckOf(binary))) {
            return check;
        }
    }
    return std::nullopt;
}

} // namespace trust
