// HIR -> LLVM IR lowering (scalar subset: entry function, string-literal print, return).
// Fail-closed: embedded C++, source-level attributes, native C++ bindings and unsupported HIR
// nodes are reported through llvmgen::DiagId::Unsupported ([diag.fail-closed]); no silent skips.
// The actual LLVM IR construction lives behind the plain-API bridge (libtrust-llvm.so).
#include "llvmgen/llvmgen.hpp"
#include "llvmgen/representation_ops.hpp"
#include "analysis/representation_operation_facts.hpp"
#include "llvmgen/diag.hpp"
#include "llvmgen/impl/llvm_bridge.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/owned_walk.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "session/run_services.hpp"
#include "target/runtime_symbols.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// This TU is built only into the LLVM backend plugin (TRUST_BUILD_LLVM_BACKEND=ON): it always has
// LLVM/Clang available (linked into the plugin).

namespace trust::llvmgen {

namespace {

constexpr std::string_view kRuntimePrintDeclaration = "namespace trust { void _llvm_print_cstr(const char* text); }";
constexpr std::string_view kRuntimePrintFunction = "_llvm_print_cstr";

struct LlvmgenDiagnosticsRegistrar {
    LlvmgenDiagnosticsRegistrar() {
        registerDiagnostics([](Options& opts) { LLVMGEN_DIAG_LIST(LLVMGEN_DG_ADD_OPT) });
    }
};
const LlvmgenDiagnosticsRegistrar kLlvmgenDiagnostics;

const AstNodeBase* argumentValue(const AstNodePtr& node) {
    const AstNodeBase* value = ast::callArgumentValueOf(node.get());
    if (value != nullptr && value->is<ElementMember>()) {
        return value->as<ElementMember>()->m_value.get();
    }
    return value;
}

// Decode TrustLang string-literal escape sequences (raw literal text keeps `\n` as two chars).
// Unknown escape sequences are rejected (fail-closed) instead of being silently reinterpreted.
std::optional<std::string> decodeStringLiteral(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (ch != '\\') {
            out.push_back(ch);
            continue;
        }
        if (i + 1 >= raw.size()) {
            return std::nullopt;
        }
        const char next = raw[++i];
        switch (next) {
        case 'n':
            out.push_back('\n');
            break;
        case 't':
            out.push_back('\t');
            break;
        case 'r':
            out.push_back('\r');
            break;
        case '0':
            out.push_back('\0');
            break;
        case '\\':
        case '"':
        case '\'':
            out.push_back(next);
            break;
        default:
            return std::nullopt;
        }
    }
    return out;
}

bool parseIntegerText(std::string_view text, std::int64_t& out) {
    std::string clean;
    clean.reserve(text.size());
    for (const char ch : text) {
        if (ch != '_') {
            clean.push_back(ch);
        }
    }
    if (clean.empty()) {
        return false;
    }
    std::size_t pos = 0;
    bool negative = false;
    if (clean[pos] == '+' || clean[pos] == '-') {
        negative = clean[pos] == '-';
        ++pos;
    }
    int base = 10;
    if (pos + 1 < clean.size() && clean[pos] == '0' && (clean[pos + 1] == 'x' || clean[pos + 1] == 'X')) {
        base = 16;
        pos += 2;
    }
    if (pos >= clean.size()) {
        return false;
    }
    std::uint64_t magnitude = 0;
    const auto [ptr, ec] = std::from_chars(clean.data() + pos, clean.data() + clean.size(), magnitude, base);
    if (ec != std::errc{} || ptr != clean.data() + clean.size()) {
        return false;
    }
    out = negative ? -static_cast<std::int64_t>(magnitude) : static_cast<std::int64_t>(magnitude);
    return true;
}

class Lowerer {
  public:
    Lowerer(const RunServices& services, IrBridge& bridge)
    : m_services(services)
    , m_bridge(bridge) {}

    void setRuntimePrintSymbol(std::string symbol) { m_runtimePrintSymbol = std::move(symbol); }

    [[nodiscard]] bool lower(const HirModule& hir, std::string_view entryFunctionName) {
        if (!rejectCppInterop(hir)) {
            return false;
        }
        const FuncDecl* entry = findEntry(hir, entryFunctionName);
        if (entry == nullptr) {
            reportNode(hir.nodes().empty() ? nullptr : hir.nodes().front().get(), std::format("entry function '{}' not found", entryFunctionName));
            return false;
        }
        if (!lowerFunction(*entry)) {
            return false;
        }
        std::string error;
        if (!m_bridge.emitMainWrapper(error)) {
            m_error = error;
            return false;
        }
        return true;
    }

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

  private:
    [[nodiscard]] bool rejectCppInterop(const HirModule& hir) {
        bool failed = false;
        walkOwnedRoots(hir.nodes(), [&](const AstNodeBase& node) {
            if (failed) {
                return;
            }
            if (node.kind() == ParserToken::Kind::EmbedExpr) {
                report(node, "embedded C++");
                failed = true;
                return;
            }
            const bool native = (node.is<FuncDecl>() && node.as<FuncDecl>()->bindsNativeCpp()) ||
                                (node.is<VarDecl>() && node.as<VarDecl>()->bindsNativeCpp()) ||
                                (node.is<ClassDecl>() && node.as<ClassDecl>()->bindsNativeCpp());
            if (native) {
                report(node, "native C++ binding");
                failed = true;
                return;
            }
            if (const AstNodeAttr* attrNode = node.as_attr(); attrNode != nullptr) {
                for (const AttrId id : attrNode->attrs()) {
                    if (attrIsManual(id)) {
                        report(node, "source-level attribute");
                        failed = true;
                        return;
                    }
                }
            }
        });
        return !failed;
    }

    [[nodiscard]] const FuncDecl* findEntry(const HirModule& hir, std::string_view entryFunctionName) const {
        for (const AstNodePtr& root : hir.nodes()) {
            if (!root) {
                continue;
            }
            const std::vector<AstNodePtr>* body = nullptr;
            if (root->is<ModuleNode>()) {
                body = &root->as<ModuleNode>()->m_body;
            } else if (root->is<Sequence>()) {
                body = &root->as<Sequence>()->m_body;
            }
            if (body == nullptr) {
                if (root->is<FuncDecl>() && root->as<FuncDecl>()->text() == entryFunctionName) {
                    return root->as<FuncDecl>();
                }
                continue;
            }
            for (const AstNodePtr& child : *body) {
                if (child && child->is<FuncDecl>() && child->as<FuncDecl>()->text() == entryFunctionName) {
                    return child->as<FuncDecl>();
                }
            }
        }
        return nullptr;
    }

    void report(const AstNodeBase& node, std::string_view what) { reportNode(&node, what); }

    void reportNode(const AstNodeBase* node, std::string_view what) {
        const MapperRange range = node != nullptr ? node->range() : MapperRange{};
        if (node != nullptr) {
            m_services.report(range, DiagId::Unsupported, "LLVM backend does not support {} ('{}')", what, ParserToken::name(node->kind()));
        } else {
            m_services.report(range, DiagId::Unsupported, "LLVM backend does not support {}", what);
        }
    }

    // Scalar kind from the semantic TypeId (canonical identity via TypeStore); no string names.
    [[nodiscard]] std::optional<ScalarKind> scalarKindOf(TypeId typeId, const AstNodeBase* typeNode, bool allowVoid) {
        if (typeId == INVALID_TYPE_ID) {
            reportNode(typeNode, "type without a materialized TypeId");
            return std::nullopt;
        }
        const TypeReadModel& types = m_services.readTypes();
        const TypeId canonical = types.store().desugaredTypeId(typeId);
        if (types.groupOf(typeId) == Group::kVoid) {
            if (!allowVoid) {
                reportType(typeNode, typeId);
                return std::nullopt;
            }
            return ScalarKind::Void;
        }
        if (canonical == types.store().desugaredTypeId(types.getType(type::Int32))) {
            return ScalarKind::Int32;
        }
        if (canonical == types.store().desugaredTypeId(types.getType(type::Int64))) {
            return ScalarKind::Int64;
        }
        if (canonical == types.store().desugaredTypeId(types.getType(type::Bool))) {
            return ScalarKind::Bool;
        }
        if (canonical == types.store().desugaredTypeId(types.getType(type::Char))) {
            return ScalarKind::Char;
        }
        reportType(typeNode, typeId);
        return std::nullopt;
    }

    void reportType(const AstNodeBase* typeNode, TypeId typeId) {
        reportNode(typeNode, std::format("type '{}'", m_services.readTypes().printer().typeNameOf(typeId)));
    }

    [[nodiscard]] bool lowerFunction(const FuncDecl& fn) {
        if (fn.m_params.has_value() && !fn.m_params->empty()) {
            report(fn, "function parameters");
            return false;
        }
        if (!fn.hasBody()) {
            report(fn, "function declaration without body");
            return false;
        }
        m_returnKind = ScalarKind::Void; // absent return annotation means Void (language rule)
        if (fn.m_type != nullptr) {
            if (!fn.m_type->is<IdentType>()) {
                report(*fn.m_type, "type annotation");
                return false;
            }
            const IdentType& annotation = *fn.m_type->as<IdentType>();
            const TypeId returnTypeId = annotation.resolvedState.isValid() ? annotation.resolvedState.getTypeId() : annotation.resolvedTypeId;
            const std::optional<ScalarKind> returnKind = scalarKindOf(returnTypeId, fn.m_type.get(), /*allowVoid=*/true);
            if (!returnKind.has_value()) {
                return false;
            }
            m_returnKind = *returnKind;
        }
        std::string error;
        if (!m_bridge.beginFunction(std::string(fn.text()), m_returnKind, error)) {
            m_error = error;
            return false;
        }
        m_bridge.beginBody();
        bool terminated = false;
        for (const AstNodePtr& stmt : *fn.body()) {
            if (!stmt) {
                continue;
            }
            if (!lowerStatement(*stmt, terminated)) {
                return false;
            }
            if (terminated) {
                break;
            }
        }
        if (!terminated) {
            if (m_returnKind == ScalarKind::Void) {
                if (!m_bridge.emitReturnVoid(error)) {
                    m_error = error;
                    return false;
                }
            } else if (!m_bridge.emitReturnInt(0, error)) {
                m_error = error;
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool lowerStatement(const AstNodeBase& stmt, bool& terminated) {
        switch (stmt.kind()) {
        case ParserToken::Kind::SemicolonStmt: {
            const SemicolonStmt& semicolon = *stmt.as<SemicolonStmt>();
            if (!semicolon.m_expr) {
                return true;
            }
            return lowerExpressionStatement(*semicolon.m_expr);
        }
        case ParserToken::Kind::CallExpr:
            return lowerExpressionStatement(stmt);
        case ParserToken::Kind::ReturnStmt: {
            const JumpStmt& jump = *stmt.as<JumpStmt>();
            std::string error;
            if (!jump.m_value) {
                if (m_returnKind != ScalarKind::Void) {
                    report(stmt, "return without a value in a non-void function");
                    return false;
                }
                if (!m_bridge.emitReturnVoid(error)) {
                    m_error = error;
                    return false;
                }
                terminated = true;
                return true;
            }
            const std::optional<std::int64_t> value = lowerValue(*jump.m_value);
            if (!value.has_value()) {
                return false;
            }
            if (m_returnKind == ScalarKind::Void) {
                report(stmt, "return with a value in a void function");
                return false;
            }
            if (!m_bridge.emitReturnInt(*value, error)) {
                m_error = error;
                return false;
            }
            terminated = true;
            return true;
        }
        case ParserToken::Kind::CheckAreaStmt:
            return true; // semantic marker (normally already removed by the analyzer)
        default:
            report(stmt, "statement");
            return false;
        }
    }

    [[nodiscard]] bool lowerExpressionStatement(const AstNodeBase& expr) {
        if (expr.kind() == ParserToken::Kind::CallExpr) {
            return lowerCall(*expr.as<CallExpr>());
        }
        // [representation.operation-catalog]: операция представления имеет запись в нейтральном каталоге; LLVM-столбец говорит,
        // поддерживает ли её текущий scalar-subset. Неподдерживаемая — явная диагностика Unsupported.
        if (const auto op = representationOperationOf(expr)) {
            EXPECT(!llvmRepresentationSupported(*op) && "LLVM capability table marks an operation supported but lowering has no case");
            report(expr, std::format("representation operation '{}'", representationOperationName(*op)));
            return false;
        }
        report(expr, "expression statement");
        return false;
    }

    [[nodiscard]] bool lowerCall(const CallExpr& call) {
        if (!call.m_callee || !call.m_callee->is<IdentName>() || call.m_callee->is<IdentType>()) {
            report(call, "indirect call");
            return false;
        }
        const std::string_view callee = call.m_callee->as<IdentName>()->text();
        // Категория callee (runtime-символ) — свойство записи `Callable` по `selection.callee` ([call.single-entity-and-axes]),
        // а не разбор текста вызова.
        const BuiltinOp* builtin =
            ast::callSiteOf(call).callee().isValid() ? m_services.readTypes().callables().builtinOpOf(ast::callSiteOf(call).callee()) : nullptr;
        const std::optional<RuntimeSymbolId> runtimeSymbol = builtin != nullptr ? builtin->runtime() : std::nullopt;
        if (!runtimeSymbol.has_value() || *runtimeSymbol != RuntimeSymbolId::kTrustPrint) {
            report(call, std::format("call to '{}'", callee));
            return false;
        }
        if (ast::callSiteOf(call).hasBoundArguments()) {
            report(call, "bound/default call arguments");
            return false;
        }
        if (!call.m_args.has_value() || call.m_args->size() != 1) {
            report(call, "print with formatted arguments");
            return false;
        }
        const AstNodeBase* arg = argumentValue((*call.m_args)[0]);
        if (arg == nullptr || arg->kind() != ParserToken::Kind::StrChar || !arg->is<Literal>()) {
            report(call, "print argument (only a string literal is supported)");
            return false;
        }
        const std::optional<std::string> decoded = decodeStringLiteral(arg->as<Literal>()->text());
        if (!decoded.has_value()) {
            report(call, "string literal escape sequence");
            return false;
        }
        std::string error;
        if (!m_bridge.emitPrintLiteral(*decoded, m_runtimePrintSymbol, error)) {
            m_error = error;
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<std::int64_t> lowerValue(const AstNodeBase& expr) {
        if (expr.kind() != ParserToken::Kind::IntLiteral || !expr.is<Literal>()) {
            report(expr, "return expression (only integer literals are supported)");
            return std::nullopt;
        }
        std::int64_t value = 0;
        if (!parseIntegerText(expr.as<Literal>()->text(), value)) {
            report(expr, "integer literal");
            return std::nullopt;
        }
        if (m_returnKind == ScalarKind::Void) {
            report(expr, "integer literal in a void context");
            return std::nullopt;
        }
        return value;
    }

    const RunServices& m_services;
    IrBridge& m_bridge;
    ScalarKind m_returnKind = ScalarKind::Void;
    std::string m_runtimePrintSymbol;
    std::string m_error;
};

} // namespace

EmitResult emitIr(const HirModule& hir, const RunServices& services, std::string_view entryFunctionName, std::string_view triple) {
    EmitResult result;
    if (triple.empty()) {
        services.report(MapperRange{}, DiagId::Codegen, "target triple is empty");
        return result;
    }
    const std::string targetTriple(triple);
    IrBridge bridge(targetTriple);
    Lowerer lowerer(services, bridge);
    // Bind the runtime C++-ABI symbol via Clang mangling (target contract supplies the triple).
    const std::optional<std::string> printSymbol = mangleFunction(kRuntimePrintDeclaration, kRuntimePrintFunction, targetTriple);
    if (!printSymbol.has_value()) {
        services.report(MapperRange{}, DiagId::Codegen, "cannot mangle runtime symbol '{}'", kRuntimePrintFunction);
        return result;
    }
    lowerer.setRuntimePrintSymbol(*printSymbol);
    if (!lowerer.lower(hir, entryFunctionName)) {
        result.error = lowerer.error();
        if (!result.error.empty()) {
            services.report(MapperRange{}, DiagId::Codegen, "{}", result.error);
        }
        return result;
    }
    std::string ir;
    std::string error;
    if (!bridge.finish(ir, error)) {
        result.error = error;
        services.report(MapperRange{}, DiagId::Codegen, "{}", result.error);
        return result;
    }
    result.ir = std::move(ir);
    result.ok = true;
    return result;
}

} // namespace trust::llvmgen
