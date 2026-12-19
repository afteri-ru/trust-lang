// Типизация вызова метода: поиск сигнатур, выбор перегрузки, привязка аргументов, многоточие и
// тип результата. Доступ к объекту остаётся в `AccessResolver`.
#include "semantic/typer/method_call_typer.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/closed_dispatch.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/container_typer.hpp"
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
        // Тип объекта неизвестен (напр. Any) - сигнатуру метода получить нельзя; многоточие не может
        // быть раскрыто (кодогенерация не должна получить нераскрытое многоточие).
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallArgumentsNumber, call.range());
            discardEllipsisElements(*call.m_args, false);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        // Не можем проверить метод; типизируем как Any.
        n.resultType = n.commonType = QualType::fromTypeId(m_actx.ctx().readTypes().getType(type_generic::Any));
        m_actx.facts().setExprState(&n, n.resultType);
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
        if (call.m_args) {
            discardEllipsisElements(*call.m_args, false);
        }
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
        methodInfo = reg.read().methods().findMethodInfo(memberView, mname);
    }
    ExtensionReceiverRejection receiverRejection;
    if (!methodInfo && !leftIsTypeName) {
        // Свободная функция/расширение через `.`: лексический поиск (R65), до `_dot_`-fallback.
        const CallTyper::ExtensionCallState ext = m_call.typeExtensionCall(n, call, mname, objType, expectedReturn, &receiverRejection);
        if (ext == CallTyper::ExtensionCallState::kResolved) {
            const TypeId extResult = m_actx.facts().exprType(call);
            if (extResult == INVALID_TYPE_ID) {
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            n.resultType = n.commonType = QualType::fromTypeId(extResult);
            m_actx.facts().setExprType(&n, extResult);
            return;
        }
        if (ext == CallTyper::ExtensionCallState::kFailed) {
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        // Fallback перегружаемого `.`: `_dot_(name: StrChar): T` при отсутствии обычного метода.
        const semantic::DotOperatorResolution dot = semantic::resolveDotOperator(m_actx, objType, mname, n.range());
        if (dot.state != semantic::DotOperatorState::kNotDeclared) {
            if (dot.state != semantic::DotOperatorState::kResolved) {
                if (call.m_args) {
                    discardEllipsisElements(*call.m_args, false);
                }
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            const TypeReadModel& dotRead = m_actx.ctx().readTypes();
            const TypeId dotResultC = dotRead.store().desugaredTypeId(dot.resolved.returnType);
            const auto* dotFd = dotRead.store().getTypeDataAs<FunctionTypeData>(dotResultC);
            if (dotFd == nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDotOperatorNotCallable, n.range(),
                                                std::string(dotRead.printer().typeNameOf(objType)), std::string(dotRead.printer().typeNameOf(dotResultC)),
                                                mname);
                if (call.m_args) {
                    discardEllipsisElements(*call.m_args, false);
                }
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            if (einfo.form != EllipsisForm::None) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsis, call.range(), "call of operator '.' result");
                discardEllipsisElements(*call.m_args, false);
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            semantic::applyResolvedOperator(n, dot.resolved);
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
    if (!methodInfo) {
        // R67: статическая неопределённость типа получателя. Закрытое множество (Variant,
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
            if (call.m_args) {
                discardEllipsisElements(*call.m_args, false);
            }
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        // Причина отказа важнее общего «нет метода»: видимый свободный кандидат отклонён
        // конверсией получателя (R65, docs §receiver). Отчёт отложен до завершения fallback'ов
        // (`_dot_`, рантайм-выбор R67), чтобы не перекрыть их диагностики.
        if (receiverRejection.receiver != INVALID_TYPE_ID) {
            reportExtensionReceiverRejection(m_actx, call.range(), receiverRejection);
        } else {
            const std::string tname = std::string(reg.read().printer().typeNameOf(objType));
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNo, n.range(), tname, mname);
        }
        if (call.m_args) {
            discardEllipsisElements(*call.m_args, false);
        }
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const CallAxes methodAxes =
        staticAccess ? CallAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction} : CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction};
    const TypeId resultType = resolveInstanceMethodFacts(call, n.m_left.get(), objType, *methodInfo, mname, staticAccess, methodAxes, expectedReturn, n.m_left);
    if (resultType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    n.resultType = n.commonType = QualType::fromTypeId(resultType);
    m_actx.facts().setExprType(&n, resultType);
}

void MethodCallTyper::typeImplicitMemberCall(CallExpr& call, TypeId owner, const MethodRef& methodInfo, TypeId expectedReturn) {
    const std::string mname(methodInfo.key.name);
    const TypeId resultType = resolveInstanceMethodFacts(call, /*receiverNode=*/nullptr, owner, methodInfo, mname,
                                                         /*staticAccess=*/false, CallAxes{CallSyntax::kDirect, CallCalleeKind::kFunction}, expectedReturn);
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
    const TypeId resultType =
        resolveInstanceMethodFacts(call, receiverNode, receiverCanon, methodInfo, mname,
                                   /*staticAccess=*/false, CallAxes{CallSyntax::kExplicitInstance, CallCalleeKind::kFunction}, expectedReturn);
    if (resultType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
        return;
    }
    m_actx.facts().setExprType(&call, resultType);
}

TypeId MethodCallTyper::resolveInstanceMethodFacts(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo,
                                                   std::string_view mname, bool staticAccess, CallAxes callerAxes, TypeId expectedReturn,
                                                   const AstNodePtr& receiverOwner) {
    TypeSystem& reg = m_actx.registry();
    const TypeId memberView = boundViewOf(reg.read(), receiverType);
    const std::string mnameStr(mname);
    const std::string typeLabel = std::string(reg.read().printer().typeNameOf(receiverType));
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
    const EllipsisInfo einfo = scanCallEllipsis(rawArgs);
    // Неявный объект member-формы — единый компонент ранжирования (не slot 0 `arguments`).
    const ImplicitObject methodIo = methodImplicitObject(reg.read(), methodInfo.owner, memberView);
    // C++-доступ: private/protected метод доступен только из тела владельца (protected — и его
    // наследников). Перегрузки одного имени делят уровень объявления — берём первый слот.
    if (!methodInfo.entries.empty()) {
        checkMemberAccess(m_actx, call.range(), methodInfo.owner, receiverType, methodInfo.entries.front().access, mname);
    }
    // Const-корректность (11.0b): мутирующий (не-const) МЕТОД TRUST-типа на const-получателе
    // невыразим в C++ (эмитировалось `(a).bump()` от const-объекта = невалидный C++). Нативные
    // методы не проверяем: trust-интерфейс может не нести `^`, а фактический C++-метод — const.
    if (!staticAccess && !methodInfo.isNative && receiverNode != nullptr && !methodInfo.key.isConst && m_actx.facts().exprState(*receiverNode).isConst()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstMethodMutatingCall, call.range(), mnameStr);
    }
    // МЕТОД - НАБОР сигнатур (перегрузки). Эффективные сигнатуры (подстановка T→Elem для
    // контейнеров и типовых аргументов native-template) строит ЕДИНЫЙ примитив слоя types.
    // C++-суффикс метода берётся из methodInfo->entries по индексу кандидата: у инстанса
    // record-шаблона suffixes скопированы с шаблона (методы - те же объявления), поэтому
    // совпадают с именем члена в C++.
    const TypeId canonicalObj = reg.read().store().desugaredTypeId(receiverType);
    if (const auto instance = reg.read().store().instanceOf(canonicalObj); instance.has_value()) {
        const auto tmplMethods = reg.read().methods().findMethodInfo(instance->templateOf, mnameStr);
        EXPECT(tmplMethods.has_value() && tmplMethods->entries.size() == methodInfo.entries.size() &&
               "method set of a record template instance must be declared on its template");
    }
    std::vector<TypeId> sigs = effectiveMethodSignatures(reg, memberView, methodInfo);
    // Shape-зависимые tensor-методы (R68: запись `Callable` с `signatureDependent`): конкретную
    // сигнатуру вычисляет единый вычислитель по статической форме получателя и аргументам.
    // Выбор кандидата и запись `CallSelection` — общий путь ниже (`resolveCall`).
    {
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
            EXPECT(tensorMethod.has_value() && "signature-dependent method declaration must be a catalogued tensor method (R68)");
            if (!tensorMethod.has_value()) {
                return INVALID_TYPE_ID;
            }
            const TensorMethodSignatureResult computed =
                resolveTensorMethodSignature(m_actx, call, receiverType, *tensorMethod, methodArgTypes, methodArgNodes);
            if (!computed.ok()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError5, computed.errorRange, computed.errorText);
                return INVALID_TYPE_ID;
            }
            sigs[i] = computed.effectiveSignature;
        }
    }
    if (reg.read().store().isNativeTemplateType(receiverType) && std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOf, call.range(), mnameStr, typeLabel);
        return INVALID_TYPE_ID;
    }
    // R66: кандидаты type-scope расширений для границ типовых параметров метода — из лексической
    // области объявления ограниченной сущности (definition-site).
    BoundExtensionScope boundScope = BoundExtensionScope::forMethod(m_actx, methodInfo);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const auto discardArgsEllipsis = [&]() {
        discardEllipsisElements(rawArgs, false);
        if (explicitReceiver && call.m_args) {
            discardEllipsisElements(*call.m_args, false);
        }
    };
    const bool hasEllipsis = (einfo.form != EllipsisForm::None);
    TypeId funcType = INVALID_TYPE_ID;
    bool bindingDone = false;
    bool anyDefaults = false;
    for (std::size_t i = 0; i < sigs.size(); ++i) {
        if (const CallableParamInfo* info = methodParamInfoAt(methodInfo, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool named = ast::hasNamedArguments(rawArgs);
    std::optional<std::size_t> chosenSourceIndex;
    bool selectionWritten = false;
    // R65 (единый набор кандидатов `x.f(y)` = члены типа ∪ type-scope расширения из области имени
    // типа). Обычные свободные функции через точку не вызываются. Явное расширение с `@[supersede@]`
    // получает уровень `kSupersede` и побеждает заменяемый член; прочие кандидаты ранжируются
    // обычным overload resolution. Только точечная форма без ellipsis.
    if (!staticAccess && !explicitReceiver && !hasEllipsis) {
        ExtensionCandidateSet extSet{};
        if (collectExtensionCandidates(m_actx, mnameStr, receiverType, extSet)) {
            std::vector<const AstNodeBase*> boundDecls;
            appendBoundDeclarations(m_actx, methodInfo, boundDecls);
            for (const ExtensionCandidate& candidate : extSet.entries) {
                boundDecls.push_back(candidate.declarationScope);
            }
            BoundExtensionScope unifiedBoundScope(m_actx, std::move(boundDecls));
            const BoundFreeExtensionProvider unifiedProvider = unifiedBoundScope.provider();
            const std::string whatMember = std::format("method '{}' of type '{}'", mnameStr, typeLabel);
            const std::string whatExt = std::format("function '{}'", mnameStr);
            const std::vector<CallArgSite> argSites = collectCallArgSites(m_actx, rawArgs);
            std::vector<AstNodePtr> fullRawArgs;
            fullRawArgs.reserve(1 + rawArgs.size());
            if (receiverOwner != nullptr) {
                fullRawArgs.push_back(receiverOwner);
            }
            for (const AstNodePtr& a : rawArgs) {
                fullRawArgs.push_back(a);
            }
            CallArgs memberArgs;
            memberArgs.raw = &rawArgs;
            memberArgs.args = argSites;
            CallArgs fullArgs;
            fullArgs.raw = &fullRawArgs;
            fullArgs.args.reserve(1 + argSites.size());
            fullArgs.args.push_back(CallArgSite{receiverType, receiverNode, INVALID_TYPE_ID});
            fullArgs.args.insert(fullArgs.args.end(), argSites.begin(), argSites.end());
            CallCandidateSet all =
                memberUnionExtensionCandidates(reg.read(), &methodInfo, sigs, memberView, methodIo, callerAxes, &memberArgs, extSet, &fullArgs);
            const bool memberCandidatesPresent = !sigs.empty() && !methodInfo.entries.empty();
            CallSite site;
            site.range = call.range();
            site.what = !memberCandidatesPresent ? whatExt : whatMember;
            site.args = !memberCandidatesPresent ? fullArgs : memberArgs;
            site.charSites = callArgCharLiteralSites(m_actx, rawArgs);
            site.bindArguments = named || anyDefaults;
            const CallOutcome out = resolveCallSite(m_actx, site, all.entries, unifiedProvider);
            if (!out.resolved()) {
                return INVALID_TYPE_ID;
            }
            const bool chosenMember = out.methodOwner != INVALID_TYPE_ID;
            if (chosenMember) {
                funcType = out.effectiveSignature();
                chosenSourceIndex = out.sourceIndex;
                const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
                if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                    return INVALID_TYPE_ID;
                }
                selectionWritten = true;
                bindingDone = true;
            } else {
                std::vector<BoundArgument> bound;
                bound.reserve(fullArgs.args.size());
                for (const CallArgSite& arg : fullArgs.args) {
                    if (arg.node != nullptr) {
                        bound.push_back(BoundArgument{arg.node, DeclId{}});
                    }
                }
                const TypeId resultType = m_call.finishCall(call, out, std::move(bound));
                if (resultType == INVALID_TYPE_ID) {
                    return INVALID_TYPE_ID;
                }
                return resultType;
            }
        }
    }
    if (!bindingDone) {
        if (hasEllipsis) {
            if (named || anyDefaults) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAreNot, call.range(), mnameStr);
            } else if (sigs.size() != 1) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOfTypeIs, call.range(), mnameStr, typeLabel);
            } else {
                funcType = sigs.front();
                chosenSourceIndex = 0;
            }
            if ((named || anyDefaults) || sigs.size() != 1) {
                discardArgsEllipsis();
                return INVALID_TYPE_ID;
            }
        } else {
            const std::string what = std::format("method '{}' of type '{}'", mnameStr, typeLabel);
            const bool bindNamedOrDefaults = named || anyDefaults;
            CallCandidateSet candidateSet = methodCallCandidates(
                methodInfo, sigs,
                [&](TypeId sig, std::size_t i) {
                    return i < methodInfo.entries.size() &&
                           callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), sig, memberView, methodInfo.entries[i].decl);
                },
                /*args=*/nullptr, methodIo, callerAxes);
            CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), what, expectedReturn, nullptr, nullptr, bindNamedOrDefaults});
            const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundFreeExtensions);
            if (!out.resolved()) {
                return INVALID_TYPE_ID;
            }
            funcType = out.effectiveSignature();
            chosenSourceIndex = out.sourceIndex;
            const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
            if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                return INVALID_TYPE_ID;
            }
            selectionWritten = true;
            if (bindNamedOrDefaults) {
                bindingDone = true;
            }
        }
    }
    if (funcType == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    EXPECT(chosenSourceIndex.has_value() && *chosenSourceIndex < methodInfo.entries.size() && "method call: chosen overload index is out of range");
    if (!selectionWritten) {
        // Единственная сигнатура с многоточием: выбор перегрузки не требовался, но факт выбора
        // (идентичность/сигнатура/форма) материализуется тем же финишером (R1/R68).
        if (chosenSourceIndex.has_value() && *chosenSourceIndex < methodInfo.entries.size()) {
            const DeclId chosenDecl = methodInfo.entries[*chosenSourceIndex].decl;
            EXPECT(chosenDecl.isValid() && "method call: chosen method has no DeclId (R68)");
            CallOutcome out;
            out.resolution.chosen = funcType;
            out.resolution.effectiveSig = funcType;
            out.decl = chosenDecl;
            out.axes = callerAxes;
            out.methodOwner = methodInfo.owner;
            out.sourceIndex = *chosenSourceIndex;
            out.candidateCount = sigs.size();
            const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
            if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                return INVALID_TYPE_ID;
            }
        }
    }
    const auto* resolvedFd = reg.read().store().getTypeDataAs<FunctionTypeData>(funcType);
    if (einfo.form != EllipsisForm::None) {
        if (!validateEllipsis(einfo, call, m_actx, "call arguments")) {
            discardArgsEllipsis();
            return INVALID_TYPE_ID;
        }
        if (!explicitReceiver) {
            if (!expandCallEllipsis(call, m_actx, einfo, resolvedFd->paramTypes, resolvedFd->variadicType != INVALID_TYPE_ID)) {
                return INVALID_TYPE_ID;
            }
        } else {
            if (!expandCallEllipsisList(declaredArgs, m_actx, einfo, resolvedFd->paramTypes, resolvedFd->variadicType != INVALID_TYPE_ID, call)) {
                discardArgsEllipsis();
                return INVALID_TYPE_ID;
            }
            if (call.m_args && !call.m_args->empty()) {
                std::vector<AstNodePtr> rebuilt;
                rebuilt.reserve(1 + declaredArgs.size());
                rebuilt.push_back((*call.m_args)[0]);
                rebuilt.insert(rebuilt.end(), declaredArgs.begin(), declaredArgs.end());
                *call.m_args = std::move(rebuilt);
            }
        }
    }
    if (explicitReceiver && !call.callResolution.hasBoundArguments()) {
        std::vector<BoundArgument> nodes;
        nodes.reserve(rawArgs.size());
        for (const AstNodePtr& a : rawArgs) {
            const AstNodeBase* value = a.get();
            if (value != nullptr && value->is<CallArgument>()) {
                value = value->as<CallArgument>()->m_value.get();
            }
            if (value != nullptr) {
                nodes.push_back(BoundArgument{value, DeclId{}});
            }
        }
        call.callResolution.setBoundArguments(std::move(nodes));
    }
    m_container.materializeCallArrayLiterals(call, funcType);
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(funcType);
    EXPECT(fd && "handleMethodCall: method signature is not a function type");
    if (!bindingDone && einfo.form == EllipsisForm::None && sigs.size() == 1) {
        const std::size_t nargs = rawArgs.size();
        const bool variadic = fd->variadicType != INVALID_TYPE_ID;
        const bool arityOk = variadic ? nargs >= fd->paramTypes.size() : nargs == fd->paramTypes.size();
        if (!arityOk) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOfType, call.range(), mnameStr, typeLabel, fd->paramTypes.size(), nargs);
            return INVALID_TYPE_ID;
        }
    }
    checkNonConstNativeRefArguments(m_actx, call, funcType);
    return fd->returnType;
}

} // namespace trust
