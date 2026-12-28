// Семантические пост-проверки типизированной AST ([diag.layer-matches-check]).
#include "semantic/verify/ast_checks.hpp"
#include "semantic/diag.hpp"

#include "ast/value_state.hpp"
#include "attrs/attr.hpp"
#include "attrs/attr_builtin.hpp"
#include "session/context.hpp"
#include "types/group.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"
#include "types/type/ref_operation.hpp"

#include <utility>
#include <vector>

namespace trust {

namespace {

bool throwPreservesDynamicType(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return true;
    }
    const TypeStore& store = reg.store();
    TypeId canonical = store.desugaredTypeId(type);
    if (const TypeId pointee = store.getPointeeType(canonical); pointee != INVALID_TYPE_ID) {
        canonical = store.desugaredTypeId(pointee);
    }
    if (reg.groupOf(canonical) == Group::kExceptions) {
        return true;
    }
    if (store.isNativeClassType(canonical) || store.isNativeTemplateType(canonical)) {
        return true;
    }
    if (!store.isRecordType(canonical)) {
        return false;
    }
    std::vector<TypeId> pending;
    for (const BaseClass& base : store.basesOf(canonical)) {
        pending.push_back(base.type);
    }
    while (!pending.empty()) {
        const TypeId base = store.desugaredTypeId(pending.back());
        pending.pop_back();
        if (base == INVALID_TYPE_ID) {
            continue;
        }
        if (reg.groupOf(base) == Group::kExceptions) {
            return true;
        }
        for (const BaseClass& next : store.basesOf(base)) {
            pending.push_back(next.type);
        }
    }
    return false;
}

} // namespace

void reportUnhandledAttributes(Context& ctx, const std::vector<AstNodePtr>& roots) {
    if (roots.empty()) {
        return;
    }
    const RunServices services = ctx.runServices();
    if (!services.opts().isRegistered(semantic::DiagId::UnhandledAttr)) {
        return;
    }
    const Severity sev = services.opts().get(semantic::DiagId::UnhandledAttr);
    if (sev == Severity::Ignore) {
        return;
    }
    std::vector<AstNodePtr> stack(roots.begin(), roots.end());
    while (!stack.empty()) {
        AstNodePtr node = std::move(stack.back());
        stack.pop_back();
        if (!node) {
            continue;
        }
        if (const AstNodeAttr* attrNode = node->as_attr()) {
            for (const AttrId id : attrNode->attrs()) {
                if (detail::is_handled(id)) {
                    continue;
                }
                services.diag().report(sev, node->range(), semantic::DiagId::UnhandledAttr,
                                       "attribute '{}' is not handled by the analyzer or the C++ code generator", services.attrs().get_name(id));
            }
        }
        for (const AstNodePtr& child : node->children()) {
            if (child) {
                stack.push_back(child);
            }
        }
    }
}

void reportIndexTypeWarnings(Context& ctx, const std::vector<AstNodePtr>& roots) {
    if (roots.empty()) {
        return;
    }
    const RunServices services = ctx.runServices();
    const bool ptrOn =
        services.opts().isRegistered(semantic::DiagId::UncheckedPtrIndex) && services.opts().get(semantic::DiagId::UncheckedPtrIndex) != Severity::Ignore;
    const bool floatOn = services.opts().isRegistered(semantic::DiagId::FloatIndex) && services.opts().get(semantic::DiagId::FloatIndex) != Severity::Ignore;
    if (!ptrOn && !floatOn) {
        return;
    }
    const TypeReadModel& reg = services.readTypes();
    std::vector<AstNodePtr> stack(roots.begin(), roots.end());
    while (!stack.empty()) {
        AstNodePtr node = std::move(stack.back());
        stack.pop_back();
        if (!node) {
            continue;
        }
        if (node->kind() == ParserToken::Kind::ArrayAccess) {
            const auto& bin = *node->as<Binary>();
            if (floatOn && bin.m_right) {
                TypeId idx = ast::materializedValueType(*bin.m_right).getTypeId();
                if (idx != INVALID_TYPE_ID) {
                    idx = reg.store().desugaredTypeId(idx);
                    if (typeGroupOf(idx) == Group::kNumbers) {
                        services.report(bin.m_right->range(), semantic::DiagId::FloatIndex,
                                        "container index is a floating-point value ('{}'); indices must be integers", reg.printer().typeNameOf(idx));
                    }
                }
            }
            if (ptrOn && bin.m_left && !bin.has_attr(services.attrs(), attr::Inbounds)) {
                TypeId lt = ast::materializedValueType(*bin.m_left).getTypeId();
                if (lt != INVALID_TYPE_ID) {
                    lt = reg.store().desugaredTypeId(lt);
                    const std::optional<RefType> refKind = typeRefOf(lt);
                    if (refOpAllowed(refKind, RefOperation::kSubscript)) {
                        services.report(
                            node->range(), semantic::DiagId::UncheckedPtrIndex,
                            "indexing a raw pointer ('{}') is not bounds-checked; use a span (std::string_view/std::span::subspan) or mark the access "
                            "'@[inbounds@]'",
                            reg.printer().typeNameOf(lt));
                    }
                }
            }
        }
        for (const AstNodePtr& child : node->children()) {
            if (child) {
                stack.push_back(child);
            }
        }
    }
}

void reportThrowNotException(Context& ctx, const std::vector<AstNodePtr>& roots) {
    if (roots.empty()) {
        return;
    }
    const RunServices services = ctx.runServices();
    const bool notExceptionOn =
        services.opts().isRegistered(semantic::DiagId::ThrowNotException) && services.opts().get(semantic::DiagId::ThrowNotException) != Severity::Ignore;
    const bool emptyThrowOn =
        services.opts().isRegistered(semantic::DiagId::EmptyThrow) && services.opts().get(semantic::DiagId::EmptyThrow) != Severity::Ignore;
    if (!notExceptionOn && !emptyThrowOn) {
        return;
    }
    const TypeReadModel& reg = services.readTypes();
    std::vector<AstNodePtr> stack(roots.begin(), roots.end());
    while (!stack.empty()) {
        AstNodePtr node = std::move(stack.back());
        stack.pop_back();
        if (!node) {
            continue;
        }
        if (node->is<JumpStmt>() && node->kind() == ParserToken::Kind::ThrowStmt) {
            const auto& jump = *node->as<JumpStmt>();
            if (jump.m_rethrow) {
                // `%|%` — проброс текущего исключения (C++ `throw;`): операнда нет по определению.
            } else if (jump.m_value && !isNoneMarker(jump.m_value.get())) {
                if (notExceptionOn) {
                    const TypeId type = ast::materializedValueType(*jump.m_value).getTypeId();
                    if (type != INVALID_TYPE_ID && !throwPreservesDynamicType(reg, type)) {
                        services.report(jump.m_value->range(), semantic::DiagId::ThrowNotException,
                                        "thrown value of type '{}' is not an exception (a subtype of ':std::exception'); the operator '%| x |%' does not wrap "
                                        "values automatically — make the thrown type inherit ':std::exception'",
                                        reg.printer().typeNameOf(type));
                    }
                }
            } else if (emptyThrowOn) {
                services.report(jump.range(), semantic::DiagId::EmptyThrow,
                                "empty unnamed transfer carries no value; use '%|%' to rethrow the caught exception or provide an exception value");
            }
        }
        for (const AstNodePtr& child : node->children()) {
            if (child) {
                stack.push_back(child);
            }
        }
    }
}

} // namespace trust
