// Разрешение объявленных (пользовательских) операторов (см. operator_resolve.hpp).
#include "types/type_read.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "symbols/symbol_table.hpp"
#include "diag/diag.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace trust::semantic {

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
    const op::OperatorInfo* info = op::findByFunctionName(fname);
    const Symbol* freeSym = (info != nullptr && info->allowFree) ? actx.symbols().resolve(fname) : nullptr;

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
    // Member-форма: получатель — неявный объект (отдельный компонент ранжирования), объявленные
    // параметры — `rankArgs[1..]`; free-форма: получатель — параметр 0 сигнатуры (`rankArgs[0]`).
    std::vector<TypeId> memberDeclaredArgs;
    if (rankArgs.size() > 1) {
        memberDeclaredArgs.assign(rankArgs.begin() + 1, rankArgs.end());
    }
    const std::vector<TypeId> siteArgs(rankArgs);

    CallCandidateSet candidateSet;
    std::vector<const AstNodeBase*> declarationScopes;
    CallArgs memberArgs;
    memberArgs.args.reserve(memberDeclaredArgs.size());
    for (const TypeId declaredArg : memberDeclaredArgs) {
        memberArgs.args.push_back(CallArgSite{declaredArg, nullptr, INVALID_TYPE_ID});
    }
    if (member.has_value()) {
        appendBoundDeclarations(actx, *member, declarationScopes);
        const std::vector<TypeId> memberSigs = effectiveMethodSignatures(reg, receiver, *member);
        if (std::find(memberSigs.begin(), memberSigs.end(), INVALID_TYPE_ID) != memberSigs.end()) {
            if (failure != nullptr) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError9, range, failure->uninstantiable);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfNative, range, symbol, reg.read().printer().typeNameOf(receiver));
            }
            return std::nullopt;
        }
        const ImplicitObject implicitObject = methodImplicitObject(reg.read(), member->owner, receiver);
        const CallAxes operatorAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
        CallCandidateSet memberCandidates = methodCallCandidates(
            *member, memberSigs,
            [&](TypeId sig, std::size_t i) {
                return i < member->entries.size() &&
                       callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), sig, receiver, member->entries[i].decl);
            },
            /*args=*/&memberArgs, implicitObject, operatorAxes);
        for (CallCandidate& candidate : memberCandidates.entries) {
            candidateSet.entries.push_back(std::move(candidate));
        }
    }
    if (freeSym != nullptr) {
        appendBoundDeclarations(actx, *freeSym, declarationScopes);
        const std::vector<TypeId> sigs = overloadSignatures(actx.ctx().readTypes().callables(), *freeSym);
        CallCandidateSet freeCandidates = symbolCallCandidates(actx.ctx().readTypes().callables(), *freeSym, sigs, /*templateAware=*/false,
                                                               CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator});
        for (CallCandidate& candidate : freeCandidates.entries) {
            candidate.templateAware =
                callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), candidate.signature, INVALID_TYPE_ID, candidate.decl);
            candidateSet.entries.push_back(std::move(candidate));
        }
    }

    // R66: границы типовых параметров оператора проверяются в области ОБЪЯВЛЕНИЯ оператора
    // (definition-site); провайдер даёт лексически видимые свободные функции/расширения.
    BoundExtensionScope boundScope(actx, std::move(declarationScopes));
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const std::string opWhat = what.empty() ? std::format("operator '{}'", symbol) : std::string(what);
    OperatorFailureInfo opFailure{symbol, operands, receiver};
    CallSite site;
    site.range = range;
    site.what = opWhat;
    site.failureText = failure;
    site.operatorInfo = &opFailure;
    site.args = positionalCallArgs(std::span<const TypeId>(siteArgs));
    const CallOutcome out = resolveCallSite(actx, site, candidateSet.entries, boundFreeExtensions);
    if (!out.resolved()) {
        return std::nullopt;
    }
    const TypeId effective = out.effectiveSignature();
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(effective));
    EXPECT(fd != nullptr && "resolveUserOperator: declared operator signature must be a function type");
    ResolvedUserOperator resolved;
    resolved.returnType = fd->returnType;
    resolved.signature = getUnqualifiedType(effective);
    resolved.member = out.methodOwner != INVALID_TYPE_ID;
    resolved.decl = out.decl;
    resolved.methodOwner = resolved.member ? out.methodOwner : INVALID_TYPE_ID;
    EXPECT(resolved.decl.isValid() && "resolveUserOperator: chosen operator has no DeclId (R68)");
    return resolved;
}

DotOperatorResolution resolveDotOperator(AnalysisContext& actx, TypeId receiverType, std::string_view memberName, MapperRange range) {
    DotOperatorResolution out;
    if (receiverType == INVALID_TYPE_ID) {
        return out;
    }
    const TypeReadModel& read = actx.registry().read();
    const TypeId recv = read.store().desugaredTypeId(boundViewOf(read, receiverType));
    if (recv == INVALID_TYPE_ID) {
        return out;
    }
    if (!read.methods().findMethodInfo(recv, op::dotFunctionName()).has_value()) {
        return out;
    }
    const TypeId strChar = read.getType(type::StrChar);
    EXPECT(strChar != INVALID_TYPE_ID && "dot operator: builtin StrChar type is not available");
    const TypeId operands[] = {recv, strChar};
    const std::optional<ResolvedUserOperator> resolved = resolveUserOperator(actx, spell::kMember, op::Arity::kDot, operands, /*postfix=*/false, range);
    if (!resolved.has_value()) {
        out.state = DotOperatorState::kFailed; // диагностику выдал resolveUserOperator
        return out;
    }
    const TypeId voidType = read.getType(type::Void);
    const bool resultIsVoid = voidType != INVALID_TYPE_ID && read.store().desugaredTypeId(resolved->returnType) == read.store().desugaredTypeId(voidType);
    if (resolved->returnType == INVALID_TYPE_ID || resultIsVoid) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDotOperatorResult, range, std::string(read.printer().typeNameOf(recv)),
                                      std::string(memberName));
        out.state = DotOperatorState::kFailed;
        return out;
    }
    out.state = DotOperatorState::kResolved;
    out.resolved = *resolved;
    return out;
}

} // namespace trust::semantic
