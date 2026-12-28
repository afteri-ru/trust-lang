#include "semantic/core/type_check_planner.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "types/group.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_system.hpp"

#include <format>
#include <string>

namespace trust {

namespace {

TypeId canonicalType(const TypeReadModel& reg, TypeId type) {
    return type == INVALID_TYPE_ID ? INVALID_TYPE_ID : reg.store().desugaredTypeId(type);
}

bool isNominalRuntimeCandidate(const TypeReadModel& reg, TypeId type) {
    return isAnyType(type, reg) || reg.store().isRecordType(canonicalType(reg, type));
}

void reportRuntimeWarning(AnalysisContext& actx, const TypeCheckRequest& request, std::string_view suffix = {}) {
    const MapperRange range = request.warningRange.isInvalid() ? request.range : request.warningRange;
    if (suffix.empty()) {
        actx.ctx().report(range, semantic::DiagId::DynamicTypeCheck,
                          "type-check operator '{}' is evaluated at runtime (dynamic type information is used); silence with -Wdynamic-type-check=ignore",
                          request.operatorSpelling);
    } else {
        actx.ctx().report(range, semantic::DiagId::DynamicTypeCheck,
                          "type-check operator '{}' is evaluated at runtime ({}); silence with -Wdynamic-type-check=ignore", request.operatorSpelling, suffix);
    }
}

} // namespace

TypeCheckDecision planTypeCheck(AnalysisContext& actx, const TypeCheckRequest& request) {
    const TypeReadModel& reg = actx.ctx().readTypes();
    const auto& opts = actx.ctx().opts();
    const auto fail = [&](std::string message) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError2, request.range, std::move(message));
        return TypeCheckDecision{{}, true};
    };
    // Структурная проверка (`~~`/`~~~`) невыразима в рантайме: `detail` различает полиморфный и
    // стёртый кандидат (полевых рантайм-метаданных нет).
    const auto failStructuralRuntime = [&](std::string_view detail) {
        return fail(std::format("structural type check '{}' is compile-time only: the static type '{}' {} and runtime field metadata is not available",
                                request.operatorSpelling, reg.printer().typeNameOf(request.candidate), detail));
    };

    if (request.form == TypeCheckPatternForm::kRuntimeName) {
        const TypeRelation relation = request.relation;
        if (!opts.isEnabled(semantic::FlagKind::Reflection)) {
            return fail("type name from a runtime variable requires -freflection (opt-in runtime name index)");
        }
        if (!(relation == TypeRelation::kNominal || isInterfaceRelation(relation))) {
            return fail("type name from a runtime variable is not supported for structural checks ('~~'/'~~~' are compile-time only)");
        }
        if (!opts.isEnabled(semantic::FlagKind::RuntimeTypeInfo) || (isInterfaceRelation(relation) && !opts.isEnabled(semantic::FlagKind::MethodTables))) {
            return fail("type name from a runtime variable requires runtime type information (and method tables for interfaces)");
        }
        if (!isNominalRuntimeCandidate(reg, request.candidate)) {
            return fail(std::format("type name from a runtime variable requires a nominal trust type or :Any on the left; type '{}' is native/unsupported",
                                    reg.printer().typeNameOf(request.candidate)));
        }
        const TypeCheckPlan plan = TypeCheckPlan::runtimeName(isInterfaceRelation(relation), relation == TypeRelation::kIfaceStrict);
        reportRuntimeWarning(actx, request, "runtime type name");
        return TypeCheckDecision{plan, false};
    }

    if (request.candidate == INVALID_TYPE_ID) {
        return fail(std::format("type check '{}': the declared type of the operand is not known", request.operatorSpelling));
    }

    const bool fields = isFieldsRelation(request.relation);
    const bool interface = isInterfaceRelation(request.relation);

    if (request.form == TypeCheckPatternForm::kLiteralMembers) {
        const bool emptySample = request.literalRequirements.empty();
        // Непустой список членов — только полевая семья; пустой `(,)` — полевая и интерфейсная.
        // Номинальный `~` литерал не принимает (образец — имя типа).
        if (!fields && !(interface && emptySample)) {
            return fail(
                std::format("operator '{}' requires a type name on the right; a member-list pattern is allowed only for '~~'/'~~~'", request.operatorSpelling));
        }
        if (isAnyType(request.candidate, reg) && !emptySample) {
            return failStructuralRuntime("is type-erased");
        }
        const TypeRelationCheck check = evaluateTypeRelationWithRequirements(reg, request.candidate, request.literalRequirements, request.relation,
                                                                             "the pattern of '" + std::string(request.operatorSpelling) + "'", nullptr);
        if (check.dynamicTypePossible && !emptySample) {
            return failStructuralRuntime("may have a dynamic type");
        }
        return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
    }

    if (request.pattern == INVALID_TYPE_ID) {
        return fail(std::format("type check '{}': the pattern type is not resolved", request.operatorSpelling));
    }
    const TypeId pattern = canonicalType(reg, request.pattern);
    if (interface && !reg.store().isRecordType(pattern) && !reg.store().isNativeClassType(pattern)) {
        return fail(std::format("interface check '{}' requires a class/record sample on the right, got '{}'", request.operatorSpelling,
                                reg.printer().typeNameOf(pattern)));
    }
    // `:Any` как образец номинальной проверки — универсальный catch-all (любое значение статического
    // типа, кроме самого `:Any`: для `:Any`-scrutinee ниже остаётся «значение присутствует»).
    if (request.relation == TypeRelation::kNominal && isAnyType(pattern, reg) && !isAnyType(request.candidate, reg)) {
        return TypeCheckDecision{TypeCheckPlan::folded(true), false};
    }

    const bool erasedCandidate = isAnyType(request.candidate, reg);
    TypeRelationCheck check = evaluateTypeRelation(reg, request.candidate, pattern, request.relation, nullptr);
    // Набор-значение (variant): `~` проверяет АЛЬТЕРНАТИВУ по индексу — рантайм БЕЗ RTTI (флаг
    // -fno-runtime-type-info к нему не относится; предупреждение -Wdynamic-type-check не выдаётся,
    // разбор sum-типа — обычная операция).
    if (isTypeSetType(request.candidate, reg)) {
        if (!check.runtimeMayDiffer) {
            return TypeCheckDecision{TypeCheckPlan::folded(false), false}; // образец не альтернатива
        }
        return TypeCheckDecision{TypeCheckPlan::runtimeNominalVariantAlternative(pattern), false};
    }
    if (fields) {
        // Пустой образец «нет полей» допустим: результат — естественная свёртка (`~~` → true;
        // `~~~` → true тогда и только тогда, когда у кандидата полей нет).
        if (check.patternRequirementsEmpty) {
            return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
        }
        if (erasedCandidate) {
            return failStructuralRuntime("is type-erased");
        }
        if (check.dynamicTypePossible) {
            return failStructuralRuntime("may have a dynamic type");
        }
        return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
    }
    if (erasedCandidate) {
        // `Any` не является статическим типом-кандидатом: проверка всегда рантайм.
        check.holds = false;
        check.dynamicTypePossible = true;
        check.runtimeMayDiffer = request.relation == TypeRelation::kNominal;
    }

    if (interface) {
        // Пустой интерфейсный образец «методов нет» допустим: результат — естественная свёртка
        // (`<~` → true; `<~~` → true тогда и только тогда, когда публичных методов нет).
        if (check.patternRequirementsEmpty) {
            return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
        }
        if (check.dynamicTypePossible && !check.holds) {
            if (!isNominalRuntimeCandidate(reg, request.candidate)) {
                return fail(std::format("runtime interface check '{}' requires a nominal trust type with generated metadata; type '{}' is native/unsupported",
                                        request.operatorSpelling, reg.printer().typeNameOf(request.candidate)));
            }
            if (!reg.store().isRecordType(pattern)) {
                return fail(
                    std::format("runtime interface check '{}' requires a nominal trust sample with generated metadata; sample '{}' is native/unsupported",
                                request.operatorSpelling, reg.printer().typeNameOf(pattern)));
            }
            if (!opts.isEnabled(semantic::FlagKind::MethodTables)) {
                return fail(std::format("runtime method tables are disabled (-fno-method-tables); dynamic interface check '{}' is not available",
                                        request.operatorSpelling));
            }
            if (!opts.isEnabled(semantic::FlagKind::RuntimeTypeInfo)) {
                return fail(std::format("runtime type information is disabled (-fno-runtime-type-info); dynamic interface check '{}' is not available",
                                        request.operatorSpelling));
            }
            const TypeCheckPlan plan = TypeCheckPlan::runtimeInterface(pattern, request.relation == TypeRelation::kIfaceStrict);
            reportRuntimeWarning(actx, request);
            return TypeCheckDecision{plan, false};
        }
        return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
    }

    if (check.runtimeMayDiffer) {
        if (!opts.isEnabled(semantic::FlagKind::RuntimeTypeInfo)) {
            return fail(std::format("runtime type information is disabled (-fno-runtime-type-info); dynamic type check '{}' is not available",
                                    request.operatorSpelling));
        }
        if (isAnyType(request.candidate, reg)) {
            if (isAnyType(pattern, reg)) {
                const TypeCheckPlan plan = TypeCheckPlan::runtimeNominalAnyPresent(pattern);
                reportRuntimeWarning(actx, request, "dynamic Any type");
                return TypeCheckDecision{plan, false};
            }
            if (reg.store().isRecordType(pattern)) {
                const TypeCheckPlan plan = TypeCheckPlan::runtimeNominalAnyDescriptor(pattern);
                reportRuntimeWarning(actx, request, "dynamic Any type");
                return TypeCheckDecision{plan, false};
            }
            // «Нет рантайм-дескриптора» — ТОЛЬКО класс-подобные и ПОЛЬЗОВАТЕЛЬСКИЕ нативные шаблоны.
            // Встроенные производные типы (строки: Group+Data = семейство) дескриптор ИМЕЮТ —
            // `~ :std::string` идёт exact-путём `runtimeNominalAnyExact`.
            if (isClassLikeGroup(typeGroupOf(pattern)) || (reg.store().isNativeTemplateType(pattern) && !isBuiltinDerivedType(pattern, reg))) {
                return fail(std::format(
                    "runtime nominal check '{}' on a type-erased value requires a runtime descriptor for sample '{}'; the sample is native/unsupported",
                    request.operatorSpelling, reg.printer().typeNameOf(pattern)));
            }
            const TypeCheckPlan plan = TypeCheckPlan::runtimeNominalAnyExact(pattern);
            reportRuntimeWarning(actx, request, "dynamic Any type");
            return TypeCheckDecision{plan, false};
        }
        TypeCheckPlan plan = TypeCheckPlan::runtimeNominal(pattern);
        const RefOwnership sourceOwnership = request.sourceRef.has_value() ? refOwnershipOf(*request.sourceRef) : RefOwnership::kValue;
        // Синхронизированная (guarded) ссылка не имеет C++-представления `std::shared_ptr` для
        // динамической проверки (`dynamic_pointer_cast`) — fail-closed ДО кодогена (единое правило с кастом).
        if (sourceOwnership == RefOwnership::kShared && request.sourceGuarded) {
            return fail(std::format("runtime type check '{}' is not supported for a synchronized (guarded) reference", request.operatorSpelling));
        }
        if (sourceOwnership == RefOwnership::kRawPtr) {
            plan = TypeCheckPlan::runtimeNominalPtr(pattern);
        } else if (sourceOwnership == RefOwnership::kShared) {
            plan = TypeCheckPlan::runtimeNominalShared(pattern);
            plan.patternConst = request.sourcePointeeConst;
        }
        reportRuntimeWarning(actx, request);
        return TypeCheckDecision{plan, false};
    }

    return TypeCheckDecision{TypeCheckPlan::folded(check.holds), false};
}

} // namespace trust