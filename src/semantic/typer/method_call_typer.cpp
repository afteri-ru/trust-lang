// Типизация вызова метода: поиск сигнатур, выбор перегрузки, привязка аргументов, многоточие и
// тип результата. Доступ к объекту остаётся в `AccessResolver`.
#include "semantic/typer/method_call_typer.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/typer/member_access.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_binding.hpp"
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
void MethodCallTyper::typeMethodCall(Binary& n) {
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
    if (!methodInfo) {
        const std::string tname = std::string(reg.read().printer().typeNameOf(objType));
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNo, n.range(), tname, mname);
        if (call.m_args) {
            discardEllipsisElements(*call.m_args, false);
        }
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    // C++-доступ: private/protected метод доступен только из тела владельца (protected — и его
    // наследников). Перегрузки одного имени делят уровень объявления — берём первый слот.
    if (!methodInfo->entries.empty()) {
        checkMemberAccess(m_actx, n.range(), methodInfo->owner, objType, methodInfo->entries.front().access, mname);
    }
    // Const-корректность (11.0b): мутирующий (не-const) МЕТОД TRUST-типа на const-получателе
    // невыразим в C++ (эмитировалось `(a).bump()` от const-объекта = невалидный C++). Нативные
    // методы не проверяем: trust-интерфейс может не нести `^`, а фактический C++-метод — const.
    if (!staticAccess && !methodInfo->isNative && n.m_left != nullptr && !methodInfo->key.isConst && m_actx.facts().exprState(*n.m_left).isConst()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstMethodMutatingCall, n.range(), mname);
    }
    // МЕТОД - НАБОР сигнатур (перегрузки). Эффективные сигнатуры (подстановка T→Elem для
    // контейнеров и типовых аргументов native-template) строит ЕДИНЫЙ примитив слоя types.
    // C++-суффикс метода берётся из methodInfo->entries по индексу кандидата: у инстанса
    // record-шаблона suffixes скопированы с шаблона (методы - те же объявления), поэтому
    // совпадают с именем члена в C++.
    const TypeId canonicalObj = reg.read().store().desugaredTypeId(objType);
    if (const auto instance = reg.read().store().instanceOf(canonicalObj); instance.has_value()) {
        const auto tmplMethods = reg.read().methods().findMethodInfo(instance->templateOf, mname);
        EXPECT(tmplMethods.has_value() && tmplMethods->entries.size() == methodInfo->entries.size() &&
               "method set of a record template instance must be declared on its template");
    }
    const std::vector<TypeId> sigs = effectiveMethodSignatures(reg, memberView, *methodInfo);
    if (reg.read().store().isNativeTemplateType(objType) && std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOf, n.range(), mname, reg.read().printer().typeNameOf(objType));
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }

    // Выбор сигнатуры. Перегрузку/конверсии аргументов разрешает АНАЛИЗАТОР ВСЕГДА (в т.ч. при
    // единственной сигнатуре и для нативных методов): ошибка типа аргумента диагностируется здесь,
    // а не C++-слоем. Многоточие (материализация аргументов) допустимо только при единственной
    // сигнатуре.
    const bool hasEllipsis = (einfo.form != EllipsisForm::None);
    TypeId funcType = INVALID_TYPE_ID;
    bool bindingDone = false;
    bool anyDefaults = false;
    for (std::size_t i = 0; i < sigs.size(); ++i) {
        if (const CallableParamInfo* info = methodParamInfoAt(*methodInfo, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool named = hasNamedArguments(call);
    if (named || anyDefaults) {
        if (hasEllipsis) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAreNot, call.range(), mname);
            discardEllipsisElements(*call.m_args, false);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        const std::string what = std::format("method '{}' of type '{}'", mname, reg.read().printer().typeNameOf(objType));
        const std::vector<AstNodePtr> emptyArgs;
        const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
        BoundCandidateSet gathered =
            gatherBoundCandidates(m_actx, rawArgs, sigs, [&](std::size_t idx, TypeId) { return methodParamInfoAt(*methodInfo, idx); }, what);
        auto& candidates = gathered.candidates;
        auto& boundArgs = gathered.bound;
        if (candidates.empty()) {
            reportBoundCandidatesFailure(m_actx, call.range(), gathered, sigs, what);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
        if (r.chosen == INVALID_TYPE_ID) {
            reportBoundResolutionFailure(m_actx, call.range(), r, sigs, what);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        funcType = r.chosen;
        // bound-аргументы и суффикс - ПО ИНДЕКСУ кандидата (два объявления могут делить TypeId).
        EXPECT(r.chosenIndex < boundArgs.size() && "method call: chosen candidate index is out of range");
        call.boundArgs = boundArgumentNodes(boundArgs[r.chosenIndex]);
        bindingDone = true;
    }
    if (!bindingDone) {
        if (sigs.size() == 1 && hasEllipsis) {
            // Многоточие: сигнатура известна до материализации аргументов (позиции не разрешаются
            // по типам). Проверка типов выполняется после разворота списка (ниже).
            funcType = sigs.front();
        } else {
            if (hasEllipsis) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOfTypeIs, call.range(), mname,
                                                reg.read().printer().typeNameOf(objType));
                discardEllipsisElements(*call.m_args, false);
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                return;
            }
            const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
            const std::string what = std::format("method '{}' of type '{}'", mname, reg.read().printer().typeNameOf(objType));
            // Метод с типовыми параметрами (в т.ч. СКРЫТЫМ параметром набора-параметра):
            // резолвим с УНИФИКАЦИЕЙ типовых параметров (как свободные generic-функции) — иначе
            // скрытый параметр набора не выводится и вызов не разрешается. Остальные методы —
            // прежнее позиционное разрешение.
            bool methodIsGeneric = false;
            for (const TypeId sig : sigs) {
                if (!templateParamsNeedingDeduction(reg.read(), sig, memberView).empty()) {
                    methodIsGeneric = true;
                    break;
                }
            }
            if (methodIsGeneric) {
                const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(), what, callArgCharLiterals(m_actx, call),
                                                                              callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
                if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                funcType = r.effectiveSig;
            } else {
                const OverloadResolution r = resolveCallOverload(m_actx, sigs, argTypes, call.range(), what, callArgCharLiterals(m_actx, call),
                                                                 callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
                if (r.chosen == INVALID_TYPE_ID) {
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                    return;
                }
                funcType = r.chosen;
            }
        }
    }

    // ЭФФЕКТИВНАЯ сигнатура вызова — владелец материализации `CallExpr::argCasts` (как у свободных
    // вызовов): без неё кодоген не получит цели приведений аргументов.
    call.resolvedSignature = funcType;
    m_container.materializeCallArrayLiterals(call, funcType);

    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(funcType);
    EXPECT(fd && "handleMethodCall: method signature is not a function type");
    const size_t nargs = call.m_args ? call.m_args->size() : 0;
    if (einfo.form != EllipsisForm::None) {
        // ЕДИНЫЙ примитив (как у вызовов функций): структурные правила + capacity/типы +
        // МАТЕРИАЛИЗАЦИЯ списка аргументов (кодоген многоточия не видит).
        if (!validateEllipsis(einfo, call, m_actx, "call arguments")) {
            discardEllipsisElements(*call.m_args, false);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
        if (!expandCallEllipsis(call, m_actx, einfo, fd->paramTypes, fd->variadicType != INVALID_TYPE_ID)) {
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
    } else if (!bindingDone && sigs.size() == 1) {
        // Единственная сигнатура: арность проверяется здесь ТЕМ ЖЕ правилом, что и в
        // resolveCall (variadic допускает хвост, фиксированная сигнатура - строгое равенство);
        // у набора арность проверяет резолвер.
        const bool variadic = fd->variadicType != INVALID_TYPE_ID;
        const bool arityOk = variadic ? nargs >= fd->paramTypes.size() : nargs == fd->paramTypes.size();
        if (!arityOk) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOfType, call.range(), mname, reg.read().printer().typeNameOf(objType),
                                            fd->paramTypes.size(), nargs);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
    }
    checkNonConstNativeRefArguments(m_actx, call, funcType);
    n.resultType = n.commonType = QualType::fromTypeId(fd->returnType);
    m_actx.facts().setExprType(&n, fd->returnType);
}

} // namespace trust
