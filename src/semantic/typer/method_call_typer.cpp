// Типизация вызова метода: поиск сигнатур, выбор перегрузки, привязка аргументов, многоточие и
// тип результата. Доступ к объекту остаётся в `AccessResolver`.
#include "semantic/typer/method_call_typer.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/closed_dispatch.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/member_access.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/tensor_method_signature.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "ast/value_slots.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/call.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/solver.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/core/type_predicates.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace trust {

// По типу объекта ищет метод в реестре типов (TypeSystem::findMethod), проверяет наличие и
// количество аргументов по сигнатуре, типизирует результат возвращаемым типом. Метод - это
// функциональный тип (метод и функция - одно и то же), поэтому проверка аргументов идёт по
// FunctionTypeData::paramTypes единым путём с функциями. Проверка происходит ДО генерации C++.
void MethodCallTyper::typeMethodCall(Binary& n, TypeId expectedReturn) {
    auto& call = static_cast<CallExpr&>(*n.m_right);
    const std::string mname = call.m_callee ? std::string(requiredText(*call.m_callee)) : std::string();
    // Аргументы вызова МЕТОДА анализируем ЗДЕСЬ: общий обход детей для MemberAccess не выполняется
    // (analyzeNode для MemberAccess/ArrayAccess делает ранний return в AccessResolver), поэтому без
    // этого шага аргументы метода не получали бы ни резолва имён, ни типов (ни диагностик).
    // Порядок: сначала аргументы (нужны типы для проверок), затем сигнатура метода.
    if (call.m_args) {
        for (auto& arg : *call.m_args) {
            if (arg) {
                m_core.analyzeNode(arg);
            }
        }
    }
    // Многоточие `obj.m(a, ... expr ...)`/`obj.m(a, ...)`: разбор ЕДИНЫМ примитивом
    // (semantic/ellipsis), как у вызовов функций; арность проверяется с учётом числа позиций.
    const EllipsisInfo einfo = scanCallEllipsis(call);
    // Не-const: instantiateNativeTemplateMethod интернирует функциональный тип (мутирует реестр).
    TypeSystem& reg = m_actx.registry();
    // Левый операнд — имя ТИПА (обычное `C` или узел-типа `:Type<...>` в value-позиции): владелец
    // члена — сам ТИП (resolvedTypeId), а не тип значения (exprType) — см. статический доступ ниже.
    const bool leftIsName = n.m_left && (n.m_left->kind() == ParserToken::Kind::Ident || n.m_left->kind() == ParserToken::Kind::TypeName);
    const IdentName* leftIdent = leftIsName ? n.m_left->as<IdentName>() : nullptr;
    const bool leftIsTypeName = leftIdent != nullptr && leftIdent->isTypeName();
    const TypeId objType = leftIsTypeName ? reg.read().store().desugaredTypeId(leftIdent->resolvedTypeId)
                                          : (n.m_left ? reg.read().store().desugaredTypeId(m_actx.facts().exprType(*n.m_left)) : INVALID_TYPE_ID);
    if (objType == INVALID_TYPE_ID) {
        // Тип объекта неизвестен (ошибка уже диагностирована выше): fail-closed — результат
        // INVALID ([diag.fail-closed]), без тихого `Any`; многоточие не может быть раскрыто.
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallArgumentsNumber, call.range());
            discardCallEllipsisElements(call);
        }
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    // Тип объекта сохраняем в lhsType (для кодгена: нативное имя метода через findMethodInfo и
    // const_cast<const T&>). Кодген не может восстановить его сам (скоуп-стек сброшен к глобальному).
    n.lhsType = QualType::fromTypeId(objType);
    // Члены типового параметра ищутся от имени ГРАНИЦЫ (`<T:Base> x.v()`): статический тип значения
    // остаётся параметром (кодоген эмитит `x.v()`), поиск — по головному типу одно-веточной границы.
    if (isUnionBoundParam(reg.read(), objType)) {
        // Объединение веток: единственного источника членов нет (и в C++ его не выразить).
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannot, n.range(), std::string(reg.read().printer().typeNameOf(objType)));
        discardCallEllipsisElements(call);
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeId memberView = boundViewOf(reg.read(), objType);
    // Вызов СТАТИЧЕСКОГО члена через ИМЯ ТИПА (`C.make()`): левый операнд — имя типа, а не объект;
    // ищем в статических членах владельца (единый аксессор `findStaticMethodInfo`). Точечный доступ
    // к статике ПЛОСКИМ именем типа диагностируется `-Wstatic-member-as-field` (канон — `C::make()`);
    // для явного узла-типа в value-позиции (`:Type<...>.st`/`::st`) предупреждение не выдаём — канон
    // адресации `Type<...>::st` неотличим от `.`-формы в AST.
    const bool staticAccess = leftIsTypeName;
    std::optional<MethodRef> methodInfo;
    if (staticAccess) {
        methodInfo = reg.read().methods().findStaticMethodInfo(memberView, mname);
        if (methodInfo && n.m_left->kind() == ParserToken::Kind::Ident) {
            const std::string tname = std::string(reg.read().printer().typeNameOf(objType));
            m_actx.ctx().report(n.range(), semantic::DiagId::StaticMemberAsField, "static member '{}' accessed as an instance field; use '{}::{}'", mname,
                                tname, mname);
        }
    }
    if (!methodInfo) {
        // Перегрузка по const-квалификатору получателя (как в C++): const-объект выбирает
        // const-метод, не-const — не-const; явный `^`/`@[const@]` форсирует const. При отсутствии
        // нужной формы обычный поиск возвращает имеющуюся (прежнее поведение).
        const bool explicitConstCall = call.has_attr(m_actx.ctx().attrs(), attr::Const) || mname.find('^') != std::string::npos;
        const bool constReceiver = n.m_left != nullptr && isConstReceiver(m_actx.facts().exprState(*n.m_left));
        MethodKey want = methodKeyFromSpelling(mname);
        if (explicitConstCall || constReceiver) {
            want.isConst = true;
        }
        methodInfo = reg.read().methods().findMethodInfo(memberView, want);
    }
    ExtensionReceiverRejection receiverRejection;
    if (!methodInfo) {
        // [call.single-resolver]: свободное расширение через `.` — тот же единый путь (member-набор пуст), до `_dot_`.
        ExtensionCandidateSet extensionSet{};
        const bool hasExtension = !leftIsTypeName && collectExtensionCandidates(m_actx, mname, objType, extensionSet, &receiverRejection);
        if (hasExtension) {
            const TypeId extResult = resolveInstanceMethodFacts(call, n.m_left.get(), objType, nullptr, mname, /*staticAccess=*/false, dotFunctionAxes(),
                                                                expectedReturn, n.m_left, &einfo, &extensionSet);
            if (extResult == INVALID_TYPE_ID) {
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            n.resultType = n.commonType = QualType::fromTypeId(extResult);
            m_actx.facts().setExprType(&n, extResult);
            return;
        }
        if (!leftIsTypeName) {
            // Fallback перегружаемого `.`: `_dot_(name: std::string): T` при отсутствии обычного метода.
            const semantic::DotOperatorResolution dot = semantic::resolveDotOperator(m_actx, objType, mname, n.range());
            if (dot.state != semantic::DotOperatorState::kNotDeclared) {
                if (dot.state != semantic::DotOperatorState::kResolved) {
                    discardCallEllipsisElements(call);
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                const TypeReadModel& dotRead = m_actx.ctx().readTypes();
                const TypeId dotResultC = dotRead.store().desugaredTypeId(semantic::operatorResultTypeOf(dotRead, dot.outcome.effectiveSignature()));
                const auto* dotFd = dotRead.store().getTypeDataAs<FunctionTypeData>(dotResultC);
                if (dotFd == nullptr) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDotOperatorNotCallable, n.range(),
                                                    std::string(dotRead.printer().typeNameOf(objType)), std::string(dotRead.printer().typeNameOf(dotResultC)),
                                                    mname);
                    discardCallEllipsisElements(call);
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                if (einfo.form != EllipsisForm::None) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsis, call.range(), "call of operator '.' result");
                    discardCallEllipsisElements(call);
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                const FinalizedCall dotFinalized = semantic::finishUserOperator(
                    m_actx, n, dot.outcome, [this](DictLiteralNode& lit, TypeId target) { m_core.typer().coerceArrayInitToTarget(lit, target); });
                if (dotFinalized.effectiveSignature == INVALID_TYPE_ID) {
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                n.lhsType = QualType::fromTypeId(objType);
                // Вызов результата `_dot_` — вызов синтетического call-operator'а функционального типа
                // (`:Function`): идентичность — детерминированный id сигнатуры.
                const DeclId dotCallOp = builtinCallOperatorDeclId(dotRead.identity(), dotResultC);
                m_call.typeFunctionValueCall(call, *dotFd, nullptr, dotCallOp, dotResultC);
                const TypeId callResult = m_actx.facts().exprType(call);
                if (callResult == INVALID_TYPE_ID) {
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                n.resultType = n.commonType = QualType::fromTypeId(callResult);
                m_actx.facts().setExprType(&n, callResult);
                return;
            }
        }
        // [call.runtime-dispatch]: статическая неопределённость типа получателя. Закрытое множество (Variant,
        // набор-значение, замкнутая trust-иерархия) — план выбора по индексу/динамическому типу;
        // открытое (:Any/типовой параметр) — fail-closed диагностика с отсылкой к `match`/касту.
        const semantic::ClosedDispatchOutcome dispatch = semantic::planClosedDispatch(m_actx, call, mname, objType, expectedReturn);
        if (dispatch.status == semantic::ClosedDispatchStatus::kPlanned) {
            call.resultState = QualType::fromTypeId(dispatch.resultType);
            n.resultType = n.commonType = QualType::fromTypeId(dispatch.resultType);
            m_actx.facts().setExprType(&n, dispatch.resultType);
            return;
        }
        if (dispatch.status == semantic::ClosedDispatchStatus::kFailed) {
            discardCallEllipsisElements(call);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        // Причина отказа важнее общего «нет метода»: видимый свободный кандидат отклонён
        // конверсией получателя ([call.single-resolver], docs §receiver). Отчёт отложен до завершения fallback'ов
        // (`_dot_`, рантайм-выбор [call.runtime-dispatch]), чтобы не перекрыть их диагностики.
        if (receiverRejection.receiver != INVALID_TYPE_ID) {
            reportExtensionReceiverRejection(m_actx, call.range(), receiverRejection);
        } else {
            const std::string tname = std::string(reg.read().printer().typeNameOf(objType));
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNo, n.range(), tname, mname);
        }
        discardCallEllipsisElements(call);
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const CallAxes methodAxes = staticAccess ? qualifiedStaticAxes() : dotFunctionAxes();
    const TypeId resultType =
        resolveInstanceMethodFacts(call, n.m_left.get(), objType, &*methodInfo, mname, staticAccess, methodAxes, expectedReturn, n.m_left, &einfo);
    if (resultType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    n.resultType = n.commonType = QualType::fromTypeId(resultType);
    m_actx.facts().setExprType(&n, resultType);
}

void MethodCallTyper::typeImplicitMemberCall(CallExpr& call, TypeId owner, const MethodRef& methodInfo, TypeId expectedReturn) {
    const std::string mname(methodInfo.key.name);
    const TypeId resultType = resolveInstanceMethodFacts(call, /*receiverNode=*/nullptr, owner, &methodInfo, mname,
                                                         /*staticAccess=*/false, directFunctionAxes(), expectedReturn);
    if (resultType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
        return;
    }
    m_actx.facts().setExprType(&call, resultType);
}

void MethodCallTyper::typeExplicitInstanceCall(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo,
                                               TypeId expectedReturn) {
    TypeSystem& reg = m_actx.registry();
    const TypeId receiverCanon = reg.read().store().desugaredTypeId(receiverType);
    if (methodInfo.key.isStatic) {
        m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
        return;
    }
    const std::string mname(methodInfo.key.name);
    const TypeId resultType = resolveInstanceMethodFacts(call, receiverNode, receiverCanon, &methodInfo, mname,
                                                         /*staticAccess=*/false, explicitInstanceAxes(), expectedReturn);
    if (resultType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
        return;
    }
    m_actx.facts().setExprType(&call, resultType);
}

bool MethodCallTyper::applyTensorMethodSignatures(CallExpr& call, TypeId receiverType, const MethodRef& methodInfo, const std::vector<AstNodePtr>& rawArgs,
                                                  std::vector<TypeId>& sigs) {
    const std::vector<CallArgSite> methodArgSites = collectCallArgSites(m_actx, rawArgs);
    std::vector<TypeId> methodArgTypes;
    methodArgTypes.reserve(methodArgSites.size());
    std::vector<const AstNodeBase*> methodArgNodes;
    methodArgNodes.reserve(methodArgSites.size());
    for (const CallArgSite& arg : methodArgSites) {
        methodArgTypes.push_back(arg.type);
        methodArgNodes.push_back(arg.node);
    }
    for (std::size_t i = 0; i < methodInfo.entries.size() && i < sigs.size(); ++i) {
        if (!methodInfo.entries[i].signatureDependent) {
            continue;
        }
        const std::optional<TensorMethodId> tensorMethod = tensorMethodIdOfDecl(methodInfo.entries[i].decl);
        EXPECT(tensorMethod.has_value() && "signature-dependent method declaration must be a catalogued tensor method ([call.single-entity-and-axes])");
        if (!tensorMethod.has_value()) {
            return false;
        }
        const TensorMethodSignatureResult computed = resolveTensorMethodSignature(m_actx, call, receiverType, *tensorMethod, methodArgTypes, methodArgNodes);
        if (!computed.ok()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError5, computed.errorRange, computed.errorText);
            return false;
        }
        sigs[i] = computed.effectiveSignature;
    }
    return true;
}

TypeId MethodCallTyper::resolveInstanceMethodFacts(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef* methodInfoPtr,
                                                   std::string_view mname, bool staticAccess, CallAxes callerAxes, TypeId expectedReturn,
                                                   const AstNodePtr& receiverOwner, const EllipsisInfo* precomputedEllipsis,
                                                   const ExtensionCandidateSet* precomputedExtensions) {
    TypeSystem& reg = m_actx.registry();
    const TypeReadModel& read = reg.read();
    const TypeId memberView = boundViewOf(read, receiverType);
    const std::string mnameStr(mname);
    const std::string typeLabel = std::string(read.printer().typeNameOf(receiverType));
    // Явная instance-форма `X::m(x, args)`: получатель — синтаксический аргумент 0
    // (`explicitInstanceReceiver`), НЕ входит в объявленные параметры; они идут с позиции 0.
    const bool explicitReceiver = callerAxes.syntax == CallSyntax::kExplicitInstance && call.m_args.has_value() && !call.m_args->empty();
    std::vector<AstNodePtr> emptyArgs;
    std::vector<AstNodePtr> declaredArgs;
    if (explicitReceiver) {
        declaredArgs.reserve(call.m_args->size() - 1);
        for (std::size_t i = 1; i < call.m_args->size(); ++i) {
            declaredArgs.push_back((*call.m_args)[i]);
        }
    }
    std::vector<AstNodePtr>& rawArgs = explicitReceiver ? declaredArgs : (call.m_args ? *call.m_args : emptyArgs);
    const bool memberPresent = methodInfoPtr != nullptr;
    std::vector<TypeId> sigs;
    ImplicitObject methodIo{};
    if (memberPresent) {
        const MethodRef& methodInfo = *methodInfoPtr;
        methodIo = methodImplicitObject(read, methodInfo.owner, memberView);
        // C++-доступ: private/protected метод доступен только из тела владельца (protected — и его
        // наследников). Перегрузки одного имени делят уровень объявления — берём первый слот.
        if (!methodInfo.entries.empty()) {
            checkMemberAccess(m_actx, call.range(), methodInfo.owner, receiverType, methodInfo.entries.front().access, mname);
        }
        // Const-корректность: мутирующий (не-const) МЕТОД TRUST-типа на const-получателе невыразим в C++.
        // Получатель — const-объект (константность цели `ref<T^>`/`ptr<const T>` и top-level const
        // значения, но не константность ПРИВЯЗКИ умного вида) — единый предикат `isConstReceiver`.
        // Нативные методы не проверяем: trust-интерфейс может не нести `^`, а фактический C++-метод — const.
        if (!staticAccess && !methodInfo.isNative && receiverNode != nullptr && !methodInfo.key.isConst &&
            isConstReceiver(m_actx.facts().exprState(*receiverNode))) {
            DiagnosticEntry* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstMethodMutatingCall, call.range(), mnameStr);
            m_actx.ctx().diag().reportNote(call.range(), "mark the method '@[const@]' (or '^') if it does not mutate the object's state");
            // Fix-it: вставить `@[const@]` в начало объявления вызываемого (не-const) метода.
            if (entry != nullptr && !methodInfo.entries.empty()) {
                const DeclId methodDecl = methodInfo.entries.front().decl;
                const AstNodeBase* declNode = methodDecl.isValid() ? m_actx.ctx().declNodes().find(methodDecl) : nullptr;
                if (declNode != nullptr && !declNode->range().isInvalid()) {
                    m_actx.ctx().diag().fixit(entry, MapperRange{declNode->range().begin, declNode->range().begin}, "@[const@] ");
                }
            }
        }
        // МЕТОД - НАБОР сигнатур (перегрузки). Эффективные сигнатуры строит ЕДИНЫЙ примитив слоя types.
        const TypeId canonicalObj = read.store().desugaredTypeId(receiverType);
        if (const auto instance = read.store().instanceOf(canonicalObj); instance.has_value()) {
            // Члены НЕЯВНОЙ инстанциации — те же объявления шаблона ([fact.owner]); явная полная
            // специализация владеет собственным составом членов (`materializeRecordInstanceMembers`).
            if (read.store().recordSpecializationKind(canonicalObj) != TemplateSpecializationKind::kExplicitSpecialization) {
                const auto tmplMethods = read.methods().findMethodInfo(instance->templateOf, mnameStr);
                EXPECT(tmplMethods.has_value() && tmplMethods->entries.size() == methodInfo.entries.size() &&
                       "method set of a record template instance must be declared on its template");
            }
        }
        sigs = effectiveMethodSignatures(reg, memberView, methodInfo);
        // Shape-зависимые tensor-методы ([call.single-entity-and-axes]: запись `Callable` с `signatureDependent`): конкретную
        // сигнатуру вычисляет единый вычислитель по статической форме получателя и аргументам.
        if (!applyTensorMethodSignatures(call, receiverType, methodInfo, rawArgs, sigs)) {
            return INVALID_TYPE_ID;
        }
        if (read.store().isNativeTemplateType(receiverType) && std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOf, call.range(), mnameStr, typeLabel);
            return INVALID_TYPE_ID;
        }
    }
    // [call.single-resolver]: type-scope расширения — часть ЕДИНОГО набора кандидатов `x.f(y)` (member ∪ extension).
    ExtensionCandidateSet extSet{};
    if (precomputedExtensions != nullptr) {
        extSet = *precomputedExtensions;
    } else if (!staticAccess && !explicitReceiver && receiverOwner != nullptr) {
        (void)collectExtensionCandidates(m_actx, mnameStr, receiverType, extSet);
    }
    const EllipsisInfo einfo = precomputedEllipsis != nullptr ? *precomputedEllipsis : scanCallEllipsis(rawArgs);
    const bool hasEllipsis = einfo.form != EllipsisForm::None;
    const auto discardRawEllipsis = [&]() { discardCallEllipsisElements(rawArgs, call); };
    const auto invalidAfterEllipsis = [&]() -> TypeId {
        discardRawEllipsis();
        return INVALID_TYPE_ID;
    };
    // Разворот многоточия выбранной сигнатуры (после выбора): обычная форма — весь список вызова,
    // явная instance-форма — объявленные аргументы с получателем в слоте 0. ЕДИН для обеих веток.
    const auto expandResolvedEllipsis = [&](const FunctionTypeData& fd) -> bool {
        if (einfo.form == EllipsisForm::None) {
            return true;
        }
        if (!validateEllipsis(einfo, call, m_actx, "call arguments")) {
            discardRawEllipsis();
            return false;
        }
        if (!explicitReceiver) {
            return expandCallEllipsis(call, m_actx, einfo, fd.paramTypes, fd.variadicType != INVALID_TYPE_ID);
        }
        if (!expandCallEllipsisList(declaredArgs, m_actx, einfo, fd.paramTypes, fd.variadicType != INVALID_TYPE_ID, call)) {
            discardRawEllipsis();
            return false;
        }
        if (call.m_args && !call.m_args->empty()) {
            std::vector<AstNodePtr> rebuilt;
            rebuilt.reserve(1 + declaredArgs.size());
            rebuilt.push_back((*call.m_args)[0]);
            rebuilt.insert(rebuilt.end(), declaredArgs.begin(), declaredArgs.end());
            *call.m_args = std::move(rebuilt);
        }
        return true;
    };
    bool anyDefaults = memberPresent && methodHasAnyDefault(*methodInfoPtr);
    for (const ExtensionCandidate& entry : extSet.entries) {
        if (entry.overload != nullptr && entry.overload->params.hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool named = ast::hasNamedArguments(rawArgs);
    TypeId funcType = INVALID_TYPE_ID;
    DeclId chosenDecl{};
    std::optional<CallOutcome> finishOutcome;
    const bool unionForm = !staticAccess && !explicitReceiver && receiverOwner != nullptr;
    if (unionForm && hasEllipsis) {
        // `member ∪ type-scope extension` и при многоточии — ОДИН набор кандидатов ([call.single-resolver]):
        // аргументы с многоточием не ранжируются, поэтому допустим ровно один кандидат объединённого набора.
        const bool memberCandidatesPresent = memberPresent && !sigs.empty() && !methodInfoPtr->entries.empty();
        const std::size_t memberCount = memberCandidatesPresent ? sigs.size() : 0;
        const std::size_t extCount = extSet.entries.size();
        bool anyGeneric = false;
        if (memberCandidatesPresent) {
            for (std::size_t i = 0; i < sigs.size(); ++i) {
                if (i < methodInfoPtr->entries.size() &&
                    callableCandidateIsTemplateAware(read, read.callables(), sigs[i], memberView, methodInfoPtr->entries[i].decl)) {
                    anyGeneric = true;
                    break;
                }
            }
        }
        if (!anyGeneric) {
            for (const ExtensionCandidate& entry : extSet.entries) {
                if (entry.overload != nullptr &&
                    callableCandidateIsTemplateAware(read, read.callables(), entry.signature, INVALID_TYPE_ID, entry.overload->decl)) {
                    anyGeneric = true;
                    break;
                }
            }
        }
        if (!acceptCallEllipsis(m_actx, call, einfo, CallEllipsisForm::kMethod, named || anyDefaults, anyGeneric, memberCount + extCount, mnameStr,
                                typeLabel)) {
            return invalidAfterEllipsis();
        }
        if (memberCount == 1) {
            // Единственный кандидат объединённого набора — метод: разворот и финиш общим путём ниже.
            funcType = sigs.front();
            chosenDecl = methodInfoPtr->entries.front().decl;
        } else {
            // Единственный кандидат — type-scope расширение (свободная функция, получатель — параметр 0):
            // разворот списка `receiver + args` по сигнатуре расширения, затем общий финиш свободной формы.
            const ExtensionCandidate& sole = extSet.entries.front();
            const DeclId soleDecl = sole.overload != nullptr ? sole.overload->decl : DeclId{};
            const auto* soleFd = read.store().getTypeDataAs<FunctionTypeData>(read.store().desugaredTypeId(sole.signature));
            EXPECT(soleFd != nullptr && "extension ellipsis: signature must be a function type");
            if (soleFd == nullptr) {
                return invalidAfterEllipsis();
            }
            std::vector<AstNodePtr> fullRaw = ast::receiverFirstArguments(receiverOwner, rawArgs);
            const EllipsisInfo fullInfo = scanCallEllipsis(fullRaw);
            if (!validateEllipsis(fullInfo, call, m_actx, "call arguments")) {
                return invalidAfterEllipsis();
            }
            if (!expandCallEllipsisList(fullRaw, m_actx, fullInfo, soleFd->paramTypes, soleFd->variadicType != INVALID_TYPE_ID, call)) {
                return invalidAfterEllipsis();
            }
            if (call.m_args) {
                std::vector<AstNodePtr> rebuilt;
                if (fullRaw.size() > 1) {
                    rebuilt.reserve(fullRaw.size() - 1);
                }
                for (std::size_t i = 1; i < fullRaw.size(); ++i) {
                    rebuilt.push_back(fullRaw[i]);
                }
                *call.m_args = std::move(rebuilt);
            }
            const CallOutcome out = makeSoleOutcome(m_actx.registry(), soleDecl, sole.signature, dotFunctionAxes());
            return m_call.finishCall(call, out, ast::syntaxBoundArguments(fullRaw));
        }
    } else if (hasEllipsis) {
        // Member-форма вне объединённого набора (static-член / явная instance-форма): политика единая с
        // остальными формами вызова; допустима только единственная сигнатура.
        if (!acceptCallEllipsis(m_actx, call, einfo, CallEllipsisForm::kMethod, named || anyDefaults, /*generic=*/false, sigs.size(), mnameStr, typeLabel)) {
            return invalidAfterEllipsis();
        }
        funcType = sigs.front();
        chosenDecl = methodInfoPtr->entries.empty() ? DeclId{} : methodInfoPtr->entries.front().decl;
    } else if (unionForm) {
        // ЕДИНЫЙ набор `member ∪ type-scope extension` ([call.single-resolver]/[fact.single-derivation]): один сборщик, одно ранжирование,
        // один финиш (methodInfo == nullptr — extension-only форма).
        const std::vector<CallArgSite> argSites = collectCallArgSites(m_actx, rawArgs);
        const std::vector<AstNodePtr> fullRawArgs = ast::receiverFirstArguments(receiverOwner, rawArgs);
        CallArgs memberArgs;
        memberArgs.raw = &rawArgs;
        memberArgs.args = argSites;
        CallArgs fullArgs;
        fullArgs.raw = &fullRawArgs;
        fullArgs.args = receiverFirstCallArgSites(receiverType, receiverNode, argSites);
        const bool memberCandidatesPresent = memberPresent && !sigs.empty() && !methodInfoPtr->entries.empty();
        const CallArgs siteArgs = !memberCandidatesPresent ? fullArgs : memberArgs;
        const CallSubject subjectMember{CallDiagnosticForm::kMethod, mnameStr, typeLabel};
        const CallSubject subjectExt{CallDiagnosticForm::kFunction, mname};
        const CallSubject subject = !memberCandidatesPresent ? subjectExt : subjectMember;
        const CallSite site =
            makeCallSite(siteArgs, CallSiteSpec{call.range(), subject, expectedReturn, nullptr, named || anyDefaults, /*emitDiagnostics=*/true});
        bool emptySet = false;
        const CallOutcome out = resolveMemberExtensionCallSite(m_actx, site, memberPresent ? methodInfoPtr : nullptr,
                                                               memberPresent ? std::span<const TypeId>(sigs) : std::span<const TypeId>{}, memberView, methodIo,
                                                               callerAxes, &memberArgs, extSet, &fullArgs, &emptySet);
        if (emptySet || !out.resolved()) {
            return INVALID_TYPE_ID;
        }
        if (out.methodOwner != INVALID_TYPE_ID) {
            funcType = out.effectiveSignature();
            chosenDecl = out.decl();
            finishOutcome = out;
        } else {
            return m_call.finishCall(call, out, boundArgumentsFromSites(fullArgs.args));
        }
    } else {
        if (!memberPresent) {
            return INVALID_TYPE_ID;
        }
        const CallSubject subject{CallDiagnosticForm::kMethod, mnameStr, typeLabel};
        const bool bindNamedOrDefaults = named || anyDefaults;
        CallCandidateSet candidateSet = methodCallCandidates(read, read.callables(), *methodInfoPtr, sigs, memberView, /*args=*/nullptr, methodIo, callerAxes);
        CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), subject, expectedReturn, nullptr, bindNamedOrDefaults});
        BoundExtensionScope boundScope = BoundExtensionScope::forMethod(m_actx, *methodInfoPtr);
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundScope.provider());
        if (!out.resolved()) {
            return INVALID_TYPE_ID;
        }
        funcType = out.effectiveSignature();
        chosenDecl = out.decl();
        finishOutcome = out;
    }
    if (funcType == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    if (!finishOutcome.has_value()) {
        // Единственная сигнатура с многоточием: выбор перегрузки не требовался, но факт выбора
        // (идентичность/сигнатура/форма) материализуется тем же финишем ([fact.owner]/[call.single-entity-and-axes]).
        EXPECT(chosenDecl.isValid() && "method call: chosen method has no DeclId ([call.single-entity-and-axes])");
        finishOutcome = makeSoleOutcome(m_actx.registry(), chosenDecl, funcType, callerAxes, memberPresent ? methodInfoPtr->owner : INVALID_TYPE_ID);
    }
    const auto* resolvedFd = read.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(funcType));
    EXPECT(resolvedFd != nullptr && "method call: chosen signature must be a function type");
    if (!expandResolvedEllipsis(*resolvedFd)) {
        return invalidAfterEllipsis();
    }
    // Явная instance-форма: получатель — слот 0 синтаксического списка; объявленные аргументы
    // (в т.ч. пустой список) пишутся единым финишем (`CallFinishingSpec.boundBinding`), а не
    // прямым `setBoundArguments`.
    std::optional<std::vector<BoundArgument>> explicitBoundArguments;
    if (explicitReceiver && finishOutcome.has_value() && !finishOutcome->hasBoundArguments() && !ast::callSiteOf(call).hasBoundArguments()) {
        explicitBoundArguments = ast::syntaxBoundArguments(rawArgs);
    }
    // ЕДИНЫЙ финиш разрешённого вызова ([fact.identity]): выбор/факты/тип/array-литералы/ref-check одним входом.
    if (finishOutcome.has_value() && m_call.finishCallForm(call, *finishOutcome, nullptr, std::move(explicitBoundArguments)) == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const auto* fd = read.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(funcType));
    EXPECT(fd && "handleMethodCall: method signature is not a function type");
    return fd->returnType;
}

} // namespace trust
