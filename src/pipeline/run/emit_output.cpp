#include "pipeline/run/emit_output.hpp"

#include "driver/options.hpp"
#include "session/context.hpp"
#include "syntax/parser.h"
#include "utils/error.hpp"
#include "utils/utils.hpp"

#include <string_view>

namespace trust {

int printEmitOutput(const PipelineOpts& opts, Context& ctx, const PipelineResult& result) {
    auto flags = opts.emit_flags;

    if (hasEmitFlag(flags, EmitFlags::Tokens)) {
        EXPECT(result.astNodes.has_value() && "runAst must produce astNodes");
        for (const auto& nodePtr : *result.astNodes) {
            if (nodePtr) {
                const HasText* textNode = nodePtr->as_text();
                trust::outs() << (textNode != nullptr ? textNode->text() : std::string_view{}) << "\t" << ParserToken::name(nodePtr->kind()) << "\n";
            }
        }
        return 0;
    }

    if (hasEmitFlag(flags, EmitFlags::AST)) {
        EXPECT(result.astNodes.has_value() && "runAst must produce astNodes");
        for (const auto& nodePtr : *result.astNodes) {
            if (nodePtr) {
                trust::outs() << nodePtr->dump() << "\n";
            }
        }
        return 0;
    }

    if (hasEmitFlag(flags, EmitFlags::Macros)) {
        for (const auto& md : ctx.macroDefs()) {
            trust::outs() << md.name << "\n";
        }
        return 0;
    }

    FAULT("unreachable: printEmitOutput called for emit-flags without matching handler");
    return 1;
}

} // namespace trust
