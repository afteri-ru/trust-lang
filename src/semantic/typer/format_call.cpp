#include "semantic/typer/format_call.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr_builtin.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/verify/format_check.hpp"
#include "symbols/table/symbol.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "utils/strings.hpp"

#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace trust::semantic {

namespace {

/// Аргументы формат-вызова: значение (развёрнутый CallArgument), тип и имя (пусто — позиционный).
/// Проекция ЕДИНОГО сборщика `collectCallArgSites` ([fact.single-derivation]: без второго разворота аргументов).
std::vector<FormatArgInfo> collectFormatArgs(AnalysisContext& actx, const CallExpr& call) {
    std::vector<FormatArgInfo> out;
    if (!call.m_args) {
        return out;
    }
    for (const CallArgSite& site : collectCallArgSites(actx, *call.m_args)) {
        out.push_back({site.node, site.type, std::string(site.name)});
    }
    return out;
}

} // namespace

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
        if (!ok && arg.value->kind() == ParserToken::Kind::StrChar && reg.store().desugaredTypeId(arg.type) == reg.getType(type::String) &&
            convs[j].expect == format_check::Expect::StrChar) {
            ok = true;
        }
        if (!ok && arg.value->kind() == ParserToken::Kind::StrWChar && reg.store().desugaredTypeId(arg.type) == reg.getType(type::WString) &&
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

/// Материализует формат-вызов как обычный вызов ([call.single-entity-and-axes]): формат-строка — аргумент 0 (`boundArguments`,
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
        const TypeId fmt = fmtType != INVALID_TYPE_ID ? fmtType : actx.ctx().readTypes().getType(type::String);
        EXPECT(fmt != INVALID_TYPE_ID && "format call: std::string type is required for the format string");
        return actx.registry().interner().getOrCreateFunctionType(fmt, {fmt}, autoType);
    }
    case BuiltinSignatureKind::kFormatDynamic:
        EXPECT(fmtType != INVALID_TYPE_ID && "format call: result type is required for the format string");
        return fmtType != INVALID_TYPE_ID ? actx.registry().interner().getOrCreateFunctionType(fmtType, {fmtType}, autoType) : INVALID_TYPE_ID;
    }
    return INVALID_TYPE_ID;
}

void applyRuntimeBuiltinSelection(AnalysisContext& actx, CallExpr& call, RuntimeSymbolId id, TypeId fmtType) {
    const std::optional<BuiltinCallableDescriptor> descriptor = builtinCallableOfDecl(runtimeSymbolDeclId(id));
    EXPECT(descriptor.has_value() && "runtime builtin operation must have a catalog descriptor");
    if (!descriptor.has_value()) {
        return;
    }
    applyCallSelection(call, descriptor->decl, builtinSignatureOf(actx, descriptor->signature(), fmtType), directFunctionAxes());
}

void checkPrintFormatFamily(AnalysisContext& actx, const CallExpr& call) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    if (!call.m_args || call.m_args->empty()) {
        actx.ctx().report(call.range(), semantic::DiagId::Format, "@print requires a format string literal");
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
            actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                              "@print uses std::format syntax, but format string '{}' contains a printf-style conversion that would be printed literally; "
                              "use '{{}}' placeholders (e.g. '{{:.2f}}'), or format explicitly with @[format(\"printf\")] \"...\"(args)",
                              fmtText);
            return;
        }
        const std::vector<FormatArgInfo> args = collectFormatArgs(actx, call);
        checkStdFormatArgs(actx, fmtText, fmt.get(), args, 1, /*allowNamed=*/false, nullptr);
        return;
    }
    // Форматная строка std::format обязана быть КОНСТАНТНОЙ: литералы другого строкового семейства и
    // любое не-литеральное выражение диагностируются здесь (иначе ошибку даёт только C++).
    if (kind != ParserToken::Kind::StrChar8 && kind != ParserToken::Kind::StrChar16 && kind != ParserToken::Kind::StrChar32 &&
        kind != ParserToken::Kind::StrTChar) {
        actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                          "@print format string must be a std::string or std::wstring literal: a runtime string cannot be a std::format format string "
                          "(to print a runtime value use @print(\"{{}}\", value))");
        return;
    }
    actx.ctx().report(fmt->range(), semantic::DiagId::Format,
                      "@print format string literal of another string family is not supported: std::format accepts only std::string/std::wstring "
                      "format strings (convert the value explicitly with toNarrow/toWide/toUtf8/toUtf16/toUtf32)");
}

void checkFormatArgs(AnalysisContext& actx, const CallExpr& call, const Symbol* sym) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    if (!sym || !sym->decl || sym->decl->kind() != ParserToken::Kind::FuncDecl) {
        return;
    }
    const auto& f = static_cast<const FuncDecl&>(*sym->decl);
    const AttrPool& attrs = actx.ctx().attrs();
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
        actx.ctx().report(call.range(), semantic::DiagId::Format, "unknown @[format@] argument '{}': expected \"printf\" or integer indices", declared.badArg);
        return;
    case format_check::FormatDeclError::kTooManyArguments:
        actx.ctx().report(call.range(), semantic::DiagId::Format, "too many @[format@] arguments");
        return;
    case format_check::FormatDeclError::kNotInteger:
        // Аргументы атрибута — часть контракта объявления: нечисловой индекс не игнорируется молча.
        actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be integer literals");
        return;
    case format_check::FormatDeclError::kNotPositive:
        actx.ctx().report(call.range(), semantic::DiagId::Format, "@[format@] argument indices must be positive (1-based)");
        return;
    }
    const format_check::FormatKind kind = declared.contract.kind;
    const std::size_t stringIdx = declared.contract.stringIdx;
    const std::size_t firstToCheck = declared.contract.firstToCheck;
    std::vector<FormatArgInfo> args = collectFormatArgs(actx, call);
    for (const FormatArgInfo& a : args) {
        if (!a.name.empty()) {
            actx.ctx().report(a.value ? a.value->range() : call.range(), semantic::DiagId::Format,
                              "named arguments are not supported for a function with @[format@] attribute");
            return;
        }
    }
    const std::size_t fmtPos = stringIdx - 1;
    if (fmtPos >= args.size() || args[fmtPos].value == nullptr) {
        actx.ctx().report(call.range(), semantic::DiagId::Format, "format string argument index {} is out of range", stringIdx);
        return;
    }
    const AstNodeBase* fmtArg = args[fmtPos].value;
    const ParserToken::Kind fk = fmtArg->kind();
    if (kind == format_check::FormatKind::Printf) {
        if (fk != ParserToken::Kind::StrChar) {
            actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
            return;
        }
        checkPrintfFormatArgs(actx, std::string(requiredText(*fmtArg)), fmtArg, args, firstToCheck - 1);
        return;
    }
    if (fk != ParserToken::Kind::StrChar && fk != ParserToken::Kind::StrWChar) {
        actx.ctx().report(fmtArg->range(), semantic::DiagId::Format, "format string is not a string literal");
        return;
    }
    checkStdFormatArgs(actx, std::string(requiredText(*fmtArg)), fmtArg, args, firstToCheck - 1, /*allowNamed=*/false, nullptr);
}

// callee - строковый литерал (std::wstring/std::string): вызов-формат. Способ форматирования определяется
// явным префиксным атрибутом `@[format@]` (std::format) или `@[format("printf")@]` либо автоматически по содержимому
// литерала (printf-конверсии vs `{...}`/`{$name}`); неоднозначность — диагностика с требованием
// явного атрибута. Формат-вызов — обычный вызов выбранного callee ([call.single-entity-and-axes]): формат-строка
// материализуется АРГУМЕНТОМ 0 (`boundArguments`, для named-пересчёта текст литерала переписывается
// `{$name}` → `{N}`), callee — синтетическое объявление `std::format` либо runtime-функция
// `trust::formatPrintf` с валидной вариативной сигнатурой.
void checkFormatStringArgs(AnalysisContext& actx, CallExpr& call) {
    const auto* fmtNode = call.m_callee.get();
    if (!fmtNode || (fmtNode->kind() != ParserToken::Kind::StrChar && fmtNode->kind() != ParserToken::Kind::StrWChar)) {
        return;
    }
    const std::string fmt(requiredText(*fmtNode));
    const AttrPool& attrs = actx.ctx().attrs();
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
            actx.ctx().report(fmtNode->range(), semantic::DiagId::Format, "format literal attribute must be @[format@] or @[format(\"printf\")@]");
            return;
        }
    }
    format_check::FormatKind style = format_check::FormatKind::Format;
    if (explicitKind.has_value()) {
        style = *explicitKind;
    } else {
        const format_check::StyleDetection det = format_check::detect_format_style(fmt);
        if (det.hasFormat && det.hasPrintf) {
            actx.ctx().report(fmtNode->range(), semantic::DiagId::Format,
                              "ambiguous format style: string literal '{}' contains both printf and std::format placeholders; specify the format style "
                              "explicitly with @[format(\"printf\")@] or @[format@]",
                              fmt);
            return;
        }
        if (!det.hasFormat && !det.hasPrintf) {
            actx.ctx().report(fmtNode->range(), semantic::DiagId::Format,
                              "cannot infer format style of string literal '{}': it contains no printf or std::format placeholders; specify the format style "
                              "explicitly with @[format(\"printf\")@] or @[format@]",
                              fmt);
            return;
        }
        style = det.hasFormat ? format_check::FormatKind::Format : format_check::FormatKind::Printf;
    }
    std::vector<FormatArgInfo> args = collectFormatArgs(actx, call);
    if (style == format_check::FormatKind::Printf) {
        if (fmtNode->kind() == ParserToken::Kind::StrWChar) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticPrintfWideFormat, call.range());
            return;
        }
        for (const FormatArgInfo& a : args) {
            if (!a.name.empty()) {
                actx.ctx().report(a.value ? a.value->range() : call.range(), semantic::DiagId::Format,
                                  "named arguments are not supported for a printf-style format string");
                return;
            }
        }
        checkPrintfFormatArgs(actx, fmt, fmtNode, args, 0);
        bindFormatArguments(call, fmtNode);
        applyRuntimeBuiltinSelection(actx, call, RuntimeSymbolId::kFormatPrintf, INVALID_TYPE_ID);
        return;
    }
    std::string rewritten;
    checkStdFormatArgs(actx, fmt, fmtNode, args, 0, /*allowNamed=*/true, &rewritten);
    // Переписанная формат-строка (`{$name}` → `{N}`) материализуется в самом литерале-аргументе:
    // отдельного поля выбора нет — кодоген печатает обычный аргумент вызова.
    if (!rewritten.empty() && rewritten != fmt && call.m_callee && call.m_callee->is<Literal>()) {
        call.m_callee->as<Literal>()->setTextInterned(rewritten);
    }
    bindFormatArguments(call, fmtNode);
    const TypeId fmtType = actx.ctx().readTypes().getType(fmtNode->kind() == ParserToken::Kind::StrWChar ? type::WString : type::String);
    std::vector<TypeId> paramTypes;
    paramTypes.reserve(1 + (call.m_args ? call.m_args->size() : 0));
    paramTypes.push_back(fmtType);
    for (const TypeId argType : callArgTypes(actx, call)) {
        paramTypes.push_back(argType);
    }
    const TypeId effectiveSig = actx.registry().interner().getOrCreateFunctionType(fmtType, paramTypes);
    applyCallSelection(call, builtinStdFormatDeclId(), effectiveSig, directFunctionAxes());
}

} // namespace trust::semantic
