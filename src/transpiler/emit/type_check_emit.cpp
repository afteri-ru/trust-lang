#include "transpiler/transpiler.hpp"
#include "transpiler/emit/diag.hpp"
#include "transpiler/emit/emit_common.hpp"

#include <optional>
#include <string>

namespace trust {

void CppTranspiler::emitTypeCheckPlan(MapperRange range, const TypeCheckPlan& plan, const std::function<void(std::string_view)>& append,
                                      const std::function<void()>& emitScrutinee, const std::function<void()>& emitNameOperand) {
    switch (plan.kind) {
    case TypeCheckKind::kUnclassified:
        FAULT("type-check plan is not classified");
    case TypeCheckKind::kFolded:
        append(plan.value ? "true" : "false");
        return;
    case TypeCheckKind::kRuntimeName:
        m_includes.recordRequiredInclude("@trust/type_info.hpp");
        append(plan.interface ? "trust::interfaceMatchesByName(" : "trust::nominalMatches(");
        emitScrutinee();
        append(", ");
        emitNameOperand();
        if (plan.interface) {
            append(plan.strict ? ", true)" : ", false)");
        } else {
            append(")");
        }
        return;
    case TypeCheckKind::kRuntimeInterface: {
        const TypeId pattern = m_names.toRuntimeType(QualType::fromTypeId(plan.pattern)).getTypeId();
        m_includes.recordRequiredInclude("@trust/type_info.hpp");
        append("trust::interfaceMatches(");
        emitScrutinee();
        append(", " + runtimeTypeIdLiteral(pattern) + ", " + std::string(plan.strict ? "true" : "false") + ")");
        return;
    }
    case TypeCheckKind::kRuntimeNominal:
        break;
    }
    switch (plan.nominal) {
    case NominalRuntimeMode::kNone:
        FAULT("runtime nominal type-check plan has no strategy");
    case NominalRuntimeMode::kDynamicCast: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a runtime type-check pattern");
            return;
        }
        m_includes.recordRequiredInclude("@stdlib/type_match.hpp");
        append("trust::typeMatches<" + *cpp + ">(");
        emitScrutinee();
        append(")");
        return;
    }
    case NominalRuntimeMode::kDynamicPtr: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a runtime pointer type-check pattern");
            return;
        }
        m_includes.recordRequiredInclude("@stdlib/type_match.hpp");
        append("trust::pointerTypeMatches<" + *cpp + ">(");
        emitScrutinee();
        append(")");
        return;
    }
    case NominalRuntimeMode::kDynamicShared: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a runtime shared type-check pattern");
            return;
        }
        m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        const std::string targetCpp = plan.patternConst ? "const " + *cpp : *cpp;
        append("(trust::shared_downcast<" + targetCpp + ">(");
        emitScrutinee();
        append(") != nullptr)");
        return;
    }
    case NominalRuntimeMode::kAnyExact: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a runtime type-check pattern");
            return;
        }
        // Цель передаётся и trust-идентичностью: у носителя с ТОЧНЫМ тегом `~` идёт по нему
        // (подтип trust-типа, без RTTI); C++-имя нужно только для стёртого тега (динамический typeid).
        const TypeId pattern = m_names.toRuntimeType(QualType::fromTypeId(plan.pattern)).getTypeId();
        m_includes.recordRequiredInclude("@trust/type_info.hpp");
        append("trust::anyTypeMatches<" + *cpp + ">(");
        emitScrutinee();
        append(", " + runtimeTypeIdLiteral(pattern) + ")");
        return;
    }
    case NominalRuntimeMode::kAnyDescriptor: {
        const TypeId pattern = m_names.toRuntimeType(QualType::fromTypeId(plan.pattern)).getTypeId();
        m_includes.recordRequiredInclude("@trust/type_info.hpp");
        append("trust::nominalMatches(");
        emitScrutinee();
        append(", " + runtimeTypeIdLiteral(pattern) + ")");
        return;
    }
    case NominalRuntimeMode::kAnyPresent:
        // Носитель `:Any` (trust::Any): «значение присутствует» — метод носителя.
        append("(");
        emitScrutinee();
        append(").hasValue()");
        return;
    case NominalRuntimeMode::kVariantAlternative: {
        // Набор-значение: проверка АЛЬТЕРНАТИВЫ по индексу `std::variant` — без RTTI.
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a variant type-check alternative");
            return;
        }
        m_includes.recordRequiredInclude("#include <variant>");
        append("std::holds_alternative<" + *cpp + ">(");
        emitScrutinee();
        append(")");
        return;
    }
    case NominalRuntimeMode::kVariantMemberIndex: {
        // Значение-вариант `:Variant`: сравнение ИНДЕКСА активной альтернативы (без RTTI).
        m_includes.recordRequiredInclude("@trust/variant.hpp");
        append("(");
        emitScrutinee();
        append(").value.index() == " + std::to_string(plan.variantIndex));
        return;
    }
    }
}

void CppTranspiler::emitTypeCheckPlanBinding(MapperRange range, const TypeCheckPlan& plan, MatchNarrowForm form, bool bindingConst, std::string_view ptrName,
                                             const std::function<void(std::string_view)>& append, const std::function<void()>& emitScrutinee) {
    (void)range;
    const char* cv = bindingConst ? "const " : "";
    switch (form) {
    case MatchNarrowForm::kNone:
        FAULT("bound match branch requires a narrowing form");
    case MatchNarrowForm::kStaticRef:
        // Статический ответ (kFolded=true): отдельной проверки нет, биндинг — ссылка на scrutee.
        append("true");
        return;
    case MatchNarrowForm::kDynamicRef: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a match binding pattern");
            return;
        }
        append(std::string(cv) + *cpp + "* " + std::string(ptrName) + " = dynamic_cast<" + cv + *cpp + "*>(&");
        emitScrutinee();
        append(")");
        return;
    }
    case MatchNarrowForm::kVariantGetIf: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a variant match binding pattern");
            return;
        }
        m_includes.recordRequiredInclude("#include <variant>");
        append(std::string(cv) + *cpp + "* " + std::string(ptrName) + " = std::get_if<" + *cpp + ">(&");
        emitScrutinee();
        append(")");
        return;
    }
    case MatchNarrowForm::kStaticPtrRef:
        emitScrutinee();
        append(" != nullptr");
        return;
    case MatchNarrowForm::kDynamicPtrRef: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a pointer match binding pattern");
            return;
        }
        append(std::string(cv) + *cpp + "* " + std::string(ptrName) + " = dynamic_cast<" + cv + *cpp + "*>(");
        emitScrutinee();
        append(")");
        return;
    }
    case MatchNarrowForm::kStaticShared:
        append("static_cast<bool>(");
        emitScrutinee();
        append(")");
        return;
    case MatchNarrowForm::kDynamicShared: {
        const std::optional<std::string> cpp = m_names.emitTypeName(plan.pattern);
        if (!cpp.has_value()) {
            FAULT("unable to generate C++ type for a shared match binding pattern");
            return;
        }
        m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        const std::string targetCpp = plan.patternConst ? "const " + *cpp : *cpp;
        const std::string ownerCpp = m_names.refWrapperName(RefType::kShared, targetCpp);
        append(ownerCpp + " " + std::string(ptrName) + " = trust::shared_downcast<" + targetCpp + ">(");
        emitScrutinee();
        append(")");
        return;
    }
    }
    FAULT("unknown match narrowing form {}", static_cast<int>(form));
}

} // namespace trust