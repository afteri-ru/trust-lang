// Типизация вызовов: формат-строки, выбор перегруженной/шаблонной сигнатуры,
// привязка аргументов и материализация многоточия. Выделено из ExprTyper как
// отдельная зона ответственности.
#include "semantic/core/type_materialization.hpp"
#include "types/type_read.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/solver.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/native_string_conversion.hpp"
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
#include "types/intrinsics.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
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
        if (!tp || !tp->is<TemplateParam>()) {
            continue;
        }
        // Value-параметр (`<N:Int32>`) не типовой: в списке типовых аргументов вызова его нет.
        if (tp->as<TemplateParam>()->isValueTemplateParam) {
            continue;
        }
        // Единый путь: тот же TypeId параметра (с границей `T:Bound`), что и в scope сигнатуры.
        const TypeId pid = semantic::templateParamTypeId(actx.types(), actx.registry(), static_cast<const TemplateParam&>(*tp), INVALID_TYPE_ID, 0, 0);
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

struct FormatArgInfo {
    const AstNodeBase* value = nullptr;
    TypeId type = INVALID_TYPE_ID;
    std::string name;
};

/// Аргументы формат-вызова: значение (развёрнутый CallArgument), тип и имя (пусто — позиционный).
std::vector<FormatArgInfo> collectFormatArgs(AnalysisContext& actx, const CallExpr& call) {
    std::vector<FormatArgInfo> out;
    if (!call.m_args) {
        return out;
    }
    for (const AstNodePtr& node : *call.m_args) {
        if (!node) {
            continue;
        }
        std::string name;
        const AstNodeBase* value = node.get();
        if (node->is<CallArgument>()) {
            const auto& an = *node->as<CallArgument>();
            name = std::string(an.text());
            value = an.m_value ? an.m_value.get() : nullptr;
        }
        TypeId t = value ? actx.facts().exprType(*value) : INVALID_TYPE_ID;
        if (t == INVALID_TYPE_ID && value != nullptr) {
            t = ast::materializedValueType(*value).getTypeId();
        }
        out.push_back({value, t, std::move(name)});
    }
    return out;
}

/// Единая проверка printf-строки и аргументов (литерал-вызов и функция с @[format("printf",...)]).
void checkPrintfFormatArgs(AnalysisContext& actx, const std::string& fmt, const AstNodeBase* fmtNode, const std::vector<FormatArgInfo>& args,
                           std::size_t firstArg) {
    const MapperRange fmtRange = fmtNode ? fmtNode->range() : MapperRange{};
    std::vector<format_check::Conversion> convs;
    std::string perr;
    if (!format_check::parse_printf_format(fmt, convs, &perr)) {
        actx.ctx().report(fmtRange, semantic::DiagId::Format, "invalid printf format string '{}': {}", fmt, perr);
        return;
    }
    const TypeReadModel& reg = actx.registry();
    const TypeCppFacts& typeFacts = actx.ctx().target().typeCppFacts();
    for (std::size_t j = 0; j < convs.size(); ++j) {
        const std::size_t argPos = firstArg + j;
        if (argPos >= args.size()) {
            actx.ctx().report(fmtRange, semantic::DiagId::Format, "format string requires more arguments than provided (missing argument for conversion '%{}')",
                              std::string(1, convs[j].conv));
            return;
        }
        const FormatArgInfo& arg = args[argPos];
        if (arg.value == nullptr || arg.type == INVALID_TYPE_ID) {
            continue;
        }
        bool ok = format_check::arg_matches_expect(reg, typeFacts, arg.type, convs[j].expect);
        const std::optional<std::string_view> tcharProjection = format_check::tcharCppElementOf(reg, typeFacts, arg.type);
        if (!ok && arg.value->kind() == ParserToken::Kind::StrChar && reg.store().desugaredTypeId(arg.type) == reg.getType(type::StrChar) &&
            convs[j].expect == format_check::Expect::StrChar) {
            ok = true;
        }
        if (!ok && arg.value->kind() == ParserToken::Kind::StrWChar && reg.store().desugaredTypeId(arg.type) == reg.getType(type::StrWChar) &&
            convs[j].expect == format_check::Expect::StrWChar) {
            ok = true;
        }
        if (!ok && arg.value->kind() == ParserToken::Kind::StrTChar && convs[j].expect == format_check::Expect::StrWChar && tcharProjection.has_value() &&
            *tcharProjection == "wchar_t") {
            ok = true;
        }
        if (ok) {
            continue;
        }
        if (tcharProjection.has_value() && convs[j].expect == format_check::Expect::StrWChar) {
            actx.ctx().report(arg.value->range(), semantic::DiagId::Format,
                              "format argument {} is a TChar string projected as '{}': %ls requires wchar_t; convert explicitly with "
                              "toNarrow()/toWide()/toUtf8()/toUtf16()/toUtf32()",
                              argPos + 1, std::string(*tcharProjection));
            continue;
        }
        const TypeId c = reg.store().desugaredTypeId(arg.type);
        const std::string typeName = (c != INVALID_TYPE_ID) ? std::string(reg.printer().typeNameOf(c)) : std::string("?");
        actx.ctx().report(arg.value->range(), semantic::DiagId::Format, "format argument {} expects {} (conversion '{}') but argument has type '{}'",
                          argPos + 1, formatExpectName(convs[j].expect), std::string(1, convs[j].conv), typeName);
    }
    if (args.size() > firstArg + convs.size()) {
        const std::size_t unused = firstArg + convs.size();
        actx.ctx().report(fmtRange, semantic::DiagId::FormatExtraArgs,
                          "format string '{}' has {} conversion(s) but {} argument(s) provided: argument {} is not used (too many arguments for format string)",
                          fmt, convs.size(), args.size() - firstArg, unused + 1);
    }
}

/// Единая проверка format-строки (std::format) и аргументов: литерал-вызов, @print, функция
/// с @[format@]/@[format(1,2)@]. Вычисляет позиционный пересчёт именованных плейсхолдеров.
void checkStdFormatArgs(AnalysisContext& actx, const std::string& fmt, const AstNodeBase* fmtNode, const std::vector<FormatArgInfo>& args, std::size_t firstArg,
                        bool allowNamed, std::string* rewritten) {
    const MapperRange fmtRange = fmtNode ? fmtNode->range() : MapperRange{};
    const format_check::FormatParseResult parsed = format_check::parse_format_string(fmt);
    if (!parsed.ok) {
        actx.ctx().report(fmtRange, semantic::DiagId::Format, "invalid format string '{}': {}", fmt, parsed.error);
        return;
    }
    std::vector<std::size_t> positional;
    for (std::size_t i = firstArg; i < args.size(); ++i) {
        if (args[i].name.empty()) {
            positional.push_back(i);
            continue;
        }
        if (!allowNamed) {
            actx.ctx().report(args[i].value ? args[i].value->range() : fmtRange, semantic::DiagId::Format,
                              "named arguments are not supported for this format call");
            return;
        }
        for (std::size_t k = firstArg; k < i; ++k) {
            if (args[k].name == args[i].name) {
                actx.ctx().report(args[i].value ? args[i].value->range() : fmtRange, semantic::DiagId::Format, "duplicate named argument '{}'", args[i].name);
                return;
            }
        }
    }
    bool hasAuto = false;
    bool hasExplicitNumber = false;
    bool hasNamedPlaceholder = false;
    for (const auto& p : parsed.placeholders) {
        hasAuto = hasAuto || p.autoIndexed;
        hasExplicitNumber = hasExplicitNumber || p.hasExplicitIndex;
        hasNamedPlaceholder = hasNamedPlaceholder || p.named;
    }
    if (hasAuto && hasExplicitNumber) {
        actx.ctx().report(fmtRange, semantic::DiagId::Format, "format string '{}' mixes automatic and explicit argument indices", fmt);
        return;
    }
    const std::size_t available = args.size() - firstArg;
    std::vector<std::size_t> resolved;
    resolved.reserve(parsed.placeholders.size());
    std::vector<bool> used(args.size(), false);
    std::size_t autoNext = 0;
    const TypeReadModel& reg = actx.registry();
    for (const auto& p : parsed.placeholders) {
        std::size_t idx = 0;
        if (p.named) {
            bool found = false;
            for (std::size_t i = firstArg; i < args.size(); ++i) {
                if (args[i].name == p.name) {
                    idx = i;
                    found = true;
                    break;
                }
            }
            if (!found) {
                actx.ctx().report(fmtRange, semantic::DiagId::Format, "format string references unknown named argument '{{${}}}'", p.name);
                return;
            }
        } else if (p.hasExplicitIndex) {
            if (p.explicitIndex >= available) {
                actx.ctx().report(fmtRange, semantic::DiagId::Format, "format string '{}' references argument index {} but only {} argument(s) provided", fmt,
                                  p.explicitIndex, available);
                return;
            }
            idx = firstArg + p.explicitIndex;
        } else {
            if (autoNext >= positional.size()) {
                actx.ctx().report(fmtRange, semantic::DiagId::Format,
                                  "format string '{}' requires more arguments than provided (missing argument for placeholder {})", fmt, resolved.size() + 1);
                return;
            }
            idx = positional[autoNext++];
        }
        used[idx] = true;
        resolved.push_back(idx);
        const FormatArgInfo& arg = args[idx];
        if (p.type != format_check::FormatArgType::Any && arg.value != nullptr && arg.type != INVALID_TYPE_ID &&
            !format_check::arg_matches_format_type(reg, arg.type, p.type)) {
            const TypeId c = reg.store().desugaredTypeId(arg.type);
            const std::string typeName = (c != INVALID_TYPE_ID) ? std::string(reg.printer().typeNameOf(c)) : std::string("?");
            actx.ctx().report(arg.value->range(), semantic::DiagId::Format, "format argument {} has type '{}' incompatible with format type specifier '{}'",
                              idx + 1, typeName, std::string(1, p.spec.empty() ? '?' : p.spec.back()));
        }
    }
    std::size_t unusedCount = 0;
    std::size_t firstUnused = 0;
    for (std::size_t i = firstArg; i < args.size(); ++i) {
        if (!used[i]) {
            if (unusedCount == 0) {
                firstUnused = i;
            }
            ++unusedCount;
        }
    }
    if (unusedCount > 0) {
        actx.ctx().report(fmtRange, semantic::DiagId::FormatExtraArgs,
                          "format string '{}' has {} unused argument(s): argument {} is not used (too many arguments for format string)", fmt, unusedCount,
                          firstUnused + 1);
    }
    if (rewritten != nullptr && hasNamedPlaceholder) {
        *rewritten = format_check::rewrite_format_string(fmt, parsed, resolved);
    }
}

} // namespace

void CallTyper::failCall(CallExpr& call) const {
    // Единая точка отказа вызова: диагностику к этому моменту уже выдал вызывающий код.
    m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
}

bool CallTyper::typeIifCall(CallExpr& call) {
    if (hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifNamed, call.range());
        failCall(call);
        return true;
    }
    const std::size_t argc = call.m_args ? call.m_args->size() : 0;
    if (argc != 3) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifArity, call.range(), argc);
        failCall(call);
        return true;
    }
    const AstNodeBase* cond = ast::argumentValueAt(call, 0);
    const AstNodeBase* thenNode = ast::argumentValueAt(call, 1);
    const AstNodeBase* elseNode = ast::argumentValueAt(call, 2);
    if (cond == nullptr || thenNode == nullptr || elseNode == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifArity, call.range(), argc);
        failCall(call);
        return true;
    }
    if (!semantic::checkConditionHasLogicalValue(m_actx, cond, "iif")) {
        failCall(call);
        return true;
    }
    if (m_actx.facts().exprType(*cond) == INVALID_TYPE_ID) {
        failCall(call);
        return true;
    }
    const TypeId thenT = m_actx.facts().exprType(*thenNode);
    const TypeId elseT = m_actx.facts().exprType(*elseNode);
    const TypeReadModel& reg = m_actx.ctx().readTypes();
    const TypeId thenC = (thenT == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(thenT);
    const TypeId elseC = (elseT == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(elseT);
    const auto isVoid = [&](TypeId t) { return t != INVALID_TYPE_ID && typeGroupOf(getTypeKind(reg.store().desugaredTypeId(t))) == Group::kVoid; };
    // Void-функция без явной аннотации имеет returnType == INVALID (см. buildFuncType):
    // отличаем «вызов без значения» от «ошибка в ветви» по разрешённой сигнатуре вызова.
    const auto isVoidBranch = [&](const AstNodeBase* node, TypeId type) -> bool {
        if (isVoid(type) || isNoneMarker(node)) {
            return true;
        }
        if (type != INVALID_TYPE_ID || node == nullptr || node->kind() != ParserToken::Kind::CallExpr) {
            return false;
        }
        const auto* c = node->as<CallExpr>();
        if (c->resolvedSignature == INVALID_TYPE_ID) {
            return false;
        }
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(c->resolvedSignature);
        return fd != nullptr && fd->returnType == INVALID_TYPE_ID;
    };
    if (isVoidBranch(thenNode, thenT)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifVoid, thenNode->range(), 2);
        failCall(call);
        return true;
    }
    if (isVoidBranch(elseNode, elseT)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifVoid, elseNode->range(), 3);
        failCall(call);
        return true;
    }
    if (thenT == INVALID_TYPE_ID || elseT == INVALID_TYPE_ID) {
        failCall(call); // ошибка ветви уже диагностирована
        return true;
    }
    TypeId resultT = INVALID_TYPE_ID;
    if (reg.identity().sameSemanticType(thenT, elseT) || thenC == elseC) {
        resultT = thenT;
    } else {
        const int toThen = overloadConversionRank(reg, elseT, thenT);
        const int toElse = overloadConversionRank(reg, thenT, elseT);
        if (toThen == conversion_rank::kNotViable && toElse == conversion_rank::kNotViable) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifBranches, call.range(), reg.printer().typeNameOf(thenT),
                                            reg.printer().typeNameOf(elseT));
            failCall(call);
            return true;
        }
        if (toThen != conversion_rank::kNotViable && (toElse == conversion_rank::kNotViable || toThen <= toElse)) {
            resultT = thenT;
        } else {
            resultT = elseT;
        }
    }
    const TypeId resultC = reg.store().desugaredTypeId(resultT);
    // Материализуем приведения ветвей к общему типу (кодоген не пересчитывает решение семантики).
    call.argCasts.assign(3, INVALID_TYPE_ID);
    if (thenC != resultC) {
        call.argCasts[1] = resultT;
    }
    if (elseC != resultC) {
        call.argCasts[2] = resultT;
    }
    call.resultState = QualType::fromTypeId(resultT);
    m_actx.facts().setExprType(&call, resultT);
    return true;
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
            if (!p || !p->is<Parameter>() || isVariadicParamMarker(p.get())) {
                continue;
            }
            if (p->as<Parameter>()->m_value == nullptr) {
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
            const TypeId argType = nativeRefOperandValue(m_actx.registry(), m_actx.facts().exprType(*arg));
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
            if (p && p->is<Parameter>() && p->as<Parameter>()->m_value != nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefault, call.range(), what);
                failCall(call);
                return true;
            }
        }
    }
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    const std::array<TypeId, 1> sigs{signature};
    const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(), what, callArgCharLiterals(m_actx, call),
                                                                  callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
    if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
        failCall(call);
        return true;
    }
    call.resolvedSignature = r.effectiveSig;
    m_container.materializeCallArrayLiterals(call, r.effectiveSig);
    const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(r.effectiveSig);
    EXPECT(fd != nullptr && "generic callable: instantiated signature must be a function type");
    m_actx.facts().setExprType(&call, fd->returnType);
    return true;
}

void CallTyper::typeSharedFromThisCall(CallExpr& call, std::string_view name, bool weak) {
    if (call.m_args && !call.m_args->empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSharedFromThisCall, call.range(), name);
        failCall(call);
        return;
    }
    const TypeId current = m_actx.namespaces().currentTypeBodyId();
    bool enabled = false;
    const AttrPool& attrs = m_actx.ctx().attrs();
    m_actx.symbols().forEachScope([&](const Scope& scope) {
        if (enabled || scope.creator == nullptr) {
            return;
        }
        if (scope.creator->kind() != ParserToken::Kind::StructDecl && scope.creator->kind() != ParserToken::Kind::ClassDecl) {
            return;
        }
        const AstNodeAttr* attrNode = scope.creator->as_attr();
        enabled = attrNode != nullptr && attrNode->has_attr(attrs, attr::EnableSharedFromThis);
    });
    if (current == INVALID_TYPE_ID || !enabled || m_actx.namespaces().currentFunc() == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSharedFromThisOnly, call.range(), name);
        failCall(call);
        return;
    }
    const TypeId result = m_actx.registry().interner().applyRefType(current, weak ? RefType::kWeak : RefType::kShared);
    m_actx.facts().setExprState(&call, QualType::fromTypeId(result));
}

void CallTyper::typeCallNode(CallExpr& call) {
    // `sizeof`/`alignof`: встроенные compile-time операции (результат UInt64). Операнд — тип
    // (`Int32`/`:Int32`) или выражение; layout/размер вычисляет целевой C++ (R4/R37).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        const std::string opName(requiredText(*call.m_callee));
        const std::optional<IntrinsicId> intrinsic = findIntrinsicByName(opName);
        if (intrinsic.has_value() && *intrinsic == IntrinsicId::kIif) {
            (void)typeIifCall(call);
            return;
        }
        if (intrinsic.has_value() && (*intrinsic == IntrinsicId::kSharedFromThis || *intrinsic == IntrinsicId::kWeakFromThis)) {
            typeSharedFromThisCall(call, opName, *intrinsic == IntrinsicId::kWeakFromThis);
            return;
        }
        if (intrinsic.has_value() && (*intrinsic == IntrinsicId::kSizeof || *intrinsic == IntrinsicId::kAlignof)) {
            const bool isSizeof = *intrinsic == IntrinsicId::kSizeof;
            const std::string displayOp = isSizeof ? "sizeof" : "alignof";
            const std::size_t argc = call.m_args ? call.m_args->size() : 0;
            if (argc != 1) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return;
            }
            const AstNodeBase* value = ast::argumentValueAt(call, 0);
            TypeId operand = INVALID_TYPE_ID;
            if (value != nullptr) {
                if (value->kind() == ParserToken::Kind::TypeName) {
                    operand = m_actx.types().resolveTypeRef(*value).value_or(INVALID_TYPE_ID);
                } else if (value->kind() == ParserToken::Kind::Ident) {
                    const std::string name(requiredText(*value));
                    if (const auto tid = m_actx.types().lookupTypeName(name); tid.has_value() && *tid != INVALID_TYPE_ID) {
                        auto* ident = value->as<IdentName>();
                        if (ident != nullptr) {
                            materializeResolvedTypeId(*ident, *tid);
                        }
                        operand = *tid;
                    } else {
                        operand = m_actx.facts().exprType(*value);
                        if (operand == INVALID_TYPE_ID) {
                            operand = ast::materializedValueType(*value).getTypeId();
                        }
                    }
                } else {
                    operand = m_actx.facts().exprType(*value);
                    if (operand == INVALID_TYPE_ID) {
                        operand = ast::materializedValueType(*value).getTypeId();
                    }
                }
            }
            if (operand == INVALID_TYPE_ID) {
                failCall(call);
                return;
            }
            const TypeId canon = m_actx.registry().read().store().desugaredTypeId(operand);
            if (typeGroupOf(getTypeKind(canon)) == Group::kVoid) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return;
            }
            const TypeId result = m_actx.ctx().readTypes().getType(type::UInt64);
            call.resultState = QualType::fromTypeId(result);
            m_actx.facts().setExprType(&call, result);
            return;
        }
    }
    // Потоковые атрибуты: аргумент параметра `@[thread@]` обязан быть ссылкой на функцию/лямбдой,
    // а её ссылочные параметры — с `@[thread_safe@]` (semantic/ref/thread_check). Проверка
    // пост-порядковая: аргументы (в т.ч. `& fn`) уже разрешены/типизированы.
    checkThreadCallArgs(m_actx, call);
    // `optional` — квалификатор объявления (параметр функции), не аргумента вызова:
    // маркер `?`/`@[optional@]` у аргумента — явная ошибка (не молчаливое игнорирование).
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
    // printf-формат (атрибут @[format@]) - проверка типов аргументов (пост-порядково).
    checkPrintFormatFamily(call);
    checkFormatArgs(call);
    // Обычный вызов пользовательской функции: типизируем результат возвращаемым типом
    // сигнатуры (как handleMethodCall для методов). Это чинит `p := f(10)` → int32_t.
    // Метод-вызов obj.method(args) обрабатывается отдельно (analyzeAccess/handleMethodCall). Если тип не резолвится - остаётся Any.
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        if (const Symbol* s = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee))) {
            if (s->declaredInvalid) {
                failCall(call); // ошибка сигнатуры объявления уже выдана — без каскада
                return;
            }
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
                    // F3: `StrChar` → конструктор нативного класса (единый помощник; литерал/`std::string` допустимы).
                    if (reg.store().isNativeClassType(d) && call.m_args) {
                        for (const auto& argNode : *call.m_args) {
                            const AstNodeBase* argVal = argNode.get();
                            if (argVal != nullptr && argVal->is<CallArgument>()) {
                                argVal = argVal->as<CallArgument>()->m_value.get();
                            }
                            if (argVal == nullptr) {
                                continue;
                            }
                            if (semantic::rejectStrCharNativeConstructor(m_actx.ctx(), m_actx.facts().exprType(*argVal), d, *argVal)) {
                                break;
                            }
                        }
                    }
                    // Конструктор record-класса разрешается ЕДИНЫМ резолвером перегрузок (как
                    // функции/методы): выбранная сигнатура задаёт приведение аргументов
                    // (`materializeArgCasts`), включая ковариантный upcast shared<D>→shared<B>.
                    // Нет подходящего объявленного конструктора — решение остаётся за C++
                    // (агрегатная инициализация/ошибка).
                    resolveConstructorCall(call, *s, d);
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
            // Типы фактических аргументов (разворачиваем CallArgument-обёртку).
            std::vector<TypeId> argTypes;
            argTypes.reserve(call.m_args->size());
            for (std::size_t i = 0; i < call.m_args->size(); ++i) {
                const AstNodeBase* argVal = (*call.m_args)[i].get();
                if (argVal != nullptr && argVal->is<CallArgument>()) {
                    argVal = argVal->as<CallArgument>()->m_value.get();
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
    // Вызов строкового ЗНАЧЕНИЯ как format-шаблона (`fmt(args...)`, runtime формат-строка):
    // динамическая проверка (рантайм-примитив `trust::formatDynamic`), результат — строка того же
    // семейства. Именованные аргументы требуют литеральной строки (пересчёт `{$name}` статический).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        const Symbol* calleeSym = m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee));
        if (calleeSym != nullptr && (calleeSym->decl == nullptr || calleeSym->decl->kind() != ParserToken::Kind::FuncDecl)) {
            const TypeId st = calleeSym->type.getTypeId();
            const TypeId sc = st != INVALID_TYPE_ID ? reg.store().desugaredTypeId(st) : INVALID_TYPE_ID;
            const TypeId narrowStr = reg.store().desugaredTypeId(reg.getType(type::StrChar));
            const TypeId wideStr = reg.store().desugaredTypeId(reg.getType(type::StrWChar));
            if (sc != INVALID_TYPE_ID && (sc == narrowStr || sc == wideStr)) {
                if (hasNamedArguments(call)) {
                    m_actx.ctx().report(call.range(), semantic::DiagId::Format, "named arguments are not supported when the format string is not a literal");
                    failCall(call);
                    return;
                }
                const TypeId resultType = sc == narrowStr ? reg.getType(type::StrChar) : reg.getType(type::StrWChar);
                m_actx.facts().setExprState(&call, QualType::fromTypeId(resultType).withInferred());
                if (const auto fmtId = m_actx.ctx().attrs().lookup(attr::Format); fmtId.has_value()) {
                    call.addAttr(*fmtId, /*manual=*/false);
                }
                return;
            }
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

// Конструктор record-класса: разрешается единым резолвером перегрузок (включая односимвольные
// литералы `C("Z")` → ctor-`Char` и ковариантность ссылок). Выбранная сигнатура задаёт
// приведение аргументов (`materializeArgCasts`). Прочие формы (агрегаты без объявленного
// конструктора) остаются на разрешении C++.
void CallTyper::resolveConstructorCall(CallExpr& call, const Symbol& symbol, TypeId denotedCanonical) {
    (void)denotedCanonical;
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
    const auto& rec = static_cast<const RecordDecl&>(*decl);
    if (hasNamedArguments(call)) {
        return; // именованные аргументы конструктора — отдельная ошибка/путь
    }
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    const std::vector<TypeId> charLiterals = callArgCharLiterals(m_actx, call);
    const std::vector<const AstNodeBase*> argNodes = callArgValueNodes(call);
    const ResolvedRecordConstructor resolved = resolveRecordConstructorSilent(m_actx, rec, argTypes, charLiterals, argNodes);
    if (resolved.signature == INVALID_TYPE_ID) {
        // Неоднозначность конструктора на односимвольном литерале — явная диагностика с
        // кандидатами и fix-it (DEF-4); прочие несоответствия остаются на разрешении C++.
        if (resolved.ambiguous && !resolved.candidateSignatures.empty()) {
            const std::string what = std::format("constructor of '{}'", m_actx.ctx().readTypes().printer().typeNameOf(denotedCanonical));
            (void)resolveCallOverloadWithTemplates(m_actx, resolved.candidateSignatures, argTypes, call.range(), what, charLiterals,
                                                   callArgCharLiteralSites(m_actx, call), argNodes);
        }
        return;
    }
    call.resolvedSignature = resolved.signature;
    m_container.materializeCallArrayLiterals(call, resolved.signature);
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
        const OverloadResolution r = resolveCallOverloadWithTemplates(m_actx, genericSigs, argumentTypes, call.range(), what, {}, {}, callArgValueNodes(call));
        if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
            failCall(call);
            return true;
        }
        call.boundArgs = boundArgumentNodes(*bound);
        call.resolvedSignature = r.effectiveSig;
        checkNonConstNativeRefArguments(m_actx, call, r.effectiveSig);
        m_container.materializeCallArrayLiterals(call, r.effectiveSig);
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
            reportBoundCandidatesFailure(m_actx, call.range(), gathered, sigs, what);
            failCall(call);
            return true;
        }
        const OverloadResolution r = resolveCall({m_actx.registry().read(), m_actx.registry().interner()}, candidates);
        if (r.chosen == INVALID_TYPE_ID) {
            reportBoundResolutionFailure(m_actx, call.range(), r, sigs, what);
            failCall(call);
            return true;
        }
        const TypeId chosen = r.chosen;
        // bound-аргументы выбираются ПО ИНДЕКСУ: два объявления могут делить один
        // TypeId (позиционная identity), поэтому сравнение сигнатур неоднозначно.
        EXPECT(r.chosenIndex < boundArgs.size() && "call: chosen candidate index is out of range");
        call.boundArgs = boundArgumentNodes(boundArgs[r.chosenIndex]);
        call.resolvedSignature = chosen;
        checkNonConstNativeRefArguments(m_actx, call, chosen);
        m_container.materializeCallArrayLiterals(call, chosen);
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
        OverloadResolution r =
            resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(), std::format("function '{}'", requiredText(*call.m_callee)),
                                             callArgCharLiterals(m_actx, call), callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
        if (r.chosen != INVALID_TYPE_ID) {
            // Эффективная сигнатура вызова: подставленные типы, пак развёрнут.
            // Имя/суффикс — от ОБЪЯВЛЕННОЙ (r.chosen).
            if (r.effectiveSig == INVALID_TYPE_ID) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotSubstitute, call.range());
                failCall(call);
                return true;
            }
            call.resolvedSignature = r.effectiveSig;
            checkNonConstNativeRefArguments(m_actx, call, r.effectiveSig);
            m_container.materializeCallArrayLiterals(call, r.effectiveSig);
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
                    reportBoundCandidatesFailure(m_actx, call.range(), gathered, opSigs, what);
                    failCall(call);
                    return true;
                }
                const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
                if (r.chosen == INVALID_TYPE_ID) {
                    reportBoundResolutionFailure(m_actx, call.range(), r, opSigs, what);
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
        const OverloadResolution r =
            resolveCallOverloadWithTemplates(m_actx, sigs, argTypes, call.range(), std::format("static member '{}'", requiredText(*call.m_callee)),
                                             callArgCharLiterals(m_actx, call), callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
        if (r.chosen == INVALID_TYPE_ID || r.effectiveSig == INVALID_TYPE_ID) {
            failCall(call);
            return;
        }
        call.resolvedSignature = r.effectiveSig;
        m_container.materializeCallArrayLiterals(call, r.effectiveSig);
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
    const auto resolved = resolveCallablePositional(m_actx, sigs, argTypes, call.range(), failure, /*templateAware=*/false,
                                                    std::format("static member '{}'", requiredText(*call.m_callee)), callArgCharLiterals(m_actx, call),
                                                    callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
    if (!resolved.has_value()) {
        failCall(call);
        return;
    }
    call.resolvedSignature = *resolved;
    m_container.materializeCallArrayLiterals(call, *resolved);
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
        const OverloadResolution r =
            resolveCallOverloadWithTemplates(m_actx, nativeSigs, argTypes, call.range(), std::format("native function '{}'", requiredText(*call.m_callee)),
                                             callArgCharLiterals(m_actx, call), callArgCharLiteralSites(m_actx, call), callArgValueNodes(call));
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
        m_container.materializeCallArrayLiterals(call, r.effectiveSig);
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
        // @print использует только std::format-стиль (не printf); аргументы проверяются статически.
        const std::string fmtText(requiredText(*fmt));
        const format_check::StyleDetection style = format_check::detect_format_style(fmtText);
        if (style.hasPrintf && !style.hasFormat) {
            m_actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                                "@print uses std::format syntax, but format string '{}' contains a printf-style conversion that would be printed literally; "
                                "use '{{}}' placeholders (e.g. '{{:.2f}}'), or format explicitly with @[format(\"printf\")] \"...\"(args)",
                                fmtText);
            return;
        }
        const std::vector<FormatArgInfo> args = collectFormatArgs(m_actx, call);
        checkStdFormatArgs(m_actx, fmtText, fmt.get(), args, 1, /*allowNamed=*/false, nullptr);
        return;
    }
    // Форматная строка std::format обязана быть КОНСТАНТНОЙ: литералы другого строкового семейства и
    // любое не-литеральное выражение диагностируются здесь (иначе ошибку даёт только C++).
    if (kind != ParserToken::Kind::StrChar8 && kind != ParserToken::Kind::StrChar16 && kind != ParserToken::Kind::StrChar32 &&
        kind != ParserToken::Kind::StrTChar) {
        m_actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                            "@print format string must be a StrChar or StrWChar literal: a runtime string cannot be a std::format format string "
                            "(to print a runtime value use @print(\"{{}}\", value))");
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
    format_check::FormatKind kind = format_check::FormatKind::Format;
    std::size_t idxBase = 0;
    if (fargs != nullptr && !fargs->empty()) {
        const std::string& first = fargs->at(0);
        if (first == attr::FormatPrintf) {
            kind = format_check::FormatKind::Printf;
            idxBase = 1;
        } else {
            bool allDigits = !first.empty();
            for (const char ch : first) {
                if (ch < '0' || ch > '9') {
                    allDigits = false;
                    break;
                }
            }
            if (!allDigits) {
                m_actx.ctx().report(call.range(), semantic::DiagId::Format, "unknown @[format@] argument '{}': expected \"printf\" or integer indices", first);
                return;
            }
        }
    }
    if (fargs != nullptr && fargs->size() > idxBase + 2) {
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "too many @[format@] arguments");
        return;
    }
    const auto parseIdx = [&](std::size_t rel, int def) -> std::optional<int> {
        if (fargs == nullptr || fargs->size() <= idxBase + rel) {
            return def;
        }
        const std::string& s = fargs->at(idxBase + rel);
        try {
            std::size_t used = 0;
            const int v = std::stoi(s, &used);
            if (used != s.size()) {
                return std::nullopt;
            }
            return v;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    };
    const std::optional<int> stringIdx = parseIdx(0, 1);
    const std::optional<int> firstToCheck = parseIdx(1, 2);
    if (!stringIdx.has_value() || !firstToCheck.has_value()) {
        // Аргументы атрибута — часть контракта объявления: нечисловой индекс не игнорируется молча.
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be integer literals");
        return;
    }
    if (*stringIdx < 1 || *firstToCheck < 1) {
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be positive (1-based)");
        return;
    }
    std::vector<FormatArgInfo> args = collectFormatArgs(m_actx, call);
    for (const FormatArgInfo& a : args) {
        if (!a.name.empty()) {
            m_actx.ctx().report(a.value ? a.value->range() : call.range(), semantic::DiagId::Format,
                                "named arguments are not supported for a function with @[format@] attribute");
            return;
        }
    }
    const std::size_t fmtPos = static_cast<std::size_t>(*stringIdx - 1);
    if (fmtPos >= args.size() || args[fmtPos].value == nullptr) {
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "format string argument index {} is out of range", *stringIdx);
        return;
    }
    const AstNodeBase* fmtArg = args[fmtPos].value;
    const ParserToken::Kind fk = fmtArg->kind();
    if (kind == format_check::FormatKind::Printf) {
        if (fk != ParserToken::Kind::StrChar) {
            m_actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
            return;
        }
        checkPrintfFormatArgs(m_actx, std::string(requiredText(*fmtArg)), fmtArg, args, static_cast<std::size_t>(*firstToCheck - 1));
        return;
    }
    if (fk != ParserToken::Kind::StrChar && fk != ParserToken::Kind::StrWChar) {
        m_actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
        return;
    }
    checkStdFormatArgs(m_actx, std::string(requiredText(*fmtArg)), fmtArg, args, static_cast<std::size_t>(*firstToCheck - 1), /*allowNamed=*/false, nullptr);
}

// callee - строковый литерал (StrWChar/StrChar): вызов-формат. Способ форматирования определяется
// явным префиксным атрибутом `@[format@]` (std::format) или `@[format("printf")@]` либо автоматически по содержимому
// литерала (printf-конверсии vs `{...}`/`{$name}`); неоднозначность — диагностика с требованием
// явного атрибута. Выбранный способ материализуется атрибутом на узле вызова; для format-стиля
// именованные плейсхолдеры пересчитываются в явные позиционные индексы (`CallExpr::formatString`).
void CallTyper::checkFormatStringArgs(CallExpr& call) {
    const auto* fmtNode = call.m_callee.get();
    if (!fmtNode || (fmtNode->kind() != ParserToken::Kind::StrChar && fmtNode->kind() != ParserToken::Kind::StrWChar)) {
        return;
    }
    const std::string fmt(requiredText(*fmtNode));
    const AttrPool& attrs = m_actx.ctx().attrs();
    const auto fmtAttr = attrs.lookup(attr::Format);
    std::optional<format_check::FormatKind> explicitKind;
    bool explicitAttr = false;
    const AstNodeAttr* fmtAttrNode = fmtNode->as_attr();
    if (fmtAttr.has_value() && fmtAttrNode != nullptr && fmtAttrNode->has_attr(*fmtAttr)) {
        explicitAttr = true;
        const std::vector<std::string>* a = fmtAttrNode->attr_args(*fmtAttr);
        if (a == nullptr || a->empty()) {
            explicitKind = format_check::FormatKind::Format;
        } else if (a->size() == 1 && a->at(0) == attr::FormatPrintf) {
            explicitKind = format_check::FormatKind::Printf;
        } else {
            m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format, "format literal attribute must be @[format@] or @[format(\"printf\")@]");
            return;
        }
    }
    format_check::FormatKind style = format_check::FormatKind::Format;
    if (explicitKind.has_value()) {
        style = *explicitKind;
    } else {
        const format_check::StyleDetection det = format_check::detect_format_style(fmt);
        if (det.hasFormat && det.hasPrintf) {
            m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format,
                                "ambiguous format style: string literal '{}' contains both printf and std::format placeholders; specify the format style "
                                "explicitly with @[format(\"printf\")@] or @[format@]",
                                fmt);
            return;
        }
        if (!det.hasFormat && !det.hasPrintf) {
            m_actx.ctx().report(fmtNode->range(), semantic::DiagId::Format,
                                "cannot infer format style of string literal '{}': it contains no printf or std::format placeholders; specify the format style "
                                "explicitly with @[format(\"printf\")@] or @[format@]",
                                fmt);
            return;
        }
        style = det.hasFormat ? format_check::FormatKind::Format : format_check::FormatKind::Printf;
    }
    // Автоматическая установка атрибута способа на узле вызова (единственное хранилище выбранного
    // способа: аргумент "printf" — printf-стиль, отсутствие аргументов — std::format).
    if (fmtAttr.has_value()) {
        call.addAttr(*fmtAttr, explicitAttr);
        if (style == format_check::FormatKind::Printf) {
            call.setAttrArgs(*fmtAttr, {std::string(attr::FormatPrintf)});
        }
    }
    std::vector<FormatArgInfo> args = collectFormatArgs(m_actx, call);
    if (style == format_check::FormatKind::Printf) {
        if (fmtNode->kind() == ParserToken::Kind::StrWChar) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticPrintfWideFormat, call.range());
            return;
        }
        for (const FormatArgInfo& a : args) {
            if (!a.name.empty()) {
                m_actx.ctx().report(a.value ? a.value->range() : call.range(), semantic::DiagId::Format,
                                    "named arguments are not supported for a printf-style format string");
                return;
            }
        }
        checkPrintfFormatArgs(m_actx, fmt, fmtNode, args, 0);
        return;
    }
    std::string rewritten;
    checkStdFormatArgs(m_actx, fmt, fmtNode, args, 0, /*allowNamed=*/true, &rewritten);
    if (!rewritten.empty() && rewritten != fmt) {
        call.formatString = rewritten;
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
