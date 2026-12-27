#pragma once

// Единая точка диагностики ИСПОЛЬЗОВАНИЯ объявления с `@[deprecated@]`. Текст сообщения берётся из
// аргумента атрибута; при его отсутствии — общее сообщение. Состав сообщений определяется АТРИБУТОМ,
// а не кодом компилятора; используется всеми путями (значение, вызов, метод, тип).

#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ast_nodes.hpp"
#include "diag/base_diags.hpp"
#include "diag/diag.hpp"
#include "location/location.hpp"
#include "session/context.hpp"

#include <string>
#include <string_view>

namespace trust::semantic {

inline void reportDeprecatedMessage(Context& ctx, std::string_view message, MapperRange use_range) {
    // Дедупликация: узел использования может обрабатываться более одного раза за компиляцию.
    for (const DiagnosticEntry& entry : ctx.diag().diagnostics()) {
        if (entry.message == message && entry.range.begin.offset() == use_range.begin.offset()) {
            return;
        }
    }
    ctx.report(use_range, trust::diag::DiagId::Deprecated, "{}", std::string(message));
}

inline void reportDeprecatedUse(Context& ctx, const AstNodeBase& decl, MapperRange use_range) {
    const AstNodeAttr* attr_node = decl.as_attr();
    if (attr_node == nullptr || !attr_node->has_attr(ctx.attrs(), attr::Deprecated)) {
        return;
    }
    const std::string* reason = firstAttrArg(ctx.attrs(), *attr_node, attr::Deprecated);
    reportDeprecatedMessage(ctx, (reason != nullptr && !reason->empty()) ? std::string_view(*reason) : std::string_view("use of a deprecated feature"),
                            use_range);
}

} // namespace trust::semantic
