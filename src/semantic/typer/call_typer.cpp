// Типизация вызовов: формат-строки, выбор перегруженной/шаблонной сигнатуры,
// привязка аргументов и материализация многоточия. Выделено из ExprTyper как
// отдельная зона ответственности.
#include "semantic/core/type_materialization.hpp"
#include "types/type_read.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/solver.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/native_string_conversion.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/expr_typer.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "target/cpp_features.hpp"
#include "target/cpp_standard.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/call.hpp"
#include "types/intrinsics.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/ref_operation.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/type_subtype.hpp"
#include "types/names/type_names.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "ast/ident_name.hpp"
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
#include "types/registry/builtin_callables.hpp"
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

/// Материализует формат-вызов как обычный вызов (R68): формат-строка — аргумент 0 (`boundArguments`,
/// узел callee), затем фактические аргументы в синтаксическом порядке (обёртка `CallArgument`
/// разворачивается). Отдельного формат-специфического аргумента/поля выбора нет.
void bindFormatArguments(CallExpr& call, const AstNodeBase* formatArg) {
    EXPECT(formatArg != nullptr && "format call: format-string argument node is required");
    std::vector<BoundArgument> bound;
    bound.reserve(1 + (call.m_args ? call.m_args->size() : 0));
    bound.push_back(BoundArgument{formatArg, DeclId{}});
    if (call.m_args) {
        for (std::size_t i = 0; i < call.m_args->size(); ++i) {
            const AstNodeBase* value = ast::argumentValueAt(call, i);
            if (value != nullptr) {
                bound.push_back(BoundArgument{value, DeclId{}});
            }
        }
    }
    call.callResolution.setBoundArguments(std::move(bound));
}

/// Сигнатура встроенной вызываемой операции по виду дескриптора (единый владелец, R68):
/// сигнатуры print/format-семейства не строятся в точках вызова ad-hoc.
TypeId builtinSignatureOf(AnalysisContext& actx, BuiltinSignatureKind kind, TypeId fmtType) {
    if (kind == BuiltinSignatureKind::kNone) {
        return INVALID_TYPE_ID;
    }
    const TypeId autoType = actx.ctx().readTypes().getType(type_generic::Auto);
    EXPECT(autoType != INVALID_TYPE_ID && "builtin signature: Auto type is required for the variadic tail");
    switch (kind) {
    case BuiltinSignatureKind::kNone:
        return INVALID_TYPE_ID;
    case BuiltinSignatureKind::kPrintVariadic: {
        const TypeId voidType = actx.ctx().readTypes().getType(type::Void);
        EXPECT(voidType != INVALID_TYPE_ID && "print call: Void type is required for the builtin result");
        return actx.registry().interner().getOrCreateFunctionType(voidType, {autoType}, autoType);
    }
    case BuiltinSignatureKind::kFormatPrintf: {
        const TypeId fmt = fmtType != INVALID_TYPE_ID ? fmtType : actx.ctx().readTypes().getType(type::StrChar);
        EXPECT(fmt != INVALID_TYPE_ID && "format call: StrChar type is required for the format string");
        return actx.registry().interner().getOrCreateFunctionType(fmt, {fmt}, autoType);
    }
    case BuiltinSignatureKind::kFormatDynamic:
        EXPECT(fmtType != INVALID_TYPE_ID && "format call: result type is required for the format string");
        return fmtType != INVALID_TYPE_ID ? actx.registry().interner().getOrCreateFunctionType(fmtType, {fmtType}, autoType) : INVALID_TYPE_ID;
    }
    return INVALID_TYPE_ID;
}

/// Единый писатель выбора рантайм-операции: `DeclId` и вид сигнатуры — из дескриптора каталога
/// (R68: категория/сигнатура не задаются в точках вызова ad-hoc).
void applyRuntimeBuiltinSelection(AnalysisContext& actx, CallExpr& call, RuntimeSymbolId id, TypeId fmtType) {
    const std::optional<BuiltinCallableDescriptor> descriptor = builtinCallableOfDecl(runtimeSymbolDeclId(id));
    EXPECT(descriptor.has_value() && "runtime builtin operation must have a catalog descriptor");
    if (!descriptor.has_value()) {
        return;
    }
    applyCallSelection(call, descriptor->decl, builtinSignatureOf(actx, descriptor->signature(), fmtType), CallAxes{});
}

} // namespace

void CallTyper::failCall(CallExpr& call) const {
    // Единая точка отказа вызова: диагностику к этому моменту уже выдал вызывающий код.
    m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
}

bool CallTyper::typeIifCall(CallExpr& call) {
    if (ast::hasNamedArguments(call)) {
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
        if (c->selection.effectiveSignature == INVALID_TYPE_ID) {
            return false;
        }
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(c->selection.effectiveSignature);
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
    std::vector<TypeId> casts(3, INVALID_TYPE_ID);
    if (thenC != resultC) {
        casts[1] = resultT;
    }
    if (elseC != resultC) {
        casts[2] = resultT;
    }
    call.callResolution.setArgumentCasts(std::move(casts));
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
void CallTyper::typeFunctionValueCall(CallExpr& call, const FunctionTypeData& fd, const FuncDecl* directLambda, DeclId callOperator,
                                      TypeId callOperatorSignature) {
    if (ast::hasNamedArguments(call)) {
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
    EXPECT(callOperator.isValid() && "function value call: call-operator identity (DeclId) is required (R68)");
    EXPECT(callOperatorSignature != INVALID_TYPE_ID && "function value call: call-operator signature is required (R68)");
    if (callOperator.isValid() && callOperatorSignature != INVALID_TYPE_ID) {
        CallableOverload opRecord;
        opRecord.decl = callOperator;
        opRecord.signature = callOperatorSignature;
        m_actx.registry().callables().ensureOverload(std::move(opRecord));
        applyCallSelection(call, callOperator, callOperatorSignature, CallAxes{CallSyntax::kDirect, CallCalleeKind::kIndirect});
    }
    m_actx.facts().setExprType(&call, fd.returnType);
}
bool CallTyper::typeGenericCallable(CallExpr& call, TypeId signature, const FuncDecl* directLambda, TypeId expectedReturn, DeclId callOperator) {
    const std::string what = directLambda != nullptr ? std::string("generic lambda") : std::string("generic function value");
    if (ast::hasNamedArguments(call)) {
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
    const std::array<TypeId, 1> sigs{signature};
    std::vector<const AstNodeBase*> genericCallDecls;
    if (directLambda != nullptr) {
        genericCallDecls.push_back(directLambda);
    }
    BoundExtensionScope genericCallScope(m_actx, std::move(genericCallDecls));
    const BoundFreeExtensionProvider genericCallProvider = genericCallScope.provider();
    CallCandidateSet candidateSet = callCandidatesFromSignatures(std::span<const TypeId>(sigs), /*templateAware=*/true);
    candidateSet.entries.front().decl = callOperator;
    CallSite site;
    site.range = call.range();
    site.what = what;
    site.expectedReturn = expectedReturn;
    site.args = positionalCallArgs(m_actx, call);
    site.charSites = callArgCharLiteralSites(m_actx, call);
    const CallOutcome outcome = resolveCallSite(m_actx, site, candidateSet.entries, genericCallProvider);
    if (!outcome.resolved()) {
        failCall(call);
        return true;
    }
    EXPECT(callOperator.isValid() && "generic callable: call-operator identity (DeclId) is required (R68)");
    if (callOperator.isValid()) {
        CallableOverload opRecord;
        opRecord.decl = callOperator;
        opRecord.signature = signature;
        m_actx.registry().callables().ensureOverload(std::move(opRecord));
        applyCallSelection(call, callOperator, outcome.effectiveSignature(), CallAxes{CallSyntax::kDirect, CallCalleeKind::kIndirect});
    }
    m_container.materializeCallArrayLiterals(call, outcome.effectiveSignature());
    const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(outcome.effectiveSignature());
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

void CallTyper::typeOwnershipConversionCall(CallExpr& call, std::string_view name, bool toShared) {
    const std::size_t argc = call.m_args ? call.m_args->size() : 0;
    if (argc != 1 || ast::hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionArgs, call.range(), name, argc);
        failCall(call);
        return;
    }
    const AstNodeBase* arg = ast::argumentValueAt(call, 0);
    if (arg == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionArgs, call.range(), name, argc);
        failCall(call);
        return;
    }
    const QualType opState = m_actx.facts().exprState(*arg);
    const TypeId opType = opState.getTypeId();
    if (opType == INVALID_TYPE_ID) {
        failCall(call);
        return;
    }
    TypeSystem& treg = m_actx.registry();
    const TypeReadModel& reg = treg.read();
    const std::optional<RefType> fk = typeRefOf(opType);
    const RefOperationRule rule = refOperationRule(fk, toShared ? RefOperation::kPromote : RefOperation::kDemote);
    if (!rule.allowed) {
        m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(rule.diagnostic), call.range(), reg.printer().typeNameOf(opType));
        failCall(call);
        return;
    }
    if (opState.isConst()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionConst, call.range(), name);
        failCall(call);
        return;
    }
    // Конверсия опустошает источник: для синхронизированных ссылок смена вида владения не
    // определена (fail-closed; policy — свойство типа, не текста).
    if (refAccessPolicyOf(reg.store(), opType) != INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionPolicy, call.range(), name, reg.printer().typeNameOf(opType));
        failCall(call);
        return;
    }
    const QualType pointee = reg.store().getPointeeType(opState);
    if (!pointee.isValid()) {
        failCall(call);
        return;
    }
    const QualType result = treg.interner().applyRefType(pointee.withoutInferred(), toShared ? RefType::kShared : RefType::kUnique);
    if (!result.isValid()) {
        failCall(call);
        return;
    }
    m_actx.facts().setExprState(&call, result);
}

bool CallTyper::typeIntrinsicCall(CallExpr& call) {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    // Категория встроенной операции — из дескриптора по идентичности, материализованной
    // поиском имени (`IdentName::resolvedBuiltin`), а не из текста callee (R68).
    const auto* ident = call.m_callee->as<IdentName>();
    const std::optional<BuiltinCallableDescriptor> descriptor = ident != nullptr ? builtinCallableOfDecl(ident->resolvedBuiltin) : std::nullopt;
    if (!descriptor.has_value() || !descriptor->intrinsic().has_value()) {
        return false;
    }
    const IntrinsicId intrinsic = *descriptor->intrinsic();
    const std::string opName(descriptor->sourceName());
    // R68: вызов интринсика идентифицируется детерминированным `DeclId` из каталога;
    // категория callee (intrinsic) — в записи `Callable`, форма — обычный именованный вызов.
    applyCallSelection(call, descriptor->decl, INVALID_TYPE_ID, CallAxes{});
    switch (intrinsic) {
    case IntrinsicId::kIif:
        (void)typeIifCall(call);
        return true;
    case IntrinsicId::kSharedFromThis:
    case IntrinsicId::kWeakFromThis:
        typeSharedFromThisCall(call, opName, intrinsic == IntrinsicId::kWeakFromThis);
        return true;
    case IntrinsicId::kToShared:
    case IntrinsicId::kToUnique:
        typeOwnershipConversionCall(call, opName, intrinsic == IntrinsicId::kToShared);
        return true;
    case IntrinsicId::kSizeof:
    case IntrinsicId::kAlignof: {
        {
            const bool isSizeof = intrinsic == IntrinsicId::kSizeof;
            const std::string displayOp = isSizeof ? "sizeof" : "alignof";
            const std::size_t argc = call.m_args ? call.m_args->size() : 0;
            if (argc != 1) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return true;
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
                return true;
            }
            const TypeId canon = m_actx.registry().read().store().desugaredTypeId(operand);
            if (typeGroupOf(getTypeKind(canon)) == Group::kVoid) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return true;
            }
            const TypeId result = m_actx.ctx().readTypes().getType(type::UInt64);
            call.resultState = QualType::fromTypeId(result);
            m_actx.facts().setExprType(&call, result);
            return true;
        }
    }
    default:
        return false;
    }
}

void CallTyper::typeCallNode(CallExpr& call, TypeId expectedReturn) {
    if (typeIntrinsicCall(call)) {
        return;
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
    // Проверочный хук встроенной операции выбирается по дескриптору (R68), не по тексту callee.
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        const auto* calleeIdent = call.m_callee->as<IdentName>();
        if (const auto descriptor = calleeIdent != nullptr ? builtinCallableOfDecl(calleeIdent->resolvedBuiltin) : std::nullopt;
            descriptor.has_value() && descriptor->checker() == BuiltinCheckerKind::kPrintFormat) {
            checkPrintFormatFamily(call);
        }
    }
    const bool identCallee = call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident;
    const Symbol* calleeSymbol = identCallee ? m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee)) : nullptr;
    checkFormatArgs(call, calleeSymbol);
    if (typeQualifiedInstanceCall(call, expectedReturn)) {
        return;
    }
    if (typeImplicitMemberCallIfAny(call, expectedReturn)) {
        return;
    }
    if (identCallee) {
        if (calleeSymbol == nullptr) {
            // Встроенная вызываемая операция (рантайм-символ): идентичность материализована
            // поиском имени (`resolvedBuiltin`), сигнатура — из дескриптора каталога.
            const auto* calleeIdent = call.m_callee->as<IdentName>();
            const auto descriptor = calleeIdent != nullptr ? builtinCallableOfDecl(calleeIdent->resolvedBuiltin) : std::nullopt;
            if (descriptor.has_value() && descriptor->runtime().has_value()) {
                const TypeId sig = builtinSignatureOf(m_actx, descriptor->signature(), INVALID_TYPE_ID);
                applyCallSelection(call, descriptor->decl, sig, CallAxes{});
                if (sig != INVALID_TYPE_ID) {
                    if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sig); fd != nullptr) {
                        m_actx.facts().setExprType(&call, fd->returnType);
                    }
                }
            }
        }
        if (const Symbol* s = calleeSymbol) {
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
            // Квалифицированный вызов статического МЕТОДА record-типа (`C::make(...)`): символ
            // ищется в root по полному имени; признак static-метода — MethodTable типа-владельца
            // (единственный факт). Материализуем форму/владельца на callee для кодогена (R65).
            bool staticMemberCall = isStaticMemberSymbol(*s);
            if (!staticMemberCall && call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
                const auto* calleeIdent = call.m_callee->as<IdentName>();
                staticMemberCall = calleeIdent != nullptr && calleeIdent->resolvedStaticOwner != INVALID_TYPE_ID &&
                                   m_actx.ctx()
                                       .readTypes()
                                       .methods()
                                       .findStaticMethodInfo(calleeIdent->resolvedStaticOwner, utils::shortNameOf(requiredText(*call.m_callee)))
                                       .has_value();
            }
            if (staticMemberCall) {
                typeStaticMemberCall(call, *s, expectedReturn);
                return;
            }
            if (nativeFunc) {
                if (typeNativeCall(call, *s, fdecl, expectedReturn)) {
                    return;
                }
            }
            if (fdecl != nullptr && !nativeFunc) {
                if (typeTrustFunctionCall(call, *s, fdecl, expectedReturn)) {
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
                    // Идентичность call-operator'а — номинальный `DeclId` лямбды (closure-тип);
                    // без объявления (синтетический closure) — детерминированный builtin id сигнатуры.
                    DeclId callOperator = store.closureDeclarationIdOf(valueType);
                    if (!callOperator.isValid()) {
                        callOperator = builtinCallOperatorDeclId(m_actx.ctx().readTypes().identity(), signature);
                    }
                    if (!templateParams.empty()) {
                        typeGenericCallable(call, signature, nullptr, expectedReturn, callOperator);
                    } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                        typeFunctionValueCall(call, *fd, nullptr, callOperator, signature);
                    }
                } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(valueType)) {
                    // `:Function<...>` (`std::function`): вызов идёт через синтетическое объявление
                    // call-operator'а типа значения; идентичность — детерминированный builtin id сигнатуры.
                    const DeclId valueCallOp = builtinCallOperatorDeclId(m_actx.ctx().readTypes().identity(), valueType);
                    typeFunctionValueCall(call, *fd, nullptr, valueCallOp, valueType);
                } else {
                    // Значение вызывается, но не является функциональным типом (семантическая ошибка
                    // вне этого пути): фиксируем косвенную форму, объявления-callee нет.
                    applyIndirectSelection(call);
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
                } else if (reg.store().isRecordType(d) && reg.store().isRecordTemplate(d)) {
                    // Record-шаблон: конструктор объявлен на шаблоне; сигнатура инстанцируется по
                    // типу-цели (инстанциация от `coerceTemplateCtor`/ожидаемого типа). Без цели
                    // именованные аргументы не теряются молча — fail-closed диагностика.
                    TypeId target = call.resultType != INVALID_TYPE_ID ? call.resultType : expectedReturn;
                    const TypeId targetCanon = target != INVALID_TYPE_ID ? reg.store().desugaredTypeId(target) : INVALID_TYPE_ID;
                    const auto targetInst = targetCanon != INVALID_TYPE_ID ? reg.store().instanceOf(targetCanon) : std::nullopt;
                    const bool targetMatches = targetInst.has_value() && reg.store().desugaredTypeId(targetInst->templateOf) == d;
                    if (targetMatches) {
                        call.resultType = target;
                        m_actx.facts().setExprType(&call, targetCanon);
                        resolveConstructorCall(call, *s, d, targetCanon);
                    } else if (ast::hasNamedArguments(call)) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstructorNamedNoTarget, call.range(), reg.printer().typeNameOf(d));
                        failCall(call);
                    }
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
        if (calleeT == INVALID_TYPE_ID && calleeSymbol != nullptr) {
            calleeT = m_actx.types().typeNameOfSymbol(*calleeSymbol);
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
            const DeclId lambdaDecl = declarationIdOf(lambda);
            EXPECT(lambdaDecl.isValid() && "lambda literal call: lambda declaration has no DeclId (R68)");
            if (!templateParams.empty()) {
                typeGenericCallable(call, signature, &lambda, expectedReturn, lambdaDecl);
            } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                typeFunctionValueCall(call, *fd, &lambda, lambdaDecl, signature);
            }
        } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(ct)) {
            // Обычная лямбда — мономорфный функциональный тип (IIFE `( lambda )(args)`).
            const DeclId lambdaDecl = declarationIdOf(lambda);
            EXPECT(lambdaDecl.isValid() && "lambda literal call: lambda declaration has no DeclId (R68)");
            typeFunctionValueCall(call, *fd, &lambda, lambdaDecl, ct);
        }
    }
    // Вызов строкового ЗНАЧЕНИЯ как format-шаблона (`fmt(args...)`, runtime формат-строка):
    // динамическая проверка (рантайм-примитив `trust::formatDynamic`), результат — строка того же
    // семейства. Именованные аргументы требуют литеральной строки (пересчёт `{$name}` статический).
    if (identCallee) {
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        // Резолв символа каллер выполнен ОДИН раз в начале `typeCallNode` (`calleeSymbol`).
        const Symbol* calleeSym = calleeSymbol;
        if (calleeSym != nullptr && (calleeSym->decl == nullptr || calleeSym->decl->kind() != ParserToken::Kind::FuncDecl)) {
            const TypeId st = calleeSym->type.getTypeId();
            const TypeId sc = st != INVALID_TYPE_ID ? reg.store().desugaredTypeId(st) : INVALID_TYPE_ID;
            const TypeId narrowStr = reg.store().desugaredTypeId(reg.getType(type::StrChar));
            const TypeId wideStr = reg.store().desugaredTypeId(reg.getType(type::StrWChar));
            if (sc != INVALID_TYPE_ID && (sc == narrowStr || sc == wideStr)) {
                if (ast::hasNamedArguments(call)) {
                    m_actx.ctx().report(call.range(), semantic::DiagId::Format, "named arguments are not supported when the format string is not a literal");
                    failCall(call);
                    return;
                }
                const TypeId resultType = sc == narrowStr ? reg.getType(type::StrChar) : reg.getType(type::StrWChar);
                m_actx.facts().setExprState(&call, QualType::fromTypeId(resultType).withInferred());
                // Динамический format — обычный вызов функции рантайма `trust::formatDynamic`:
                // формат-строка (callee-выражение) — обычный аргумент 0; сигнатура вариативная.
                bindFormatArguments(call, call.m_callee.get());
                applyRuntimeBuiltinSelection(m_actx, call, RuntimeSymbolId::kFormatDynamic, resultType);
                return;
            }
        }
    }
    if (typeCallOperator(call, calleeSymbol)) {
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
    analyzeCallFilling(call, calleeSymbol);
    return;
}

// Явная функциональная форма instance-метода `X::m(x, args)` (R65): получатель — первый аргумент;
// разрешение единым ядром instance-метода на узлах вызова и получателя; `boundArguments` полной
// арности (слот 0 — получатель). true — форма распознана и обработана (успех или диагностика).
bool CallTyper::typeQualifiedInstanceCall(CallExpr& call, TypeId expectedReturn) {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const std::string_view calleeText = requiredText(*call.m_callee);
    const auto* calleeIdent = call.m_callee->as<IdentName>();
    // Владелец-тип квалифицированной формы материализован name resolution (R68).
    if (calleeIdent == nullptr || calleeIdent->resolvedStaticOwner == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId owner = calleeIdent->resolvedStaticOwner;
    const std::string_view memberName = utils::shortNameOf(calleeText);
    const TypeReadModel& treg = m_actx.registry().read();
    const TypeId ownerCanon = treg.store().desugaredTypeId(owner);
    const std::optional<MethodRef> inst = ownerCanon != INVALID_TYPE_ID ? treg.methods().findMethodInfo(ownerCanon, memberName) : std::nullopt;
    const std::optional<MethodRef> stat = ownerCanon != INVALID_TYPE_ID ? treg.methods().findStaticMethodInfo(ownerCanon, memberName) : std::nullopt;
    if (!inst.has_value() || inst->key.isStatic) {
        return false;
    }
    if (stat.has_value()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionQualifiedAmbiguous, call.range(), calleeText);
        failCall(call);
        return true;
    }
    if (!call.m_args || call.m_args->empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionConflictArgs, call.range(), calleeText);
        failCall(call);
        return true;
    }
    const AstNodeBase* receiverNode = ast::argumentValueAt(call, 0);
    if (receiverNode == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionConflictArgs, call.range(), calleeText);
        failCall(call);
        return true;
    }
    const TypeId receiverType = treg.store().desugaredTypeId(m_actx.facts().exprType(*receiverNode));
    // R2: уже разрешённый `MethodRef` передаётся ядру instance-метода (без повторного поиска).
    m_core.typer().typeExplicitInstanceCall(call, receiverNode, receiverType, *inst, expectedReturn);
    return true;
}

// R65: лексический поиск в теле типа — член скрывает внешнее имя (C++-модель): неквалифицированный
// `m(args)` в теле типа, если у типа-тела объявлен instance-метод `m`, разрешается ОБЩИМ
// method-путём (`resolveCall`), а не свободной функцией. true — вызов обработан.
bool CallTyper::typeImplicitMemberCallIfAny(CallExpr& call, TypeId expectedReturn) {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident || call.m_callee->as<IdentName>()->isTypeName() ||
        utils::isQualifiedName(requiredText(*call.m_callee))) {
        return false;
    }
    const TypeId bodyOwner = m_actx.namespaces().currentTypeBodyId();
    if (bodyOwner == INVALID_TYPE_ID) {
        return false;
    }
    const std::optional<MethodRef> implicitMember = m_actx.ctx().readTypes().methods().findMethodInfo(bodyOwner, requiredText(*call.m_callee));
    if (!implicitMember.has_value() || implicitMember->key.isStatic) {
        return false;
    }
    m_core.typer().typeImplicitMemberCall(call, bodyOwner, *implicitMember, expectedReturn);
    return true;
}

// Конструктор record-класса: разрешается единым резолвером перегрузок (включая односимвольные
// литералы `C("Z")` → ctor-`Char` и ковариантность ссылок). Выбранная сигнатура задаёт
// приведение аргументов (`materializeArgCasts`). Прочие формы (агрегаты без объявленного
// конструктора) остаются на разрешении C++.
void CallTyper::resolveConstructorCall(CallExpr& call, const Symbol& symbol, TypeId denotedCanonical, TypeId targetType) {
    if (!call.m_args) {
        return;
    }
    const AstNodeBase* decl = symbol.decl;
    // `C ::= :Class {...}` — это `TypeDecl` (Binary: left = имя, right = запись типа); саму запись
    // берём из правого узла. Нативные/иные объявления без записи — не ctor-контейнеры.
    if (decl != nullptr && decl->kind() == ParserToken::Kind::TypeDecl) {
        const auto* alias = decl->as<Binary>();
        decl = (alias != nullptr) ? alias->m_right.get() : nullptr;
    }
    if (decl == nullptr || decl->kind() != ParserToken::Kind::StructDecl) {
        // Native-класс/шаблон: конструктор-член в MethodTable под именем типа.
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        const TypeId d = reg.store().desugaredTypeId(denotedCanonical);
        if (d == INVALID_TYPE_ID || !(reg.store().isNativeClassType(d) || reg.store().isNativeTemplateType(d))) {
            return;
        }
        const bool hasNamed = ast::hasNamedArguments(call);
        const ResolvedBoundConstructor resolved = resolveNativeConstructorBound(m_actx, d, *call.m_args, call.range());
        if (resolved.resolved()) {
            applyResolvedConstructor(m_actx, call, resolved);
            m_container.materializeCallArrayLiterals(call, resolved.signature());
            return;
        }
        if (!hasNamed) {
            if (!resolved.error.empty()) {
                reportConstructorFailure(m_actx, resolved);
                failCall(call);
            }
            return;
        }
        if (!resolved.candidateSignatures.empty()) {
            reportConstructorFailure(m_actx, resolved);
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, call.range(), reg.printer().typeNameOf(d));
        }
        failCall(call);
        return;
    }
    const auto& rec = static_cast<const RecordDecl&>(*decl);
    const TypeId ctorTarget = targetType != INVALID_TYPE_ID ? targetType : denotedCanonical;
    const ResolvedBoundConstructor resolved = resolveRecordConstructorBound(m_actx, rec, *call.m_args, call.range(), ctorTarget);
    if (!resolved.resolved()) {
        if (!resolved.error.empty() || (resolved.ambiguous() && !resolved.candidateSignatures.empty())) {
            reportConstructorFailure(m_actx, resolved);
        } else if (resolved.candidateSignatures.empty() && ast::hasNamedArguments(call)) {
            // Нет объявленного конструктора, но есть named-аргументы: агрегатная инициализация полей.
            const TypeReadModel& reg = m_actx.ctx().readTypes();
            if (reg.store().isRecordTemplate(ctorTarget)) {
                const std::string what = std::format("aggregate initialization of '{}'", reg.printer().typeNameOf(ctorTarget));
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, call.range(), what);
                failCall(call);
                return;
            }
            if (!m_actx.ctx().target().supportsCppStandard(cppFeatureMinStandard(CppFeature::DesignatedInitializer))) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCppStandardTooLow, call.range(), "designated initializer",
                                                cppStandardSpelling(cppFeatureMinStandard(CppFeature::DesignatedInitializer)),
                                                m_actx.ctx().target().targetInfo().cpp_standard);
                failCall(call);
                return;
            }
            std::vector<std::pair<std::string, const AstNodeBase*>> raw;
            for (const auto& arg : *call.m_args) {
                if (!arg) {
                    continue;
                }
                if (arg->is<CallArgument>()) {
                    const auto& ca = static_cast<const CallArgument&>(*arg);
                    raw.emplace_back(std::string(ca.text()), ca.m_value.get());
                } else {
                    raw.emplace_back(std::string{}, arg.get());
                }
            }
            const AggregateFieldBinding binding = bindAggregateFields(m_actx, denotedCanonical, raw);
            if (!binding.ok) {
                const std::string what = std::format("aggregate initialization of '{}'", reg.printer().typeNameOf(denotedCanonical));
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, call.range(), what, binding.error);
                failCall(call);
                return;
            }
            call.callResolution.setBoundArguments(binding.boundArguments);
        }
        if (!call.selection.callee.isValid()) {
            // Объявленного конструктора нет (агрегатная инициализация/позиционная конструкция):
            // вызова объявления нет — callee-ось фиксирует агрегатную конструкцию без callable (R68).
            applyAggregateSelection(call);
        }
        return;
    }
    applyResolvedConstructor(m_actx, call, resolved);
    m_container.materializeCallArrayLiterals(call, resolved.signature());
}

// Вызов TrustLang-функции по имени: набор перегрузок, named/default binding, многоточие,
// generic-унификация и метаданные узла. true - вызов обработан (успех или диагностика),
// вызывающему нужно вернуться; false - это не вызов TrustLang-функции.
bool CallTyper::typeTrustFunctionCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl, TypeId expectedReturn) {
    // TrustLang-функция: перегрузку разрешает АНАЛИЗАТОР ВСЕГДА (в т.ч. при единственной
    // сигнатуре) - выбор сигнатуры, тип результата и допустимость аргументов определяет
    // компилятор, а не C++-слой. Набор из одной сигнатуры - вырожденный случай.
    std::vector<TypeId> sigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    // R66: кандидаты свободных функций для границ типовых параметров — из лексической области
    // объявления ограниченной сущности (definition-site), без ADL.
    BoundExtensionScope boundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const EllipsisInfo einfo = scanCallEllipsis(call);
    bool anyDefaults = false;
    for (std::size_t i = 0; i < sigs.size(); ++i) {
        if (const CallableParamInfo* info = overloadParamInfoAt(m_actx.ctx().readTypes().callables(), s, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool named = ast::hasNamedArguments(call);
    const std::vector<AstNodePtr> emptyArgs;
    const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
    const auto finishResolved = [&](const CallOutcome& out) {
        const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
        if (finalized.effectiveSignature == INVALID_TYPE_ID) {
            failCall(call);
            return;
        }
        checkNonConstNativeRefArguments(m_actx, call, finalized.effectiveSignature);
        m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
        m_actx.facts().setExprType(&call, finalized.returnType);
    };
    if (named || anyDefaults) {
        // Binding именованных/default аргументов выполняется ДО унификации шаблонов: каждый
        // кандидат (включая перегрузки) биндится по своим метаданным; generic-кандидаты
        // унифицируются по явно переданным аргументам (default-слоты не участвуют в выводе).
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAre, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
            return true;
        }
        const bool generic = fdecl->m_templateParams.has_value();
        CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, sigs, /*templateAware=*/generic);
        CallSite site = makeCallSite(
            m_actx, rawArgs,
            CallSiteSpec{call.range(), std::format("function '{}'", requiredText(*call.m_callee)), expectedReturn, nullptr, nullptr, /*bindArguments=*/true});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundFreeExtensions);
        if (!out.resolved()) {
            failCall(call);
            return true;
        }
        finishResolved(out);
        return true;
    }
    if (einfo.form != EllipsisForm::None) {
        // Многоточие в аргументах: позиции заполняются/повторяются - разрешать по типам
        // аргументов нельзя. Допустимо только при ЕДИНСТВЕННОЙ сигнатуре; материализацию
        // списка выполняет analyzeCallFilling (по selection.effectiveSignature ниже).
        if (fdecl->m_templateParams.has_value()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsisIn, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
        } else if (sigs.size() == 1) {
            const DeclId chosen = s.overloads.front();
            applyCallSelection(call, chosen, sigs.front(), CallAxes{});
            bindResolvedCalleeIdent(m_actx, call, chosen);
            if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sigs.front())) {
                m_actx.facts().setExprType(&call, fd->returnType);
            }
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionIs, call.range(), requiredText(*call.m_callee));
            discardEllipsisElements(*call.m_args, false);
            failCall(call);
        }
    } else {
        CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, sigs, /*templateAware=*/true);
        CallSite site = makeCallSite(
            m_actx, rawArgs,
            CallSiteSpec{call.range(), std::format("function '{}'", requiredText(*call.m_callee)), expectedReturn, nullptr, nullptr, /*bindArguments=*/false});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundFreeExtensions);
        if (out.resolved()) {
            finishResolved(out);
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
// `x.f(y)` как вызов свободной функции/расширения (R65): лексический поиск (простое имя +
// namespace-суженное `<Type>::f`), получатель — первый параметр. Факты резолва пишутся прямо
// на узел вызова (R1: один аксессор/факт формы вызова).
CallTyper::ExtensionCallState CallTyper::typeExtensionCall(Binary& memberCall, CallExpr& call, std::string_view memberName, TypeId receiverType,
                                                           TypeId expectedReturn, ExtensionReceiverRejection* receiverRejection) {
    ExtensionCandidateSet candidateSet{};
    ExtensionReceiverRejection rejection;
    if (!collectExtensionCandidates(m_actx, memberName, receiverType, candidateSet, &rejection)) {
        if (rejection.receiver != INVALID_TYPE_ID) {
            if (receiverRejection != nullptr) {
                *receiverRejection = std::move(rejection);
            } else {
                reportExtensionReceiverRejection(m_actx, call.range(), rejection);
            }
        }
        return ExtensionCallState::kNoCandidate;
    }
    if (!memberCall.m_left) {
        return ExtensionCallState::kNoCandidate;
    }
    // Синтаксический список аргументов свободного расширения: получатель — слот 0.
    std::vector<AstNodePtr> rawArgs;
    rawArgs.reserve(1 + (call.m_args ? call.m_args->size() : 0));
    rawArgs.push_back(memberCall.m_left);
    if (call.m_args) {
        for (const AstNodePtr& a : *call.m_args) {
            rawArgs.push_back(a);
        }
    }
    std::vector<TypeId> sigs;
    sigs.reserve(candidateSet.entries.size());
    for (const ExtensionCandidate& candidate : candidateSet.entries) {
        sigs.push_back(candidate.signature);
    }
    if (sigs.empty()) {
        return ExtensionCallState::kFailed;
    }
    const auto paramInfoAt = [&](std::size_t idx) -> const CallableParamInfo* {
        return idx < candidateSet.entries.size() && candidateSet.entries[idx].overload != nullptr ? &candidateSet.entries[idx].overload->params : nullptr;
    };
    bool generic = false;
    bool anyDefaults = false;
    for (std::size_t i = 0; i < sigs.size(); ++i) {
        if (const CallableParamInfo* info = paramInfoAt(i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
        }
        std::vector<TypeId> tparams;
        collectTemplateParams(m_actx.ctx().readTypes(), sigs[i], tparams);
        generic = generic || !tparams.empty();
        if (i < candidateSet.entries.size() && candidateSet.entries[i].overload != nullptr) {
            const CallableOverload& ov = *candidateSet.entries[i].overload;
            const AstNodeBase* ovNode = ov.decl.isValid() ? m_actx.ctx().declNodes().find(ov.decl) : nullptr;
            if (ovNode != nullptr && ovNode->is<FuncDecl>() && ovNode->as<FuncDecl>()->m_templateParams.has_value()) {
                generic = true;
            }
        }
    }
    BoundExtensionScope boundScope = BoundExtensionScope::forCandidates(m_actx, candidateSet);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const EllipsisInfo einfo = scanCallEllipsis(rawArgs);
    const bool named = ast::hasNamedArguments(rawArgs);
    const auto finishExtension = [&](const CallOutcome& out, std::vector<BoundArgument> boundNodes) -> ExtensionCallState {
        const TypeId resultType = finishCall(call, out, std::move(boundNodes));
        if (resultType == INVALID_TYPE_ID) {
            return ExtensionCallState::kFailed;
        }
        m_actx.facts().setExprType(&call, resultType);
        return ExtensionCallState::kResolved;
    };

    if (named || anyDefaults) {
        if (einfo.form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedDefaultArgumentsAre, call.range(), memberName);
            discardEllipsisElements(rawArgs, false);
            if (call.m_args) {
                discardEllipsisElements(*call.m_args, false);
            }
            return ExtensionCallState::kFailed;
        }
        CallCandidateSet records = extensionCallCandidates(candidateSet, [&](TypeId sig, const ExtensionCandidate& ec) {
            return callableCandidateIsTemplateAware(m_actx.ctx().readTypes(), m_actx.ctx().readTypes().callables(), sig, INVALID_TYPE_ID,
                                                    ec.overload != nullptr ? ec.overload->decl : DeclId{});
        });
        CallSite site = makeCallSite(
            m_actx, rawArgs, CallSiteSpec{call.range(), std::format("function '{}'", memberName), expectedReturn, nullptr, nullptr, /*bindArguments=*/true});
        const CallOutcome out = resolveCallSite(m_actx, site, records.entries, boundFreeExtensions);
        if (!out.resolved()) {
            return ExtensionCallState::kFailed;
        }
        return finishExtension(out, out.boundArguments);
    }
    if (einfo.form != EllipsisForm::None) {
        if (generic) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsisIn, call.range(), memberName);
            discardEllipsisElements(rawArgs, false);
            if (call.m_args) {
                discardEllipsisElements(*call.m_args, false);
            }
            return ExtensionCallState::kFailed;
        }
        if (sigs.size() != 1) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionIs, call.range(), memberName);
            discardEllipsisElements(rawArgs, false);
            if (call.m_args) {
                discardEllipsisElements(*call.m_args, false);
            }
            return ExtensionCallState::kFailed;
        }
        const ExtensionCandidate& sole = candidateSet.entries.front();
        CallOutcome out;
        out.resolution.chosen = sigs.front();
        out.resolution.effectiveSig = sigs.front();
        out.decl = sole.overload != nullptr ? sole.overload->decl : DeclId{};
        out.axes = CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction};
        out.sourceIndex = 0;
        out.candidateCount = candidateSet.entries.size();
        return finishExtension(out, {});
    }
    CallCandidateSet records = extensionCallCandidates(candidateSet, [&](TypeId sig, const ExtensionCandidate& ec) {
        return callableCandidateIsTemplateAware(m_actx.ctx().readTypes(), m_actx.ctx().readTypes().callables(), sig, INVALID_TYPE_ID,
                                                ec.overload != nullptr ? ec.overload->decl : DeclId{});
    });
    CallSite site = makeCallSite(
        m_actx, rawArgs, CallSiteSpec{call.range(), std::format("function '{}'", memberName), expectedReturn, nullptr, nullptr, /*bindArguments=*/false});
    const CallOutcome out = resolveCallSite(m_actx, site, records.entries, boundFreeExtensions);
    if (!out.resolved()) {
        return ExtensionCallState::kFailed;
    }
    std::vector<BoundArgument> finalBound;
    finalBound.reserve(rawArgs.size());
    for (const CallArgSite& arg : collectCallArgSites(m_actx, rawArgs)) {
        if (arg.node != nullptr) {
            finalBound.push_back(BoundArgument{arg.node, DeclId{}});
        }
    }
    return finishExtension(out, std::move(finalBound));
}

TypeId CallTyper::finishCall(CallExpr& call, const CallOutcome& out, std::vector<BoundArgument> boundNodes) {
    const TypeReadModel& read = m_actx.registry().read();
    const TypeId effective = out.effectiveSignature();
    const auto* fullFd = read.store().getTypeDataAs<FunctionTypeData>(read.store().desugaredTypeId(effective));
    if (fullFd == nullptr || fullFd->paramTypes.empty()) {
        return INVALID_TYPE_ID;
    }
    const DeclId chosenId = out.decl;
    const AstNodeBase* chosenNode = chosenId.isValid() ? m_actx.ctx().declNodes().find(chosenId) : nullptr;
    const FuncDecl* chosenFn = (chosenNode != nullptr && chosenNode->is<FuncDecl>()) ? chosenNode->as<FuncDecl>() : nullptr;
    const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
    if (finalized.effectiveSignature == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    if (chosenFn == nullptr) {
        call.callResolution.clearTemplateArguments();
    }
    if (!out.hasBoundArguments) {
        call.callResolution.setBoundArguments(std::move(boundNodes));
    }
    m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
    checkNonConstNativeRefArguments(m_actx, call, finalized.effectiveSignature);
    return finalized.returnType;
}

bool CallTyper::typeCallOperator(CallExpr& call, const Symbol* calleeSymbol) {
    // Вызов ЗНАЧЕНИЯ record/native-класса с объявленным оператором `()`: результат = его
    // returnType, арность/многоточие проверяются как у метода. Без `()` - явная ошибка
    // (не откладываем на C++). Не перехватываем: (1) именованные функции/значения
    // функционального типа (обработаны выше), (2) вызов-КОНСТРУКТОР по имени типа (`MyStr(...)`).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        TypeSystem& reg = m_actx.registry();
        const Symbol* calleeSym = calleeSymbol;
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
            DeclId opChosenDecl{};
            bool opBindingDone = false;
            bool opAnyDefaults = false;
            for (std::size_t i = 0; i < opSigs.size(); ++i) {
                if (const CallableParamInfo* info = methodParamInfoAt(*opInfo, i); info != nullptr && info->hasAnyDefault()) {
                    opAnyDefaults = true;
                    break;
                }
            }
            const bool opNamed = ast::hasNamedArguments(call);
            if ((opNamed || opAnyDefaults) && !hasEllipsisOp) {
                const std::string what = opWhat;
                const std::vector<AstNodePtr> emptyArgs;
                const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
                const CallCandidateSet candidateSet = methodCallCandidates(
                    *opInfo, opSigs,
                    [&](TypeId sig, std::size_t i) {
                        return i < opInfo->entries.size() &&
                               callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), sig, ctc, opInfo->entries[i].decl);
                    },
                    /*args=*/nullptr, methodImplicitObject(reg.read(), opInfo->owner, ctc), CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator});
                CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), what, INVALID_TYPE_ID, nullptr, nullptr, /*bindArguments=*/true});
                BoundExtensionScope opScope = BoundExtensionScope::forMethod(m_actx, *opInfo);
                const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, opScope.provider());
                if (!out.resolved()) {
                    failCall(call);
                    return true;
                }
                const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
                if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                    failCall(call);
                    return true;
                }
                opFuncType = finalized.effectiveSignature;
                opChosenDecl = out.decl;
                opBindingDone = true;
            }
            if (!opBindingDone) {
                if (opSigs.size() == 1 && hasEllipsisOp) {
                    opFuncType = opSigs.front();
                    opChosenDecl = opInfo->entries.empty() ? DeclId{} : opInfo->entries.front().decl;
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
                    opChosenDecl = resolvedOp->decl;
                }
                EXPECT(opChosenDecl.isValid() && "call operator '()': chosen declaration has no DeclId (R68)");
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
            if (!opBindingDone) {
                // Непренумерованная форма (без named/default-binding): выбор оператора пишется
                // единым писателем `CallSelection` (факты привязки уже записаны выше, не перетираем).
                applyCallSelection(call, opChosenDecl, getUnqualifiedType(opFuncType), CallAxes{CallSyntax::kDirect, CallCalleeKind::kOperator}, opInfo->owner);
            }
            m_actx.facts().setExprType(&call, fd->returnType);
        }
    }
    return false;
}

void CallTyper::typeStaticMemberCall(CallExpr& call, const Symbol& s, TypeId expectedReturn) {
    const CallAxes staticAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction};
    const std::vector<TypeId> sigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    const FuncDecl* fdecl = (s.decl != nullptr && s.decl->is<FuncDecl>()) ? s.decl->as<FuncDecl>() : nullptr;
    // Владелец статического члена — факт выбора (`selection.methodOwner`): кодоген проецирует
    // `<Owner>::<member>` по нему и не выводит владельца из текста callee (R68).
    TypeId staticOwner = INVALID_TYPE_ID;
    if (const auto* calleeIdent = (call.m_callee != nullptr) ? call.m_callee->as<IdentName>() : nullptr; calleeIdent != nullptr) {
        staticOwner = calleeIdent->resolvedStaticOwner;
    }
    if (staticOwner == INVALID_TYPE_ID && fdecl != nullptr) {
        staticOwner = fdecl->m_nativeOwner;
    }
    // R66: scope-aware границы типовых параметров статического члена — область ОБЪЯВЛЕНИЯ члена.
    BoundExtensionScope memberBoundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider memberFreeExtensions = memberBoundScope.provider();
    const bool named = ast::hasNamedArguments(call);
    bool anyDefaults = false;
    for (std::size_t i = 0; i < s.overloads.size(); ++i) {
        if (const CallableParamInfo* info = overloadParamInfoAt(m_actx.ctx().readTypes().callables(), s, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const bool generic = fdecl != nullptr && fdecl->m_templateParams.has_value();
    const auto finishStatic = [&](const CallOutcome& out) {
        const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out, s.decl);
        if (finalized.effectiveSignature == INVALID_TYPE_ID) {
            failCall(call);
            return;
        }
        m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
        m_actx.facts().setExprType(&call, finalized.returnType);
    };
    if (named || anyDefaults) {
        const std::string what = std::format("static member '{}'", requiredText(*call.m_callee));
        const std::vector<AstNodePtr> emptyArgs;
        const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
        CallCandidateSet candidateSet =
            symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, sigs, /*templateAware=*/generic, staticAxes, nullptr, staticOwner);
        CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), what, expectedReturn, nullptr, nullptr, /*bindArguments=*/true});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, memberFreeExtensions);
        if (!out.resolved()) {
            failCall(call);
            return;
        }
        finishStatic(out);
        return;
    }
    const std::vector<TypeId> argTypes = callArgTypes(m_actx, call);
    // Generic статический метод: явный вывод типовых аргументов (тот же конвейер, что у
    // свободной generic-функции). C++-имя члена НЕ манглируется — выведенные аргументы кодоген
    // печатает явно (`Owner::member<T...>(...)`).
    if (fdecl != nullptr && fdecl->m_templateParams.has_value()) {
        CallCandidateSet candidateSet =
            symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, sigs, /*templateAware=*/true, staticAxes, nullptr, staticOwner);
        const std::vector<AstNodePtr> emptyStaticArgs;
        const auto& rawStaticArgs = call.m_args ? *call.m_args : emptyStaticArgs;
        CallSite site = makeCallSite(m_actx, rawStaticArgs,
                                     CallSiteSpec{call.range(), std::format("static member '{}'", requiredText(*call.m_callee)), expectedReturn, nullptr,
                                                  nullptr, /*bindArguments=*/false});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, memberFreeExtensions);
        if (!out.resolved()) {
            failCall(call);
            return;
        }
        finishStatic(out);
        return;
    }
    const CallFailureText failure{std::format("call to overloaded static member '{}' is ambiguous", requiredText(*call.m_callee)),
                                  std::format("no matching overload for static member '{}' with {} argument(s)", requiredText(*call.m_callee), argTypes.size()),
                                  std::format("static member '{}' cannot be instantiated", requiredText(*call.m_callee)),
                                  /*ambiguousCount=*/true};
    if (std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError3, call.range(), failure.uninstantiable);
        failCall(call);
        return;
    }
    CallCandidateSet candidateSet =
        symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, sigs, /*templateAware=*/false, staticAxes, nullptr, staticOwner);
    const std::vector<AstNodePtr> emptyStaticArgs;
    const auto& rawStaticArgs = call.m_args ? *call.m_args : emptyStaticArgs;
    CallSite site = makeCallSite(m_actx, rawStaticArgs,
                                 CallSiteSpec{call.range(), std::format("static member '{}'", requiredText(*call.m_callee)), INVALID_TYPE_ID, &failure, nullptr,
                                              /*bindArguments=*/false});
    const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, memberFreeExtensions);
    if (!out.resolved()) {
        failCall(call);
        return;
    }
    finishStatic(out);
    return;
}

bool CallTyper::typeNativeCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl, TypeId expectedReturn) {
    BoundExtensionScope boundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const bool named = ast::hasNamedArguments(call);
    bool anyDefaults = false;
    for (std::size_t i = 0; i < s.overloads.size(); ++i) {
        if (const CallableParamInfo* info = overloadParamInfoAt(m_actx.ctx().readTypes().callables(), s, i); info != nullptr && info->hasAnyDefault()) {
            anyDefaults = true;
            break;
        }
    }
    const std::vector<TypeId> nativeSigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    const auto nativeSymbolIsQualified = [&]() -> bool {
        std::string nativeSymbolStorage;
        if (fdecl != nullptr) {
            nativeSymbolStorage = std::string(m_actx.ctx().declCppFacts().cppNameOf(fdecl->declId()));
        }
        if (nativeSymbolStorage.empty()) {
            nativeSymbolStorage = s.name;
        }
        if (utils::isQualifiedName(nativeSymbolStorage)) {
            return true;
        }
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOverloaded, call.range(), requiredText(*call.m_callee));
        failCall(call);
        return false;
    };
    const auto finishNative = [&](const CallOutcome& out) {
        const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out);
        if (finalized.effectiveSignature == INVALID_TYPE_ID) {
            failCall(call);
            return;
        }
        m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
        m_actx.facts().setExprType(&call, finalized.returnType);
    };
    if (named || anyDefaults) {
        const bool overl = s.overloads.size() > 1;
        if (overl && !nativeSymbolIsQualified()) {
            return true;
        }
        const std::string what = std::format("function '{}'", requiredText(*call.m_callee));
        const std::vector<AstNodePtr> emptyArgs;
        const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
        CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, nativeSigs, /*templateAware=*/false);
        CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), what, expectedReturn, nullptr, nullptr, /*bindArguments=*/true});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundFreeExtensions);
        if (!out.resolved()) {
            failCall(call);
            return true;
        }
        finishNative(out);
        return true;
    }
    // Перегрузка нативной функции. Символ C-линковки (`extern "C"`, имя без '::')
    // перегружать НЕЛЬЗЯ: у всех сигнатур одно C++-имя. C++-символ (`%lib::f`)
    // перегружается естественно: резолвим ради ТИПА РЕЗУЛЬТАТА и проверки аргументов,
    // имя символа при этом не манглируется.
    if (s.overloads.size() > 1) {
        if (!nativeSymbolIsQualified()) {
            return true;
        }
        CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes().callables(), s, nativeSigs, /*templateAware=*/true);
        const std::vector<AstNodePtr> emptyNativeArgs;
        const auto& rawNativeArgs = call.m_args ? *call.m_args : emptyNativeArgs;
        CallSite site = makeCallSite(m_actx, rawNativeArgs,
                                     CallSiteSpec{call.range(), std::format("native function '{}'", requiredText(*call.m_callee)), expectedReturn, nullptr,
                                                  nullptr, /*bindArguments=*/false});
        const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, boundFreeExtensions);
        if (!out.resolved()) {
            failCall(call);
            return true;
        }
        finishNative(out);
        return true;
    }
    // Единственная сигнатура нативной функции: вырожденный набор кандидатов проходит через
    // единый финишер (CallSelection + CallResolution): эффективная сигнатура и идентичность
    // выбранного объявления материализуются всегда. Целевые C++-преобразования аргументов
    // остаются делегированными целевому контракту (R4), но не отменяют факт выбора.
    if (const TypeId singleRaw = s.type.getTypeId(); singleRaw != INVALID_TYPE_ID && s.overloads.size() == 1) {
        const TypeId singleSig = getUnqualifiedType(singleRaw);
        const auto* singleFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(m_actx.ctx().readTypes().store().desugaredTypeId(singleSig));
        if (singleFd != nullptr) {
            CallOutcome out;
            out.resolution.chosen = singleSig;
            out.resolution.effectiveSig = singleSig;
            out.decl = s.overloads.front();
            out.axes = CallAxes{};
            out.sourceIndex = 0;
            out.candidateCount = 1;
            out.anyCandidateBuilt = true;
            const FinalizedCall finalized = finalizeResolvedCall(m_actx, call, out, s.decl);
            if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                failCall(call);
                return true;
            }
            m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
            m_actx.facts().setExprType(&call, finalized.returnType);
            return true;
        }
    }
    return false;
}

void CallTyper::checkPrintFormatFamily(CallExpr& call) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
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

void CallTyper::checkFormatArgs(CallExpr& call, const Symbol* sym) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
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
    const format_check::FormatDeclParse declared = format_check::parse_format_decl_args(fargs);
    switch (declared.error) {
    case format_check::FormatDeclError::kNone:
        break;
    case format_check::FormatDeclError::kUnknownArgument:
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "unknown @[format@] argument '{}': expected \"printf\" or integer indices",
                            declared.badArg);
        return;
    case format_check::FormatDeclError::kTooManyArguments:
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "too many @[format@] arguments");
        return;
    case format_check::FormatDeclError::kNotInteger:
        // Аргументы атрибута — часть контракта объявления: нечисловой индекс не игнорируется молча.
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be integer literals");
        return;
    case format_check::FormatDeclError::kNotPositive:
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be positive (1-based)");
        return;
    }
    const format_check::FormatKind kind = declared.contract.kind;
    const std::size_t stringIdx = declared.contract.stringIdx;
    const std::size_t firstToCheck = declared.contract.firstToCheck;
    std::vector<FormatArgInfo> args = collectFormatArgs(m_actx, call);
    for (const FormatArgInfo& a : args) {
        if (!a.name.empty()) {
            m_actx.ctx().report(a.value ? a.value->range() : call.range(), semantic::DiagId::Format,
                                "named arguments are not supported for a function with @[format@] attribute");
            return;
        }
    }
    const std::size_t fmtPos = stringIdx - 1;
    if (fmtPos >= args.size() || args[fmtPos].value == nullptr) {
        m_actx.ctx().report(call.range(), semantic::DiagId::Format, "format string argument index {} is out of range", stringIdx);
        return;
    }
    const AstNodeBase* fmtArg = args[fmtPos].value;
    const ParserToken::Kind fk = fmtArg->kind();
    if (kind == format_check::FormatKind::Printf) {
        if (fk != ParserToken::Kind::StrChar) {
            m_actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
            return;
        }
        checkPrintfFormatArgs(m_actx, std::string(requiredText(*fmtArg)), fmtArg, args, firstToCheck - 1);
        return;
    }
    if (fk != ParserToken::Kind::StrChar && fk != ParserToken::Kind::StrWChar) {
        m_actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
        return;
    }
    checkStdFormatArgs(m_actx, std::string(requiredText(*fmtArg)), fmtArg, args, firstToCheck - 1, /*allowNamed=*/false, nullptr);
}

// callee - строковый литерал (StrWChar/StrChar): вызов-формат. Способ форматирования определяется
// явным префиксным атрибутом `@[format@]` (std::format) или `@[format("printf")@]` либо автоматически по содержимому
// литерала (printf-конверсии vs `{...}`/`{$name}`); неоднозначность — диагностика с требованием
// явного атрибута. Формат-вызов — обычный вызов выбранного callee (R68): формат-строка
// материализуется АРГУМЕНТОМ 0 (`boundArguments`, для named-пересчёта текст литерала переписывается
// `{$name}` → `{N}`), callee — синтетическое объявление `std::format` либо runtime-функция
// `trust::formatPrintf` с валидной вариативной сигнатурой.
void CallTyper::checkFormatStringArgs(CallExpr& call) {
    const auto* fmtNode = call.m_callee.get();
    if (!fmtNode || (fmtNode->kind() != ParserToken::Kind::StrChar && fmtNode->kind() != ParserToken::Kind::StrWChar)) {
        return;
    }
    const std::string fmt(requiredText(*fmtNode));
    const AttrPool& attrs = m_actx.ctx().attrs();
    const auto fmtAttr = attrs.lookup(attr::Format);
    std::optional<format_check::FormatKind> explicitKind;
    const AstNodeAttr* fmtAttrNode = fmtNode->as_attr();
    if (fmtAttr.has_value() && fmtAttrNode != nullptr && fmtAttrNode->has_attr(*fmtAttr)) {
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
        bindFormatArguments(call, fmtNode);
        applyRuntimeBuiltinSelection(m_actx, call, RuntimeSymbolId::kFormatPrintf, INVALID_TYPE_ID);
        return;
    }
    std::string rewritten;
    checkStdFormatArgs(m_actx, fmt, fmtNode, args, 0, /*allowNamed=*/true, &rewritten);
    // Переписанная формат-строка (`{$name}` → `{N}`) материализуется в самом литерале-аргументе:
    // отдельного поля выбора нет — кодоген печатает обычный аргумент вызова.
    if (!rewritten.empty() && rewritten != fmt && call.m_callee && call.m_callee->is<Literal>()) {
        call.m_callee->as<Literal>()->setTextInterned(rewritten);
    }
    bindFormatArguments(call, fmtNode);
    const TypeId fmtType = m_actx.ctx().readTypes().getType(fmtNode->kind() == ParserToken::Kind::StrWChar ? type::StrWChar : type::StrChar);
    std::vector<TypeId> paramTypes;
    paramTypes.reserve(1 + (call.m_args ? call.m_args->size() : 0));
    paramTypes.push_back(fmtType);
    for (const TypeId argType : callArgTypes(m_actx, call)) {
        paramTypes.push_back(argType);
    }
    const TypeId effectiveSig = m_actx.registry().interner().getOrCreateFunctionType(fmtType, paramTypes);
    applyCallSelection(call, builtinStdFormatDeclId(), effectiveSig, CallAxes{});
}

// Многоточие в аргументах ВЫЗОВА ФУНКЦИИ (`... expr ...` / `...`): резолв сигнатуры + ЕДИНЫЙ

void CallTyper::analyzeCallFilling(CallExpr& call, const Symbol* sym) {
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
    // Сигнатура: именованная функция или значение функционального типа (`sym` — уже разрешённый
    // символ callee, однократный `resolveSimple`).
    // Сигнатура: для ПЕРЕГРУЖЕННОГО имени - выбранная семантикой (call.selection.effectiveSignature);
    // иначе - единственная сигнатура символа.
    const FunctionTypeData* fd = nullptr;
    if (call.selection.effectiveSignature != INVALID_TYPE_ID) {
        fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature);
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
