// Разрешение объявленных (пользовательских) операторов (см. operator_resolve.hpp).
#include "types/type_read.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/overload_call.hpp"
#include "symbols/symbol_table.hpp"
#include "diag/diag.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include <algorithm>
#include <string>
#include <vector>

namespace trust::semantic {

namespace {

// Тексты диагностики строятся по ОПЕРАНДАМ (без dummy-параметра postfix) и различают
// один и два операнда - объявленные семейства операторов унарные и бинарные.
void reportNoMatch(AnalysisContext& actx, TypeSystem& reg, std::string_view symbol, std::span<const TypeId> operands, MapperRange range) {
    EXPECT(operands.size() <= 2 && "resolveUserOperator: no-match diagnostic supports one or two operands");
    if (operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNo, range, symbol, reg.read().printer().typeNameOf(operands.front()));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatching, range, symbol, reg.read().printer().typeNameOf(operands[0]),
                                  reg.read().printer().typeNameOf(operands[1]));
}

// Несравнимые лучшие кандидаты: конфликт ФОРМ (member и free одновременно) - особая
// формулировка; конфликт внутри одной формы - общая (амбигуа перегрузок объявления).
void reportAmbiguous(AnalysisContext& actx, TypeSystem& reg, std::string_view symbol, TypeId receiver, const std::vector<OverloadCandidate>& candidates,
                     const OverloadResolution& resolution, std::span<const TypeId> operands, MapperRange range) {
    const auto ambiguousSig = [&resolution](TypeId sig) {
        return std::find(resolution.ambiguous.begin(), resolution.ambiguous.end(), getUnqualifiedType(sig)) != resolution.ambiguous.end();
    };
    bool memberAmbiguous = false;
    bool freeAmbiguous = false;
    for (const OverloadCandidate& cand : candidates) {
        if (!ambiguousSig(cand.declaredSig)) {
            continue;
        }
        (cand.objectOwner != INVALID_TYPE_ID ? memberAmbiguous : freeAmbiguous) = true;
    }
    if (memberAmbiguous && freeAmbiguous) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIs, range, symbol, reg.read().printer().typeNameOf(receiver));
        return;
    }
    EXPECT(operands.size() <= 2 && "resolveUserOperator: ambiguous diagnostic supports one or two operands");
    if (operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguous, range, symbol, reg.read().printer().typeNameOf(operands.front()));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguousFor, range, symbol, reg.read().printer().typeNameOf(operands[0]),
                                  reg.read().printer().typeNameOf(operands[1]));
}

} // namespace

bool isUserOperatorType(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    // Типовой параметр с границей-классом: операторы ищутся от имени границы (как члены в теле).
    const TypeId canonical = reg.store().desugaredTypeId(boundViewOf(reg, type));
    // Пользовательский операторный тип — record / нативный класс / нативный ШАБЛОН, объявленный
    // пользователем. Встроенные ПРОИЗВОДНЫЕ типы (строки `Str<Elem>`, контейнеры) сюда НЕ входят:
    // их операторы/рантайм-дескриптор — ЯЗЫКОВЫЕ (встроенный примитив), а не объявление пользователя.
    return canonical != INVALID_TYPE_ID && (reg.store().isRecordType(canonical) || reg.store().isNativeClassType(canonical) ||
                                            (reg.store().isNativeTemplateType(canonical) && !isBuiltinDerivedType(canonical, reg)));
}

std::optional<ResolvedUserOperator> resolveUserOperator(AnalysisContext& actx, std::string_view symbol, op::Arity arity, std::span<const TypeId> operands,
                                                        bool postfix, MapperRange range, const CallFailureText* failure, std::string_view what) {
    EXPECT(!operands.empty() && "resolveUserOperator: at least one operand is required");
    TypeSystem& reg = actx.registry();
    // Системное имя по СИМВОЛУ И АРНОСТИ: различает совпадающие по глифу операторы (`*` mul/deref,
    // `-` sub/neg). Вариадические `[]`/`()` несут арность явно (передаёт вызывающий).
    const std::string_view fname = op::functionNameOfSymbolOfArity(symbol, arity);
    if (fname.empty()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsNot, range, symbol);
        return std::nullopt;
    }
    const TypeId receiver = reg.read().store().desugaredTypeId(boundViewOf(reg.read(), operands.front()));
    std::optional<::trust::MethodRef> member;
    if (receiver != INVALID_TYPE_ID) {
        member = reg.read().methods().findMethodInfo(receiver, fname);
    }
    // Пользовательским может быть ЛЮБОЙ операнд: свободный оператор ищется по всем типам
    // аргументов (`5 == p` законен). Member-only формы (`[]`/`()`) достаточно наличия метода у
    // получателя: builtin-контейнеры (Array/Str/Tensor) не являются user-operator-типами, но
    // объявляют оператор через интерфейс ядра и идут ТЕМ ЖЕ путём.
    bool anyUserType = false;
    for (const TypeId t : operands) {
        if (isUserOperatorType(reg, t)) {
            anyUserType = true;
            break;
        }
    }
    if (!anyUserType && !member.has_value()) {
        return std::nullopt; // built-in/numeric path решает вызывающий
    }
    // Свободный оператор - из таблицы символов: member-операторы в скоуп не попадают. Формы,
    // запрещающие free-объявление (`[]`/`()`/`++`/`--`), свободную форму не ищут.
    const op::OperatorInfo* info = op::findByFunctionName(fname);
    const Symbol* freeSym = (info != nullptr && info->allowFree) ? actx.symbols().resolve(fname) : nullptr;
    // Member-only формы (`[]`/`()`/`++`/`--`): free-конкурента нет, поэтому неявный объект НЕ
    // ранжируется как позиция - объявленные параметры выровнены с аргументами[0..] (позиционная
    // модель `resolveCallablePositional`), а не с `arguments[1..]`. У свободных/бинарных форм
    // объект ранжируется отдельным компонентом `arguments[0]` (C++ [over.match.oper]).
    const bool memberOnly = (info != nullptr && info->allowMember && !info->allowFree);

    // ОДИН набор кандидатов: member+free формы кладут получателя первым (`arguments[0]`), free-форма
    // — все операнды; member-only — позиционно (объект вне аргументов, см. выше). Плюс dummy-параметр
    // postfix `Int32`. Амбигуа/отсутствие кандидатов — результат ранжирования.
    std::vector<TypeId> args(operands.begin(), operands.end());
    if (postfix) {
        args.push_back(reg.read().getType(type::Int32));
    }
    // Операнд типового параметра ранжируется ВИДОМ его границы (тело видит операторы головного типа
    // границы); выбранная сигнатура и кодоген остаются на самом параметре.
    std::vector<TypeId> rankArgs;
    rankArgs.reserve(args.size());
    for (const TypeId a : args) {
        rankArgs.push_back(boundViewOf(reg.read(), a));
    }
    std::vector<OverloadCandidate> candidates;
    std::vector<TypeId> candidateSigs;
    bool anyGeneric = false;
    if (member.has_value()) {
        const std::vector<TypeId> memberSigs = effectiveMethodSignatures(reg, receiver, *member);
        if (std::find(memberSigs.begin(), memberSigs.end(), INVALID_TYPE_ID) != memberSigs.end()) {
            if (failure != nullptr) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError9, range, failure->uninstantiable);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfNative, range, symbol, reg.read().printer().typeNameOf(receiver));
            }
            return std::nullopt;
        }
        // Владелец объявления — неявный объект member-формы; у структурного builtin владельца нет,
        // объект ранжируется против самого типа получателя.
        const TypeId owner = (member->owner != INVALID_TYPE_ID) ? member->owner : receiver;
        std::vector<TypeId> memberArgs(rankArgs);
        if (memberOnly && !memberArgs.empty()) {
            memberArgs.erase(memberArgs.begin());
        }
        for (const TypeId sig : memberSigs) {
            // Собственные типовые параметры оператора (generic-оператор): выбор требует унификации.
            // Параметры, фиксированные типом получателя (`Vector<T>`), уже связаны — не выводятся.
            const std::vector<TypeId> tparams = templateParamsNeedingDeduction(reg.read(), sig, receiver);
            anyGeneric = anyGeneric || !tparams.empty();
            candidateSigs.push_back(sig);
            if (memberOnly) {
                candidates.push_back(OverloadCandidate{sig, memberArgs, 0, !tparams.empty(), false});
            } else {
                candidates.push_back(OverloadCandidate{sig, rankArgs, 0, !tparams.empty(), false, owner});
            }
        }
    }
    if (freeSym != nullptr) {
        const std::vector<TypeId> sigs = overloadSignatures(*freeSym);
        for (const TypeId sig : sigs) {
            std::vector<TypeId> tparams;
            collectTemplateParams(reg.read(), sig, tparams);
            anyGeneric = anyGeneric || !tparams.empty();
            candidateSigs.push_back(sig);
            candidates.push_back(OverloadCandidate{sig, rankArgs, 0, !tparams.empty(), false});
        }
    }

    const OverloadResolution resolution = resolveCall({reg.read(), reg.interner()}, candidates);
    if (resolution.chosen == INVALID_TYPE_ID) {
        const std::string opWhat = what.empty() ? std::format("operator '{}'", symbol) : std::string(what);
        if (failure != nullptr) {
            // Форменные тексты `[]`/`()` — общий репортёр позиционного разрешения.
            reportPositionalFailure(actx, range, resolution, *failure, anyGeneric, opWhat, candidateSigs, {});
        } else if (!resolution.ambiguous.empty()) {
            reportAmbiguous(actx, reg, symbol, receiver, candidates, resolution, operands, range);
            reportOverloadCandidates(actx, range, candidateSigs, opWhat, resolution.ambiguous);
        } else if (resolution.failure == OverloadResolution::Failure::BoundViolation) {
            if (!resolution.failureDetail.empty()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNot, range, symbol, resolution.failureDetail);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoes, range, symbol);
            }
            reportOverloadCandidates(actx, range, candidateSigs, opWhat, resolution.ambiguous);
        } else if (resolution.failure == OverloadResolution::Failure::Unbound) {
            const std::string param =
                resolution.failedParam != INVALID_TYPE_ID ? std::string(reg.read().store().templateParamName(resolution.failedParam)) : std::string{};
            if (!param.empty()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplate, range, param, symbol);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameters, range, symbol);
            }
            reportOverloadCandidates(actx, range, candidateSigs, opWhat, resolution.ambiguous);
        } else if (resolution.failure == OverloadResolution::Failure::Conflict) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduce, range, symbol);
            reportOverloadCandidates(actx, range, candidateSigs, opWhat, resolution.ambiguous);
        } else {
            reportNoMatch(actx, reg, symbol, operands, range);
            reportOverloadCandidates(actx, range, candidateSigs, opWhat, resolution.ambiguous);
        }
        return std::nullopt;
    }
    const bool chosenMember = (candidates[resolution.chosenIndex].objectOwner != INVALID_TYPE_ID);
    const bool chosenFromMember = chosenMember || memberOnly;
    // Эффективная (инстанцированная) сигнатура: у generic-оператора параметры/возврат подставлены.
    const TypeId effective = (resolution.effectiveSig != INVALID_TYPE_ID) ? resolution.effectiveSig : resolution.chosen;
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(effective));
    EXPECT(fd != nullptr && "resolveUserOperator: declared operator signature must be a function type");
    ResolvedUserOperator out;
    out.returnType = fd->returnType;
    out.signature = getUnqualifiedType(effective);
    out.member = chosenFromMember;
    if (!chosenFromMember && freeSym != nullptr) {
        // Свободный оператор изолируется namespace'ом модуля объявления: у operator-функции
        // нет идентификатора для префикса.
        out.namespacePath = stableSymbolName(utils::namespacePathOf(freeSym->name));
        // Нативный свободный оператор (без trust-тела, над нативным типом): C++-символ задаёт сам
        // C++ — кодоген эмитит ИНФИКС (C++20 переписывает `!=`/`<`/… из `==`/`<=>`; явный вызов
        // `operator!=(…)` не существует).
        out.native = freeSym->decl != nullptr && freeSym->decl->is<FuncDecl>() && freeSym->decl->as<FuncDecl>()->isNativeImport();
    }
    return out;
}

} // namespace trust::semantic
