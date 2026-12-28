// Разрешение объявленных (пользовательских) операторов (см. operator_resolve.hpp).
#include "types/type_read.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/ellipsis.hpp"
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
    // пользователем. Встроенные ПРОИЗВОДНЫЕ типы (строки `std::basic_string<Elem>`, контейнеры) сюда НЕ входят:
    // их операторы/рантайм-дескриптор — ЯЗЫКОВЫЕ (встроенный примитив), а не объявление пользователя.
    return canonical != INVALID_TYPE_ID && (reg.store().isRecordType(canonical) || reg.store().isNativeClassType(canonical) ||
                                            (reg.store().isNativeTemplateType(canonical) && !isBuiltinDerivedType(canonical, reg)));
}

std::optional<CallOutcome> resolveUserOperator(AnalysisContext& actx, std::string_view symbol, op::Arity arity, std::span<const CallArgSite> operands,
                                               const std::vector<AstNodePtr>* declaredRaw, bool postfix, MapperRange range, CallDiagnosticForm form,
                                               std::string_view owner, CallOwnerStyle ownerStyle) {
    EXPECT(!operands.empty() && "resolveUserOperator: at least one operand is required");
    TypeSystem& reg = actx.registry();
    const TypeReadModel& read = reg.read();
    // Системное имя по СИМВОЛУ И АРНОСТИ: различает совпадающие по глифу операторы (`*` mul/deref,
    // `-` sub/neg). Вариадические `[]`/`()` несут арность явно (передаёт вызывающий).
    const std::string_view fname = op::functionNameOfSymbolOfArity(symbol, arity);
    if (fname.empty()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsNot, range, symbol);
        return std::nullopt;
    }
    const TypeId receiver = read.store().desugaredTypeId(boundViewOf(read, operands.front().type));
    std::optional<::trust::MethodRef> member;
    if (receiver != INVALID_TYPE_ID) {
        member = read.methods().findMethodInfo(receiver, fname);
    }
    // Пользовательским может быть ЛЮБОЙ операнд: свободный оператор ищется по всем типам
    // аргументов (`5 == p` законен). Member-only формы (`[]`/`()`) достаточно наличия метода у
    // получателя: builtin-контейнеры (Array/строка/Tensor) не являются user-operator-типами, но
    // объявляют оператор через интерфейс ядра и идут ТЕМ ЖЕ путём.
    bool anyUserType = false;
    for (const CallArgSite& operand : operands) {
        if (isUserOperatorType(read, operand.type)) {
            anyUserType = true;
            break;
        }
    }
    if (!anyUserType && !member.has_value()) {
        return std::nullopt; // built-in/numeric path решает вызывающий
    }
    const op::OperatorInfo* info = op::findByFunctionName(fname);
    const Symbol* freeSym = (info != nullptr && info->allowFree) ? actx.symbols().resolve(fname) : nullptr;

    // Сайты операндов в порядке ранжирования: postfix-форма добавляет синтезированный маркер `int`.
    std::vector<CallArgSite> sites(operands.begin(), operands.end());
    if (postfix) {
        sites.push_back(CallArgSite{read.getType(type::Int32), nullptr, INVALID_TYPE_ID});
    }
    // Операнд типового параметра ранжируется ВИДОМ его границы (тело видит операторы головного типа
    // границы); выбранная сигнатура и кодоген остаются на самом параметре.
    std::vector<TypeId> rankArgs;
    rankArgs.reserve(sites.size());
    for (const CallArgSite& site : sites) {
        rankArgs.push_back(boundViewOf(read, site.type));
    }
    std::vector<TypeId> operandTypes;
    operandTypes.reserve(operands.size());
    for (const CallArgSite& operand : operands) {
        operandTypes.push_back(operand.type);
    }

    // Member-форма: получатель — неявный объект (отдельный компонент ранжирования), объявленные
    // параметры — `rankSites[1..]`; free-форма: получатель — параметр 0 сигнатуры (`rankSites[0]`).
    // Binding (named/default) применим только к member-only формам (`[]`/`()`/`[]=`/`.`): у free
    // форм объявленные аргументы включают получателя, а named/default-поверхности у них нет.
    const bool memberOnly = info != nullptr && !info->allowFree;
    bool anyDefaults = false;
    if (member.has_value()) {
        anyDefaults = methodHasAnyDefault(*member);
    }
    if (!anyDefaults && freeSym != nullptr) {
        anyDefaults = symbolHasAnyDefault(read.callables(), *freeSym);
    }
    const bool named = declaredRaw != nullptr && ast::hasNamedArguments(*declaredRaw);
    const bool bindArguments = memberOnly && declaredRaw != nullptr && (named || anyDefaults);

    std::vector<CallArgSite> memberSites;
    std::vector<CallArgSite> fullSites;
    fullSites.reserve(sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) {
        CallArgSite site = sites[i];
        site.type = rankArgs[i];
        fullSites.push_back(site);
        if (i > 0) {
            memberSites.push_back(site);
        }
    }
    CallArgs memberArgs;
    memberArgs.raw = bindArguments ? declaredRaw : nullptr;
    memberArgs.args = memberSites;
    CallArgs fullArgs;
    fullArgs.args = fullSites;

    CallCandidateSet candidateSet;
    std::vector<const AstNodeBase*> declarationScopes;
    if (member.has_value()) {
        appendBoundDeclarations(actx, *member, declarationScopes);
        const std::vector<TypeId> memberSigs = effectiveMethodSignatures(reg, receiver, *member);
        if (std::find(memberSigs.begin(), memberSigs.end(), INVALID_TYPE_ID) != memberSigs.end()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfNative, range, symbol, read.printer().typeNameOf(receiver));
            return std::nullopt;
        }
        const ImplicitObject implicitObject = methodImplicitObject(read, member->owner, receiver);
        CallCandidateSet memberCandidates =
            methodCallCandidates(read, read.callables(), *member, memberSigs, receiver, &memberArgs, implicitObject, operatorCallAxes());
        for (CallCandidate& candidate : memberCandidates.entries) {
            candidateSet.entries.push_back(std::move(candidate));
        }
    }
    if (freeSym != nullptr) {
        appendBoundDeclarations(actx, *freeSym, declarationScopes);
        const std::vector<TypeId> sigs = overloadSignatures(actx.ctx().readTypes().callables(), *freeSym);
        CallCandidateSet freeCandidates = symbolCallCandidates(read, read.callables(), *freeSym, sigs, operatorCallAxes(), &fullArgs);
        for (CallCandidate& candidate : freeCandidates.entries) {
            candidateSet.entries.push_back(std::move(candidate));
        }
    }

    // [call.scope-aware-bounds]: границы типовых параметров оператора проверяются в области ОБЪЯВЛЕНИЯ оператора
    // (definition-site); провайдер даёт лексически видимые свободные функции/расширения.
    BoundExtensionScope boundScope(actx, std::move(declarationScopes));
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    OperatorFailureInfo opFailure{symbol, operandTypes, receiver};
    const CallSubject subject{form, symbol, owner, ownerStyle};
    // Диагностический сайт member-only формы — по ОБЪЯВЛЕННЫМ аргументам (получатель неявный);
    // free-формы — по всем операндам (включая получателя-параметр 0).
    const std::vector<CallArgSite> siteSites = memberOnly ? memberSites : fullSites;
    const CallSite site =
        bindArguments
            ? makeCallSite(actx, *declaredRaw, CallSiteSpec{range, subject, INVALID_TYPE_ID, &opFailure, /*bindArguments=*/true, /*emitDiagnostics=*/true})
            : makeCallSite(CallArgs{nullptr, siteSites},
                           CallSiteSpec{range, subject, INVALID_TYPE_ID, &opFailure, /*bindArguments=*/false, /*emitDiagnostics=*/true});
    const CallOutcome out = resolveCallSite(actx, site, candidateSet.entries, boundFreeExtensions);
    if (!out.resolved()) {
        return std::nullopt;
    }
    const TypeId effective = out.effectiveSignature();
    EXPECT(read.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(effective)) != nullptr &&
           "resolveUserOperator: declared operator signature must be a function type");
    EXPECT(out.decl().isValid() && "resolveUserOperator: chosen operator has no DeclId ([call.single-entity-and-axes])");
    return out;
}

bool rejectOperatorEllipsis(AnalysisContext& actx, MapperRange range, std::vector<AstNodePtr>& raw, std::string_view symbol) {
    const EllipsisInfo info = scanCallEllipsis(raw);
    if (info.form == EllipsisForm::None) {
        return false;
    }
    const std::string name = std::format("member operator '{}'", symbol);
    (void)acceptCallEllipsis(actx, range, raw, info, CallEllipsisForm::kUnsupported, /*namedOrDefaults=*/false, /*generic=*/false, /*signatureCount=*/0, name);
    return true;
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
    const TypeId strChar = read.getType(type::String);
    EXPECT(strChar != INVALID_TYPE_ID && "dot operator: builtin std::string type is not available");
    const CallArgSite operandSites[] = {CallArgSite{recv, nullptr, INVALID_TYPE_ID}, CallArgSite{strChar, nullptr, INVALID_TYPE_ID}};
    const std::optional<CallOutcome> resolved = resolveUserOperator(actx, spell::kMember, op::Arity::kDot, operandSites, /*declaredRaw=*/nullptr,
                                                                    /*postfix=*/false, range);
    if (!resolved.has_value()) {
        out.state = DotOperatorState::kFailed; // диагностику выдал resolveUserOperator
        return out;
    }
    const TypeId returnType = operatorResultTypeOf(read, resolved->effectiveSignature());
    const TypeId voidType = read.getType(type::Void);
    const bool resultIsVoid = voidType != INVALID_TYPE_ID && read.store().desugaredTypeId(returnType) == read.store().desugaredTypeId(voidType);
    if (returnType == INVALID_TYPE_ID || resultIsVoid) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDotOperatorResult, range, std::string(read.printer().typeNameOf(recv)),
                                      std::string(memberName));
        out.state = DotOperatorState::kFailed;
        return out;
    }
    out.state = DotOperatorState::kResolved;
    out.outcome = *resolved;
    return out;
}

} // namespace trust::semantic
