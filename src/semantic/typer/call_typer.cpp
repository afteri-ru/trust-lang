// Типизация вызовов: формат-строки, выбор перегруженной/шаблонной сигнатуры,
// привязка аргументов и материализация многоточия. Выделено из ExprTyper как
// отдельная зона ответственности.
#include "types/type_read.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/solver.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/call.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "semantic/ref/ref_kind.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include <array>
#include "utils/strings.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include <algorithm>
#include <format>
#include <optional>
#include <string>

namespace trust {

namespace {
bool isStaticMemberSymbol(const Symbol& sym) {
    return sym.storage == Storage::Static && sym.decl != nullptr && sym.decl->is<FuncDecl>() && utils::isStaticName(sym.name);
}

/// Типовые аргументы вызова в порядке ОБЪЯВЛЕНИЯ (для явного `f<T...>(...)`): проекция привязок
/// вывода. Общая для свободных generic-функций и generic-статических членов.
void materializeResolvedTemplateArgs(AnalysisContext& actx, CallExpr& call, const FuncDecl& fdecl, const TemplateBindings& bindings) {
    if (!fdecl.m_templateParams.has_value()) {
        return;
    }
    for (const auto& tp : *fdecl.m_templateParams) {
        if (!tp || !tp->is<ArgNode>()) {
            continue;
        }
        // Value-параметр (`<N:Int32>`) не типовой: в списке типовых аргументов вызова его нет.
        if (tp->as<ArgNode>()->isValueTemplateParam) {
            continue;
        }
        // Единый путь: тот же TypeId параметра (с границей `T:Bound`), что и в scope сигнатуры.
        const TypeId pid = semantic::templateParamTypeId(actx.types(), actx.registry(), static_cast<const ArgNode&>(*tp), INVALID_TYPE_ID, 0, 0);
        for (const auto& b : bindings) {
            if (b.param != pid) {
                continue;
            }
            if (b.isPack) {
                call.resolvedTemplateArgs.insert(call.resolvedTemplateArgs.end(), b.types.begin(), b.types.end());
            } else if (!b.types.empty()) {
                call.resolvedTemplateArgs.push_back(b.types.front());
            }
            break;
        }
    }
}

} // namespace

void CallTyper::failCall(CallExpr& call) const {
    // Единая точка отказа вызова: диагностику к этому моменту уже выдал вызывающий код.
    m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
}

// Типизация вызова: проверка формата, результат функции/лямбды, чтение аргументов, многоточие.
// Вызов значения функционального типа: std::function не хранит имена/default-значения,
// поэтому допустимы только позиционные аргументы; арность/типы проверяет анализатор
// (C++-ошибка не является диагностикой компилятора TrustLang). Default-значения лямбды
// доступны только при НЕМЕДЛЕННОМ вызове inline-лямбды (directLambda != nullptr): в
// функциональный тип они не входят.
void CallTyper::checkFunctionValueCall(CallExpr& call, const FunctionTypeData& fd, const FuncDecl* directLambda) {
    if (hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedArgumentsAreNot, call.range());
        failCall(call);
        return;
    }
    const std::size_t provided = call.m_args ? call.m_args->size() : 0;
    const bool variadic = fd.variadicType != INVALID_TYPE_ID;
    // Значение-лямбда может объявлять default-аргументы, но `std::function` их стирает:
    // через переменную/параметр требуется полная арность. Только немедленный inline-вызов
    // (directLambda) использует default-значения самого объявления лямбды.
    std::size_t minArgs = fd.paramTypes.size();
    if (directLambda != nullptr && directLambda->m_params) {
        std::size_t required = 0;
        for (const auto& p : *directLambda->m_params) {
            if (!p || p->kind() != ParserToken::Kind::ArgNode || isVariadicParamMarker(p.get())) {
                continue;
            }
            if (p->as<ArgNode>()->m_value == nullptr) {
                ++required;
            }
        }
        minArgs = std::min(minArgs, required);
    }
    if (!variadic && provided < minArgs) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionalValue, call.range(), minArgs, provided);
        failCall(call);
        return;
    }
    if (!variadic && provided > fd.paramTypes.size()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionalValueExpects, call.range(), fd.paramTypes.size(), provided);
        failCall(call);
        return;
    }
    if (variadic && provided < fd.paramTypes.size()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionalValue, call.range(), fd.paramTypes.size(), provided);
        failCall(call);
        return;
    }
    const TypeReadModel& reg = m_actx.ctx().readTypes();
    if (call.m_args) {
        for (std::size_t i = 0; i < call.m_args->size(); ++i) {
            const AstNodePtr& arg = (*call.m_args)[i];
            if (!arg) {
                continue;
            }
            const TypeId argType = m_actx.facts().exprType(*arg);
            const TypeId paramType = i < fd.paramTypes.size() ? fd.paramTypes[i] : fd.variadicType;
            if (paramType == INVALID_TYPE_ID) {
                continue; // нетипизированный параметр лямбды: C++-параметр `Any`
            }
            if (overloadConversionRank(reg, argType, paramType) == conversion_rank::kNotViable) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentOf, arg->range(), i + 1,
                                                argType == INVALID_TYPE_ID ? std::string("unknown") : reg.printer().typeNameOf(argType),
                                                reg.printer().typeNameOf(paramType));
                failCall(call);
                return;
            }
        }
    }
    m_actx.facts().setExprType(&call, fd.returnType);
}
bool CallTyper::typeGenericCallable(CallExpr& call, TypeId signature, const FuncDecl* directLambda) {
    const std::string what = directLambda != nullptr ? std::string("generic lambda") : std::string("generic function value");
    if (hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamed, call.range(), what);
        failCall(call);
        return true;
    }
    if (const EllipsisInfo einfo = scanCallEllipsis(call); einfo.form != EllipsisForm::None) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsis, call.range(), what);
        discardEllipsisElements(*call.m_args, false);
        failCall(call);
        return true;
    }
    if (directLambda != nullptr && directLambda->m_params) {
        for (const auto& p : *directLambda->m_params) {
            if (p && p->kind() == ParserToken::Kind::ArgNode && p->as<ArgNode>()->m_value != nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefault, call.range(), what);
                failCall(call);
                return true;
            }
        }
    }
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    const std::array<TypeId, 1> sigs{signature};
    const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(), what, callArgCharLiterals(m_actx, call));
    if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
        failCall(call);
        return true;
    }
    call.resolvedSignature = r.effectiveSig;
    const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(r.effectiveSig);
    EXPECT(fd != nullptr && "generic callable: instantiated signature must be a function type");
    m_actx.facts().setExprType(&call, fd->returnType);
    return true;
}

void CallTyper::typeCallNode(CallExpr& call) {
    // Потоковые атрибуты: аргумент параметра `@[thread]` обязан быть ссылкой на функцию/лямбдой,
    // а её ссылочные параметры — с `@[thread_safe]` (semantic/ref/thread_check). Проверка
    // пост-порядковая: аргументы (в т.ч. `& fn`) уже разрешены/типизированы.
    checkThreadCallArgs(m_actx, call);
    // `optional` — квалификатор объявления (параметр функции), не аргумента вызова:
    // маркер `?`/`@[optional]` у аргумента — явная ошибка (не молчаливое игнорирование).
    if (call.m_args) {
        for (const auto& a : *call.m_args) {
            if (a && a->as_attr() && a->as_attr()->has_attr(m_actx.ctx().attrs(), attr::Optional)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOptionalMarker, a->range());
            }
        }
    }
    // Строка-формат `"{}"(args)` / `'{}'(args)`: callee - строковый литерал. Результат -
    // строка той же ширины (StrWChar/StrChar), как у литерала. + компиляйт-тайм проверка.
    if (call.m_callee && (call.m_callee->kind() == ParserToken::Kind::StrWChar || call.m_callee->kind() == ParserToken::Kind::StrChar)) {
        const bool wide = call.m_callee->kind() == ParserToken::Kind::StrWChar;
        const TypeId t = m_actx.ctx().readTypes().getType(wide ? type::StrWChar : type::StrChar);
        if (t != INVALID_TYPE_ID) {
            m_actx.facts().setExprState(&call, QualType::fromTypeId(t).withInferred());
        }
        checkFormatStringArgs(call);
        return;
    }
    // printf-формат (атрибут @[format]) - проверка типов аргументов (пост-порядково).
    checkPrintFormatFamily(call);
    checkFormatArgs(call);
    // Обычный вызов пользовательской функции: типизируем результат возвращаемым типом
    // сигнатуры (как handleMethodCall для методов). Это чинит `p := f(10)` → int32_t.
    // Метод-вызов obj.method(args) обрабатывается отдельно (analyzeAccess/handleMethodCall). Если тип не резолвится - остаётся Any.
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        if (const Symbol* s = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee))) {
            const FuncDecl* fdecl = (s->decl && s->decl->is<FuncDecl>()) ? s->decl->as<FuncDecl>() : nullptr;
            // Нативная функция (`%name` / импорт-алиас `name := %native` / нативный шаблон-тип):
            // перегрузку и конверсии аргументов разрешает C++-слой - типы заданы явно нативными,
            // имя символа фиксировано внешней библиотекой (не манглируется).
            // ВАЖНО: шаблонный native-import (`<T> run(...) := %...`) сюда НЕ входит - его
            // типовые параметры обязана вывести семантика (иначе результат останется `T`).
            const bool genericImport = fdecl != nullptr && fdecl->isNativeImport() && fdecl->m_templateParams.has_value();
            const bool nativeFunc = fdecl != nullptr && !genericImport && fdecl->isNativeImport();
            // Статический член нативного класса: имя фиксировано внешней библиотекой (не
            // манглируется), но арность/типы/выбор overload'а проверяет анализатор.
            if (isStaticMemberSymbol(*s)) {
                typeStaticMemberCall(call, *s);
                return;
            }
            if (nativeFunc) {
                if (typeNativeCall(call, *s, fdecl)) {
                    return;
                }
            }
            if (fdecl != nullptr && !nativeFunc) {
                if (typeTrustFunctionCall(call, *s, fdecl)) {
                    return;
                }
            } else if (fdecl == nullptr) {
                // Вызов ЗНАЧЕНИЯ (переменная/параметр-лямбда): closure-тип несёт сигнатуру
                // call-оператора; generic-лямбда распознаётся по TemplateParam-вхождениям в ней.
                const auto& store = m_actx.ctx().readTypes().store();
                const TypeId valueType = s->type.getTypeId();
                if (store.isClosureType(valueType)) {
                    const TypeId signature = store.closureSignatureOf(valueType);
                    std::vector<TypeId> templateParams;
                    collectTemplateParams(m_actx.ctx().readTypes(), signature, templateParams);
                    if (!templateParams.empty()) {
                        typeGenericCallable(call, signature, nullptr);
                    } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                        checkFunctionValueCall(call, *fd);
                    }
                } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(valueType)) {
                    checkFunctionValueCall(call, *fd);
                }
            } else if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(s->type.getTypeId())) {
                // Нативная функция (C++-конверсии аргументов делегированы C++): только тип результата.
                m_actx.facts().setExprType(&call, fd->returnType);
            }
            // Конструктор по ИМЕНИ ТИПА (`Point(...)`, `MyStr(...)`): результат конструкции - сам тип.
            // Кодогенерация читает тип левого операнда доступа (`Point().field`) из
            // `CallExpr::resultState`; без материализации тип неизвестен, и доступ к полю уходил бы
            // в словарный путь (`.at()`). Шаблонные типы исключены: их тип-цель выводится контекстом
            // (`coerceTemplateCtor`) либо остаётся CTAD (`Box(...)`).
            TypeId denoted = call.m_callee->as<IdentName>()->resolvedTypeId;
            if (denoted == INVALID_TYPE_ID) {
                denoted = m_actx.types().typeNameOfSymbol(*s);
            }
            if (denoted != INVALID_TYPE_ID) {
                const TypeReadModel& reg = m_actx.ctx().readTypes();
                const TypeId d = reg.store().desugaredTypeId(denoted);
                if ((reg.store().isRecordType(d) && !reg.store().isRecordTemplate(d)) || reg.store().isNativeClassType(d)) {
                    m_actx.facts().setExprType(&call, d);
                    // Char/StrChar: ctor-вызов типа с односимвольным строковым литералом разрешается
                    // ЕДИНЫМ резолвером (тот же tie-break, что у свободных функций), поэтому `C("Z")`
                    // выбирает ctor-`Char`; выбранная сигнатура задаёт приведение аргумента
                    // (`materializeArgCasts`). Прочие ctor-вызовы остаются на разрешении C++.
                    resolveConstructorCharLiteralCall(call, *s, d);
                }
            }
        }
    }
    // CTAD для конструктора абстрактного нативного шаблона с ОДНИМ аргументом-источником
    // (`Iter*(c)`, view-конструкторы): callee-тип резолвим из resolvedTypeId, символа ИЛИ имени типа
    // (на этапе типизации resolvedTypeId может быть ещё не проставлен); типовой параметр выводим
    // ЕДИНЫМ путём — из объявленного члена-типа `value_type` источника (types/call/template_instance).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident && call.m_args && !call.m_args->empty()) {
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        TypeId calleeT = INVALID_TYPE_ID;
        if (const auto* ident = call.m_callee->as<IdentName>()) {
            calleeT = ident->resolvedTypeId;
        }
        if (calleeT == INVALID_TYPE_ID) {
            if (const Symbol* sym = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee))) {
                calleeT = m_actx.types().typeNameOfSymbol(*sym);
            }
        }
        if (calleeT == INVALID_TYPE_ID) {
            if (const auto named = reg.findType(requiredText(*call.m_callee))) {
                calleeT = *named;
            }
        }
        const TypeId d = calleeT != INVALID_TYPE_ID ? reg.store().desugaredTypeId(calleeT) : INVALID_TYPE_ID;
        if (d != INVALID_TYPE_ID && reg.store().isNativeTemplateType(d) && reg.store().nativeTemplateArgs(d).empty()) {
            // Типы фактических аргументов (разворачиваем ArgNode-обёртку).
            std::vector<TypeId> argTypes;
            argTypes.reserve(call.m_args->size());
            for (std::size_t i = 0; i < call.m_args->size(); ++i) {
                const AstNodeBase* argVal = (*call.m_args)[i].get();
                if (argVal != nullptr && argVal->kind() == ParserToken::Kind::ArgNode) {
                    argVal = argVal->as<ArgNode>()->m_value.get();
                }
                argTypes.push_back(argVal != nullptr ? m_actx.facts().exprType(*argVal) : INVALID_TYPE_ID);
            }
            // ЕДИНЫЙ вход вывода инстанса нативного шаблона из конструктора (types/call/template_instance):
            // элемент источника по `value_type` (итераторы) ЛИБО позиционный вывод (`pair(k,v)`).
            // Попытка — только при позиционно выводимой арности (N аргументов = N типовых параметров);
            // иначе вызов не является CTAD-конструктором шаблона — обычное разрешение (чёткая ошибка).
            const std::size_t argCount = argTypes.size();
            if (isPositionalCtorDeduction(reg.store(), d, argCount)) {
                const TypeId instance = deduceNativeTemplateCtorInstance(reg, m_actx.registry().interner(), d, argTypes);
                if (instance != INVALID_TYPE_ID) {
                    call.resultType = instance; // тип-цель конструктора шаблона (его читает кодоген)
                    m_actx.facts().setExprType(&call, instance);
                } else {
                    // Не выводится объявленным протоколом (value_type источника / позиционная арность) —
                    // ошибка АНАЛИЗАТОРА (fail-closed, R9/R55): не отдаём невалидный вход целевому C++.
                    std::string argList;
                    for (const TypeId t : argTypes) {
                        if (!argList.empty()) {
                            argList += ", ";
                        }
                        argList += (t == INVALID_TYPE_ID) ? std::string("?") : std::string(reg.printer().typeNameOf(t));
                    }
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTheIterableElement, call.range(),
                                                    std::string(reg.store().nameOf(d)), argList);
                    failCall(call);
                }
            }
        }
    }
    // Немедленный вызов лямбды `( lambda )(args)`: callee - не идентификатор, а лямбда-выражение.
    // Арность/типы проверяются тем же путём, что у вызова значения; default-значения
    // inline-лямбды здесь ДОСТУПНЫ (C++ использует их при прямом вызове).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::FuncDecl) {
        const auto& lambda = *call.m_callee->as<FuncDecl>();
        const auto& store = m_actx.ctx().readTypes().store();
        const TypeId ct = m_actx.facts().exprType(*call.m_callee);
        if (store.isClosureType(ct)) {
            const TypeId signature = store.closureSignatureOf(ct);
            std::vector<TypeId> templateParams;
            collectTemplateParams(m_actx.ctx().readTypes(), signature, templateParams);
            if (!templateParams.empty()) {
                typeGenericCallable(call, signature, &lambda);
            } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                checkFunctionValueCall(call, *fd, &lambda);
            }
        } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(ct)) {
            // Обычная лямбда — мономорфный функциональный тип (IIFE `( lambda )(args)`).
            checkFunctionValueCall(call, *fd, &lambda);
        }
    }
    if (typeCallOperator(call)) {
        return;
    }
    // Чтение значения в АРГУМЕНТЕ вызова: вариативные/слабо-типизированные цели (напр. `@print`)
    // не проверяют типы аргументов, поэтому чтение неинициализированной переменной-аргумента не
    // пришло бы через типизацию аргумента. Принудительно резолвим каждый аргумент-Ident как
    // value-read (репорт-дедуп на узле внутри exprType). Составные аргументы уже прочитаны
    // при своей типизации (вложенные операнды) — здесь только верхний слой-Ident.
    if (call.m_args) {
        for (const auto& a : *call.m_args) {
            if (a && a->kind() == ParserToken::Kind::Ident) {
                const TypeId _argRead = m_actx.facts().exprType(*a);
                (void)_argRead; // [[nodiscard]]; результат не нужен — важна проверка чтения
            }
        }
    }
    // Многоточие `f(a, ... expr ...)` / `f(a, ...)`: структурные правила + разворот списка
    // аргументов ЕДИНЫМ примитивом (semantic/ellipsis) - кодоген многоточия не видит.
    analyzeCallFilling(call);
    return;
}

// Char/StrChar: ctor-вызов типа с односимвольным строковым литералом разрешается ЕДИНЫМ резолвером
// (тот же tie-break, что у свободных функций) — `C("Z")` выбирает ctor-`Char`. Выбранная сигнатура
// задаёт приведение аргумента (`materializeArgCasts`). Прочие ctor-вызовы C++ разрешает сам.
void CallTyper::resolveConstructorCharLiteralCall(CallExpr& call, const Symbol& symbol, TypeId denotedCanonical) {
    const AstNodeBase* decl = symbol.decl;
    // `C ::= :Class {...}` — это `TypeDecl` (Binary: left = имя, right = запись типа); саму запись
    // берём из правого узла. Нативные/иные объявления без записи — не ctor-контейнеры.
    if (decl != nullptr && decl->kind() == ParserToken::Kind::TypeDecl) {
        const auto* alias = decl->as<Binary>();
        decl = (alias != nullptr) ? alias->m_right.get() : nullptr;
    }
    if (decl == nullptr || decl->kind() != ParserToken::Kind::StructDecl || !call.m_args) {
        return;
    }
    const std::vector<TypeId> charLiterals = callArgCharLiterals(m_actx, call);
    const bool hasCharLiteral = std::any_of(charLiterals.begin(), charLiterals.end(), [](TypeId id) { return id != INVALID_TYPE_ID; });
    if (!hasCharLiteral) {
        return;
    }
    const auto& rec = static_cast<const RecordDecl&>(*decl);
    const std::vector<AstNodePtr>* members = rec.body();
    if (members == nullptr) {
        return;
    }
    const std::string_view recName = rec.text();
    std::vector<TypeId> ctorSigs;
    for (const auto& member : *members) {
        if (!member || member->kind() != ParserToken::Kind::FuncDecl) {
            continue;
        }
        const auto& fn = static_cast<const FuncDecl&>(*member);
        if (fn.text() != recName) {
            continue;
        }
        const TypeId sig = m_actx.types().buildFuncType(fn);
        if (sig != INVALID_TYPE_ID) {
            ctorSigs.push_back(sig);
        }
    }
    if (ctorSigs.empty()) {
        return;
    }
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    const std::string what = std::format("constructor of '{}'", m_actx.ctx().readTypes().printer().typeNameOf(denotedCanonical));
    const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, ctorSigs, argTypes, call.range(), what, charLiterals);
    if (r.chosen != INVALID_TYPE_ID && r.effectiveSig != INVALID_TYPE_ID) {
        call.resolvedSignature = r.effectiveSig;
    }
}

// Вызов TrustLang-функции по имени: набор перегрузок, named/default binding, многоточие,
// generic-унификация и метаданные узла. true - вызов обработан (успех или диагностика),
// вызывающему нужно вернуться; false - это не вызов TrustLang-функции.
bool CallTyper::typeTrustFunctionCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl) {
    // TrustLang-функция: перегрузку разрешает АНАЛИЗАТОР ВСЕГДА (в т.ч. при единственной
    // сигнатуре) - выбор сигнатуры, тип результата и допустимость аргументов определяет
    // компилятор, а не C++-слой. Набор из одной сигнатуры - вырожденный случай.
    std::vector<TypeId> sigs = overloadSignatures(s);
    const EllipsisInfo einfo = scanCallEllipsis(call);
    bool anyDefaults = false;
    for (std::size_t i = 0; i < sigs.size(); ++i) {
        if (const CallableParamInfo* info = overloadParamInfoAt(s, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool named = hasNamedArguments(call);
    if ((named || anyDefaults) && fdecl->m_templateParams.has_value()) {
        // Generic-функция: binding по именам/defaults выполняется ДО унификации шаблонов. Для набора
        // перегрузок типы default-выражений у кандидатов могут различаться; поддержана одна сигнатура
        // (явная диагностика вместо тихого выбора).
        if (sigs.size() != 1) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArguments, call.range(), requiredText(*call.m_callee));
            failCall(call);
            return true;
        }
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAre, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
            return true;
        }
        const std::string what = std::format("function '{}'", requiredText(*call.m_callee));
        const std::vector<AstNodePtr> emptyArgs;
        const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
        const CallableParamInfo* info = overloadParamInfoAt(s, 0);
        EXPECT(info != nullptr && "generic trust function must carry parameter metadata");
        std::string bindError;
        auto bound = bindCallArguments(m_actx, rawArgs, *info, false, what, &bindError);
        if (!bound) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, call.range(), what, bindError);
            failCall(call);
            return true;
        }
        std::vector<TypeId> argumentTypes;
        argumentTypes.reserve(bound->args.size());
        for (const BoundArg& arg : bound->args) {
            argumentTypes.push_back(arg.type);
        }
        const std::array<TypeId, 1> genericSigs{sigs.front()};
        const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, genericSigs, argumentTypes, call.range(), what);
        if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
            failCall(call);
            return true;
        }
        call.boundArgs = boundArgumentNodes(*bound);
        call.resolvedSignature = r.effectiveSig;
        materializeQualifiedCallee(call, s, 0);
        materializeResolvedTemplateArgs(m_actx, call, *fdecl, r.bindings);
        const auto* chosenFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(r.effectiveSig);
        m_actx.facts().setExprType(&call, chosenFd != nullptr ? chosenFd->returnType : INVALID_TYPE_ID);
        return true;
    }
    if ((named || anyDefaults) && !fdecl->m_templateParams.has_value()) {
        // Binding именованных/default аргументов. Generic-функции отложены: для них нужна
        // унификация шаблонов по bound-аргументам (отдельный этап).
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAre, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
            return true;
        }
        const std::string what = std::format("function '{}'", requiredText(*call.m_callee));
        const std::vector<AstNodePtr> emptyArgs;
        const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
        BoundCandidateSet gathered = gatherBoundCandidates(m_actx, rawArgs, sigs, [&](std::size_t idx, TypeId) { return overloadParamInfoAt(s, idx); }, what);
        auto& candidates = gathered.candidates;
        auto& boundArgs = gathered.bound;
        if (candidates.empty()) {
            reportBoundCandidatesFailure(m_actx, call.range(), gathered, what);
            failCall(call);
            return true;
        }
        const OverloadResolution r = resolveCall({m_actx.registry().read(), m_actx.registry().interner()}, candidates);
        if (r.chosen == INVALID_TYPE_ID) {
            reportBoundResolutionFailure(m_actx, call.range(), r, what);
            failCall(call);
            return true;
        }
        const TypeId chosen = r.chosen;
        // bound-аргументы выбираются ПО ИНДЕКСУ: два объявления могут делить один
        // TypeId (позиционная identity), поэтому сравнение сигнатур неоднозначно.
        EXPECT(r.chosenIndex < boundArgs.size() && "call: chosen candidate index is out of range");
        call.boundArgs = boundArgumentNodes(boundArgs[r.chosenIndex]);
        call.resolvedSignature = chosen;
        materializeQualifiedCallee(call, s, r.chosenIndex);
        const auto* chosenFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(chosen);
        m_actx.facts().setExprType(&call, chosenFd != nullptr ? chosenFd->returnType : INVALID_TYPE_ID);
        return true;
    }
    if (einfo.form != EllipsisForm::None) {
        // Многоточие в аргументах: позиции заполняются/повторяются - разрешать по типам
        // аргументов нельзя. Допустимо только при ЕДИНСТВЕННОЙ сигнатуре; материализацию
        // списка выполняет analyzeCallFilling (по resolvedSignature ниже).
        if (fdecl->m_templateParams.has_value()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsisIn, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
        } else if (sigs.size() == 1) {
            call.resolvedSignature = sigs.front();
            materializeQualifiedCallee(call, s, 0);
            if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sigs.front())) {
                m_actx.facts().setExprType(&call, fd->returnType);
            }
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionIs, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
        }
    } else {
        const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
        OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(),
                                                                std::format("function '{}'", requiredText(*call.m_callee)), callArgCharLiterals(m_actx, call));
        if (r.chosen != INVALID_TYPE_ID) {
            // Эффективная сигнатура вызова: подставленные типы, пак развёрнут.
            // Имя/суффикс — от ОБЪЯВЛЕННОЙ (r.chosen).
            if (r.effectiveSig == INVALID_TYPE_ID) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotSubstitute, call.range());
                failCall(call);
                return true;
            }
            call.resolvedSignature = r.effectiveSig;
            materializeQualifiedCallee(call, s, r.chosenIndex);
            // Типовые аргументы в порядке объявления (для явного `c_f<T...>(...)`).
            materializeResolvedTemplateArgs(m_actx, call, *fdecl, r.bindings);
            const auto* effectiveFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(r.effectiveSig);
            EXPECT(effectiveFd != nullptr && "resolved call signature must be a function type");
            m_actx.facts().setExprType(&call, effectiveFd->returnType);
        } else {
            failCall(call);
        }
    }
    return false;
}

// Вызов значения record/native-класса с объявленным оператором `()` (набор сигнатур,
// перегрузка/арность/многоточие, результат). true - обработка ПРЕРВАНА диагностикой
// (вызывающий обязан вернуться); false - вызова оператора нет либо он успешно типизирован
// (общие проверки аргументов выполняются ниже).
bool CallTyper::typeCallOperator(CallExpr& call) {
    // Вызов ЗНАЧЕНИЯ record/native-класса с объявленным оператором `()`: результат = его
    // returnType, арность/многоточие проверяются как у метода. Без `()` - явная ошибка
    // (не откладываем на C++). Не перехватываем: (1) именованные функции/значения
    // функционального типа (обработаны выше), (2) вызов-КОНСТРУКТОР по имени типа (`MyStr(...)`).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        TypeSystem& reg = m_actx.registry();
        const Symbol* calleeSym = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee));
        // Callee обозначает тип — материализованный факт (`IdentName::resolvedTypeId`); если обход
        // ещё не записал его, используем уже разрешённый символ (shadowing учитывается).
        TypeId calleeType = call.m_callee->as<IdentName>()->resolvedTypeId;
        if (calleeType == INVALID_TYPE_ID && calleeSym != nullptr) {
            calleeType = m_actx.types().typeNameOfSymbol(*calleeSym);
            if (calleeType != INVALID_TYPE_ID) {
                m_actx.types().recordTypeName(*call.m_callee, calleeType);
            }
        }
        const bool isTypeName = calleeType != INVALID_TYPE_ID;
        const bool isNamedCallable = calleeSym != nullptr && ((calleeSym->decl != nullptr && calleeSym->decl->kind() == ParserToken::Kind::FuncDecl) ||
                                                              reg.read().store().getTypeDataAs<FunctionTypeData>(calleeSym->type.getTypeId()) != nullptr);
        const TypeId ct = (calleeSym != nullptr) ? calleeSym->type.getTypeId() : INVALID_TYPE_ID;
        const TypeId ctc = (ct != INVALID_TYPE_ID) ? reg.read().store().desugaredTypeId(ct) : INVALID_TYPE_ID;
        const bool userLike = ctc != INVALID_TYPE_ID && (reg.read().store().isRecordType(ctc) || reg.read().store().isNativeClassType(ctc) ||
                                                         reg.read().store().isNativeTemplateType(ctc));
        if (userLike && !isNamedCallable && !isTypeName) {
            const auto opInfo = reg.read().methods().findMethodInfo(ctc, op::callFunctionName());
            if (!opInfo) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNoOperator, call.range(), reg.read().printer().typeNameOf(ctc), "()");
                failCall(call);
                return true;
            }
            // `()`: ВСЕГДА через единый конвейер; native single-signature не обходится.
            // Эффективные сигнатуры (включая типовые аргументы native-template) - общий примитив.
            const std::vector<TypeId> opSigs = effectiveMethodSignatures(reg, ctc, *opInfo);
            // Собственные типовые параметры оператора `()` (`<T> _call_(...)`): выбор требует
            // унификации (template-aware), как у свободных generic-функций.
            bool opIsGeneric = false;
            for (const TypeId sig : opSigs) {
                std::vector<TypeId> params;
                collectTemplateParams(reg.read(), sig, params);
                if (!params.empty()) {
                    opIsGeneric = true;
                    break;
                }
            }
            const bool hasEllipsisOp = scanCallEllipsis(call).form != EllipsisForm::None;
            const std::string opWhat = std::format("operator '()' of type '{}'", reg.read().printer().typeNameOf(ctc));
            if (opIsGeneric && hasEllipsisOp) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsisInArguments, call.range(), reg.read().printer().typeNameOf(ctc));
                discardEllipsisElements(*call.m_args, false);
                failCall(call);
                return true;
            }
            TypeId opFuncType = INVALID_TYPE_ID;
            bool opBindingDone = false;
            bool opAnyDefaults = false;
            for (std::size_t i = 0; i < opSigs.size(); ++i) {
                if (const CallableParamInfo* info = methodParamInfoAt(*opInfo, i); info != nullptr && info->hasAnyDefault()) {
                    opAnyDefaults = true;
                    break;
                }
            }
            const bool opNamed = hasNamedArguments(call);
            if ((opNamed || opAnyDefaults) && !hasEllipsisOp) {
                if (opIsGeneric) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefault, call.range(), reg.read().printer().typeNameOf(ctc));
                    failCall(call);
                    return true;
                }
                const std::string what = opWhat;
                const std::vector<AstNodePtr> emptyArgs;
                const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
                BoundCandidateSet gathered =
                    gatherBoundCandidates(m_actx, rawArgs, opSigs, [&](std::size_t idx, TypeId) { return methodParamInfoAt(*opInfo, idx); }, what);
                auto& candidates = gathered.candidates;
                auto& boundArgs = gathered.bound;
                if (candidates.empty()) {
                    reportBoundCandidatesFailure(m_actx, call.range(), gathered, what);
                    failCall(call);
                    return true;
                }
                const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
                if (r.chosen == INVALID_TYPE_ID) {
                    reportBoundResolutionFailure(m_actx, call.range(), r, what);
                    failCall(call);
                    return true;
                }
                opFuncType = r.chosen;
                // bound-аргументы выбираются ПО ИНДЕКСУ: два объявления могут делить один TypeId
                // (позиционная identity), поэтому сравнение сигнатур неоднозначно.
                EXPECT(r.chosenIndex < boundArgs.size() && "call-operator: chosen candidate index is out of range");
                call.boundArgs = boundArgumentNodes(boundArgs[r.chosenIndex]);
                opBindingDone = true;
            }
            if (!opBindingDone) {
                if (opSigs.size() == 1 && hasEllipsisOp) {
                    opFuncType = opSigs.front();
                } else {
                    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
                    // Единственная сигнатура: точная диагностика арности - текст ПРИНАДЛЕЖИТ форме.
                    // Variadic допускает хвост, поэтому сравнивать нужно нижнюю границу.
                    if (opSigs.size() == 1) {
                        const auto* only = reg.read().store().getTypeDataAs<FunctionTypeData>(opSigs.front());
                        const bool variadicOnly = only != nullptr && only->variadicType != INVALID_TYPE_ID;
                        const bool arityMismatch =
                            only != nullptr && (variadicOnly ? argTypes.size() < only->paramTypes.size() : argTypes.size() != only->paramTypes.size());
                        if (arityMismatch) {
                            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfType, call.range(),
                                                            reg.read().printer().typeNameOf(ctc), only->paramTypes.size(), argTypes.size());
                            failCall(call);
                            return true;
                        }
                    }
                    const CallFailureText failure{
                        std::format("call to overloaded operator '()' of type '{}' is ambiguous", reg.read().printer().typeNameOf(ctc)),
                        std::format("no matching overload for operator '()' of type '{}'", reg.read().printer().typeNameOf(ctc)),
                        std::format("operator '()' of native template '{}' cannot be instantiated", reg.read().printer().typeNameOf(ctc)),
                    };
                    // Единый резолвер операторов: получатель первым, далее типы аргументов.
                    std::vector<TypeId> operands;
                    operands.reserve(argTypes.size() + 1);
                    operands.push_back(ctc);
                    operands.insert(operands.end(), argTypes.begin(), argTypes.end());
                    const auto resolvedOp = semantic::resolveUserOperator(m_actx, op::symbolOfFunction(op::callFunctionName()), op::Arity::kCall, operands,
                                                                          /*postfix=*/false, call.range(), &failure, opWhat);
                    if (!resolvedOp.has_value()) {
                        failCall(call);
                        return true;
                    }
                    opFuncType = resolvedOp->signature;
                }
            }
            const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(opFuncType);
            EXPECT(fd != nullptr && "call-operator: '()' must have a function type");
            const EllipsisInfo einfo = scanCallEllipsis(call);
            const size_t nargs = call.m_args ? call.m_args->size() : 0;
            if (einfo.form != EllipsisForm::None) {
                if (!validateEllipsis(einfo, call, m_actx, "call arguments")) {
                    discardEllipsisElements(*call.m_args, false);
                    failCall(call);
                    return true;
                }
                if (!expandCallEllipsis(call, m_actx, einfo, fd->paramTypes, fd->variadicType != INVALID_TYPE_ID)) {
                    failCall(call);
                    return true;
                }
            } else if (!opBindingDone && opInfo->entries.size() == 1 && nargs != fd->paramTypes.size()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfType, call.range(), reg.read().printer().typeNameOf(ctc),
                                                fd->paramTypes.size(), nargs);
                failCall(call);
                return true;
            }
            semantic::applyResolvedOperator(call, getUnqualifiedType(opFuncType));
            m_actx.facts().setExprType(&call, fd->returnType);
        }
    }
    return false;
}

void CallTyper::materializeQualifiedCallee(CallExpr& call, const Symbol& symbol, std::size_t chosenIndex) {
    if (!call.m_callee || !call.m_callee->is<IdentName>()) {
        return;
    }
    EXPECT(chosenIndex < symbol.overloads.size() && "call: chosen overload index is out of range");
    const SymbolOverload& overload = symbol.overloads[chosenIndex];
    // ВЫБРАННОЕ объявление материализуется в узле независимо от наличия namespace-пути:
    // у модульного уровня путь пуст, но C++-имя/модуль берутся из `resolvedDecl`.
    if (overload.decl != nullptr) {
        auto* ident = call.m_callee->as<IdentName>();
        ident->resolvedDecl = overload.decl;
        if (overload.decl->module.isValid() && overload.decl->module != m_actx.symbols().currentModule()) {
            ident->moduleRef = overload.decl->module;
        }
    }
    if (overload.namespacePath.empty() || symbol.name.empty()) {
        return;
    }
    HasText* text = call.m_callee->as_text();
    EXPECT(text != nullptr && "Ident node must carry text");
    // Имя берём у ВЫБРАННОГО объявления (у алиаса `Symbol::name` — имя-алиас, а не цель);
    // путь достраивается единственной доменной функцией.
    const HasText* declText = overload.decl != nullptr ? overload.decl->as_text() : nullptr;
    const std::string_view entityName = declText != nullptr && !declText->text().empty() ? declText->text() : symbol.name;
    text->setTextInterned(utils::qualifyTrustName(overload.namespacePath, utils::shortNameOf(entityName)));
}

void CallTyper::typeStaticMemberCall(CallExpr& call, const Symbol& s) {
    if (hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedArgumentsAre, call.range(), requiredText(*call.m_callee));
        failCall(call);
        return;
    }
    TypeSystem& sreg = m_actx.registry();
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    const std::vector<TypeId> sigs = overloadSignatures(s);
    const FuncDecl* fdecl = (s.decl != nullptr && s.decl->is<FuncDecl>()) ? s.decl->as<FuncDecl>() : nullptr;
    // Generic статический метод: явный вывод типовых аргументов (тот же конвейер, что у
    // свободной generic-функции). C++-имя члена НЕ манглируется — выведенные аргументы кодоген
    // печатает явно (`Owner::member<T...>(...)`).
    if (fdecl != nullptr && fdecl->m_templateParams.has_value()) {
        const OverloadResolution r = resolveCallOverloadWithTemplates(
            m_actx, sigs, argTypes, call.range(), std::format("static member '{}'", requiredText(*call.m_callee)), callArgCharLiterals(m_actx, call));
        if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
            failCall(call);
            return;
        }
        call.resolvedSignature = r.effectiveSig;
        if (call.m_callee->is<IdentName>()) {
            call.m_callee->as<IdentName>()->resolvedDecl = s.decl;
        }
        materializeResolvedTemplateArgs(m_actx, call, *fdecl, r.bindings);
        const auto* fd = sreg.read().store().getTypeDataAs<FunctionTypeData>(call.resolvedSignature);
        EXPECT(fd != nullptr && "static member signature must be a function type");
        m_actx.facts().setExprType(&call, fd->returnType);
        return;
    }
    const CallFailureText failure{std::format("call to overloaded static member '{}' is ambiguous", requiredText(*call.m_callee)),
                                  std::format("no matching overload for static member '{}' with {} argument(s)", requiredText(*call.m_callee), argTypes.size()),
                                  std::format("static member '{}' cannot be instantiated", requiredText(*call.m_callee)),
                                  /*ambiguousCount=*/true};
    const auto resolved =
        resolveCallablePositional(m_actx, sigs, argTypes, call.range(), failure, /*templateAware=*/false, /*what=*/{}, callArgCharLiterals(m_actx, call));
    if (!resolved.has_value()) {
        failCall(call);
        return;
    }
    call.resolvedSignature = *resolved;
    call.resolvedNativeOverload = sigs.size() > 1;
    // C++-имя статического члена кодоген печатает по типу-владельцу (`m_nativeOwner`);
    // `resolvedDecl` фиксирует выбранное объявление (у перегрузок — один узел-член).
    if (call.m_callee->is<IdentName>()) {
        call.m_callee->as<IdentName>()->resolvedDecl = s.decl;
    }
    const auto* staticFd = sreg.read().store().getTypeDataAs<FunctionTypeData>(call.resolvedSignature);
    EXPECT(staticFd != nullptr && "static member signature must be a function type");
    m_actx.facts().setExprType(&call, staticFd->returnType);
    return;
}

bool CallTyper::typeNativeCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl) {
    if (hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedArguments, call.range(), requiredText(*call.m_callee));
        failCall(call);
        return true;
    }
    if (const CallableParamInfo* info = overloadParamInfoAt(s, 0); info != nullptr && info->hasAnyDefault()) {
        const std::size_t nargs = call.m_args ? call.m_args->size() : 0;
        if (nargs < info->slots.size()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultArguments, call.range(), requiredText(*call.m_callee));
            failCall(call);
            return true;
        }
    }
    // Перегрузка нативной функции. Символ C-линковки (`extern "C"`, имя без '::')
    // перегружать НЕЛЬЗЯ: у всех сигнатур одно C++-имя. C++-символ (`%lib::f`)
    // перегружается естественно: резолвим ради ТИПА РЕЗУЛЬТАТА и проверки аргументов,
    // имя символа при этом не манглируется.
    if (s.overloads.size() > 1) {
        // C++-имя символа: целевой факт объявления (импорт `name := %lib::f`; `DeclCppFacts`, R1).
        std::string nativeSymbolStorage;
        if (fdecl != nullptr) {
            nativeSymbolStorage = std::string(m_actx.ctx().declCppFacts().cppNameOf(fdecl->declId()));
        }
        if (nativeSymbolStorage.empty()) {
            nativeSymbolStorage = s.name;
        }
        const std::string_view nativeSymbol = nativeSymbolStorage;
        if (!utils::isQualifiedName(nativeSymbol)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOverloaded, call.range(), requiredText(*call.m_callee));
            failCall(call);
            return true;
        }
        const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
        const std::vector<TypeId> nativeSigs = overloadSignatures(s);
        const OverloadResolution r = resolveCallOverloadWithTemplates(
            m_actx, nativeSigs, argTypes, call.range(), std::format("native function '{}'", requiredText(*call.m_callee)), callArgCharLiterals(m_actx, call));
        if (r.chosen == INVALID_TYPE_ID) {
            failCall(call);
            return true;
        }
        if (r.effectiveSig == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotSubstitute, call.range());
            failCall(call);
            return true;
        }
        call.resolvedSignature = r.effectiveSig;
        call.resolvedNativeOverload = true;
        const auto* effectiveFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(r.effectiveSig);
        EXPECT(effectiveFd != nullptr && "native call signature must be a function type");
        m_actx.facts().setExprType(&call, effectiveFd->returnType);
        return true;
    }
    // Единственная сигнатура нативной функции: неявную конверсию аргументов делает C++, но семейство
    // Char/Str<Element> — часть идентичности trust-типа. Кросс-семейный аргумент диагностируется здесь
    // (у этой ветки нет `resolvedSignature`, поэтому общая проверка `argCasts` его не увидит).
    if (const auto* singleFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(s.type.getTypeId())) {
        checkArgumentFamilyMismatch(m_actx.ctx(), call, *singleFd);
    }
    return false;
}

void CallTyper::checkPrintFormatFamily(CallExpr& call) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    const std::optional<RuntimeSymbolId> symbol = findRuntimeSymbolBySourceName(requiredText(*call.m_callee));
    if (!symbol.has_value() || *symbol != RuntimeSymbolId::kTrustPrint) {
        return;
    }
    if (!call.m_args || call.m_args->empty()) {
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@print requires a format string literal");
        return;
    }
    const AstNodePtr& fmt = (*call.m_args)[0];
    if (!fmt) {
        return;
    }
    const ParserToken::Kind kind = fmt->kind();
    if (kind == ParserToken::Kind::StrChar || kind == ParserToken::Kind::StrWChar) {
        return;
    }
    // Форматная строка std::format обязана быть КОНСТАНТНОЙ: литералы другого строкового семейства и
    // любое не-литеральное выражение диагностируются здесь (иначе ошибку даёт только C++).
    if (kind != ParserToken::Kind::StrChar8 && kind != ParserToken::Kind::StrChar16 && kind != ParserToken::Kind::StrChar32 &&
        kind != ParserToken::Kind::StrTChar) {
        m_actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                            "@print format string must be a StrChar or StrWChar literal: a runtime string cannot be a std::format format string");
        return;
    }
    m_actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                        "@print format string literal of another string family is not supported: std::format accepts only StrChar/StrWChar "
                        "format strings (convert the value explicitly with toNarrow/toWide/toUtf8/toUtf16/toUtf32)");
}

void CallTyper::checkFormatArgs(CallExpr& call) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    const Symbol* sym = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee));
    if (!sym || !sym->decl || sym->decl->kind() != ParserToken::Kind::FuncDecl) {
        return;
    }
    const auto& f = static_cast<const FuncDecl&>(*sym->decl);
    const AttrPool& attrs = m_actx.ctx().attrs();
    auto fmt_id = attrs.lookup(attr::Format);
    if (!fmt_id.has_value() || !f.has_attr(*fmt_id)) {
        return;
    }
    const std::vector<std::string>* fargs = f.attr_args(*fmt_id);
    // @[format("printf", string_index, first_to_check)] - ровно три параметра.
    if (!fargs || fargs->size() != 3 || fargs->at(0) != attr::FormatPrintf) {
        return; // поддерживается только printf-архетип; параметры валидирует matches_params
    }
    int stringIdx = 0;
    int firstToCheck = 0;
    try {
        stringIdx = std::stoi(fargs->at(1));
        firstToCheck = std::stoi(fargs->at(2));
    } catch (const std::exception&) {
        // Аргументы атрибута — часть контракта объявления: нечисловой индекс не игнорируется
        // молча (AGENTS §5), а диагностируется в точке вызова.
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format] argument indices must be integer literals");
        return;
    }
    if (stringIdx < 1 || firstToCheck < 1 || !call.m_args || static_cast<int>(call.m_args->size()) < stringIdx) {
        return;
    }
    // Формат-строка - аргумент stringIdx-1 (индексы 1-based); обязана быть строковым литералом.
    const auto& fmtArg = (*call.m_args)[stringIdx - 1];
    if (!fmtArg || fmtArg->kind() != ParserToken::Kind::StrChar) {
        m_actx.ctx().report(fmtArg ? fmtArg->range() : call.range(), semantic::DiagId::Format, "format string is not a string literal");
        return;
    }
    const std::string fmt(requiredText(*fmtArg));
    std::vector<format_check::Conversion> convs;
    if (!format_check::parse_printf_format(fmt, convs)) {
        m_actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "invalid printf format string '{}'", fmt);
        return;
    }
    const TypeReadModel& reg = m_actx.registry();
    // Целевые C++-факты типа — владелец проекции TChar (`%ls` совместим только при wchar_t).
    const TypeCppFacts& typeFacts = m_actx.ctx().target().typeCppFacts();
    for (std::size_t j = 0; j < convs.size(); ++j) {
        const int argPos = firstToCheck - 1 + static_cast<int>(j);
        if (argPos >= static_cast<int>(call.m_args->size())) {
            m_actx.ctx().report(call.range(), semantic::DiagId::Format,
                                "format string requires more arguments than provided (missing argument for conversion '%{}')", std::string(1, convs[j].conv));
            return;
        }
        const auto& arg = (*call.m_args)[argPos];
        if (!arg) {
            continue;
        }
        const TypeId argType = m_actx.facts().exprType(*arg);
        if (argType == INVALID_TYPE_ID) {
            continue;
        }
        bool ok = format_check::arg_matches_expect(reg, typeFacts, argType, convs[j].expect);
        // C++-проекция TChar-аргумента (nullopt — не TChar): нужна для литерала и точной диагностики.
        const std::optional<std::string_view> tcharProjection = format_check::tcharCppElementOf(reg, typeFacts, argType);
        // %s/%ls: строковый ЛИТЕРАЛ уже C-строка в C++ (emitExpr → "..." / L"..."), поэтому допустим,
        // хотя его trust-тип StrChar/StrWChar (std::string/std::wstring). Переменная требует .c_str().
        if (!ok && arg->kind() == ParserToken::Kind::StrChar && reg.store().desugaredTypeId(argType) == reg.getType(type::StrChar) &&
            convs[j].expect == format_check::Expect::StrChar) {
            ok = true;
        }
        if (!ok && arg->kind() == ParserToken::Kind::StrWChar && reg.store().desugaredTypeId(argType) == reg.getType(type::StrWChar) &&
            convs[j].expect == format_check::Expect::StrWChar) {
            ok = true;
        }
        // Литерал `'…'` (StrTChar) в C++ — строка широкого префикса проекции: совместим с `%ls`
        // только когда проекция TChar = wchar_t (иначе нет даже общей кодировки элемента).
        if (!ok && arg->kind() == ParserToken::Kind::StrTChar && convs[j].expect == format_check::Expect::StrWChar && tcharProjection.has_value() &&
            *tcharProjection == "wchar_t") {
            ok = true;
        }
        if (!ok) {
            if (tcharProjection.has_value() && convs[j].expect == format_check::Expect::StrWChar) {
                m_actx.ctx().report(arg->range(), semantic::DiagId::Format,
                                    "format argument {} is a TChar string projected as '{}': %ls requires wchar_t; convert explicitly with "
                                    "toNarrow()/toWide()/toUtf8()/toUtf16()/toUtf32()",
                                    argPos + 1, std::string(*tcharProjection));
                continue;
            }
            const TypeId c = reg.store().desugaredTypeId(argType);
            std::string typeName = (c != INVALID_TYPE_ID) ? std::string(reg.printer().typeNameOf(c)) : "?";
            m_actx.ctx().report(arg->range(), semantic::DiagId::Format, "format argument {} expects {} (conversion '{}') but argument has type '{}'",
                                argPos + 1, formatExpectName(convs[j].expect), std::string(1, convs[j].conv), typeName);
        }
    }
}

// callee - строковый литерал (StrWChar/StrChar). Сверяем число плейсхолдеров `{}` с числом
// аргументов ({{ / }} - литеральные скобки, аргумент не потребляют) и баланс фигурных скобок.
void CallTyper::checkFormatStringArgs(CallExpr& call) {
    const auto* fmtNode = call.m_callee.get();
    if (!fmtNode || (fmtNode->kind() != ParserToken::Kind::StrChar && fmtNode->kind() != ParserToken::Kind::StrWChar)) {
        return;
    }
    const std::string fmt(requiredText(*fmtNode));
    const size_t nArgs = call.m_args ? call.m_args->size() : 0;
    size_t placeholders = 0;
    int depth = 0;
    for (size_t i = 0; i < fmt.size(); ++i) {
        const char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') { // `{{` - литеральная скобка
                ++i;
                continue;
            }
            ++placeholders;
            ++depth;
            // Явный индекс `{N}` / `{N:spec}`: сверяем N с числом аргументов (иначе
            // std::format сгенерирует сломанный C++, а не понятную диагностику).
            size_t j = i + 1;
            if (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') {
                size_t idx = 0;
                while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') {
                    idx = idx * 10 + static_cast<size_t>(fmt[j] - '0');
                    ++j;
                }
                if (idx >= nArgs) {
                    m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format,
                                        "format string '{}' references argument index {} but only {} argument(s) provided", fmt, idx, nArgs);
                }
            }
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') { // `}}` - литеральная скобка
                ++i;
                continue;
            }
            --depth;
        }
    }
    if (depth != 0) {
        m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format, "unbalanced braces in format string '{}'", fmt);
        return;
    }
    if (placeholders != nArgs) {
        m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format, "format string '{}' has {} placeholder(s) but {} argument(s) provided", fmt,
                            placeholders, nArgs);
    }
}

// Многоточие в аргументах ВЫЗОВА ФУНКЦИИ (`... expr ...` / `...`): резолв сигнатуры + ЕДИНЫЙ

void CallTyper::analyzeCallFilling(CallExpr& call) {
    const EllipsisInfo info = scanCallEllipsis(call);
    if (info.form == EllipsisForm::None) {
        return;
    }
    // Структурные правила (единственное, последнее) - ДО резолва сигнатуры: форма проверяется
    // независимо от вызываемого.
    if (!validateEllipsis(info, call, m_actx, "call arguments")) {
        discardEllipsisElements(*call.m_args, false);
        return;
    }
    // Сигнатура: именованная функция или значение функционального типа.
    const Symbol* sym = nullptr;
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        sym = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee));
    }
    // Сигнатура: для ПЕРЕГРУЖЕННОГО имени - выбранная семантикой (call.resolvedSignature);
    // иначе - единственная сигнатура символа.
    const FunctionTypeData* fd = nullptr;
    if (call.resolvedSignature != INVALID_TYPE_ID) {
        fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(call.resolvedSignature);
    } else if (sym && sym->type.getTypeId() != INVALID_TYPE_ID) {
        fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sym->type.getTypeId());
    }
    if (fd == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallArguments, call.range());
        discardEllipsisElements(*call.m_args, false);
        return;
    }
    (void)expandCallEllipsis(call, m_actx, info, fd->paramTypes, fd->variadicType != INVALID_TYPE_ID);
}

} // namespace trust
