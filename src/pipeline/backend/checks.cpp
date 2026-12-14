// Пост-проверки AST в конвейере.
#include "pipeline/backend/checks.hpp"

#include "ast/value_state.hpp"
#include "attrs/attr.hpp"
#include "semantic/diag.hpp"
#include "session/run_services.hpp"
#include "types/group.hpp"
#include "types/type_read.hpp"

#include <utility>
#include <vector>

namespace trust {

namespace {

/// Тип «бросается с сохранением dynamic type»: базовый класс исключений (`std::exception`) или
/// запись, транзитивно наследующая исключение (группа kExceptions). Проверяет, что thrown-тип
/// наследует ':Error'/':std::exception' (иначе dynamic type не сохраняется).
bool throwPreservesDynamicType(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return true; // тип не выведен — не наш предмет, не предупреждаем
    }
    const TypeStore& store = reg.store();
    TypeId canonical = store.desugaredTypeId(type);
    // Ссылочный операнд: смотрим на pointee (бросается значение, а не ссылка).
    if (const TypeId pointee = store.getPointeeType(canonical); pointee != INVALID_TYPE_ID) {
        canonical = store.desugaredTypeId(pointee);
    }
    if (reg.groupOf(canonical) == Group::kExceptions) {
        return true;
    }
    if (!store.isRecordType(canonical)) {
        return false; // скаляр/прочее — не исключение: отрицательный исход требует исключения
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

void reportUnhandledAttributes(const RunServices& services, const std::vector<AstNodePtr>& roots) {
    if (roots.empty()) {
        return;
    }
    // Диагностика semantic-уровня: если не зарегистрирована (parse-only путь без семантики) -
    // пропускаем. Severity::Ignore = "ignore" (пользователь выключил -Wunhandled-attr=ignore).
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

void reportThrowNotException(const RunServices& services, const std::vector<AstNodePtr>& roots) {
    if (roots.empty()) {
        return;
    }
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
                        services.report(
                            jump.m_value->range(), semantic::DiagId::ThrowNotException,
                            "thrown value of type '{}' is not an exception (a subtype of ':Error'/':std::exception'); the operator '%| x |%' does not wrap "
                            "values automatically — make the thrown type inherit ':Error'",
                            reg.printer().typeNameOf(type));
                    }
                }
            } else if (emptyThrowOn) {
                // Неименованная передача без значения: возбуждение без операнда невыразимо.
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
