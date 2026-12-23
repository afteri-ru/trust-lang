#pragma once

// semantic/typer/tensor_method_signature.hpp — ЕДИНЫЙ вычислитель эффективной сигнатуры
// shape-зависимого tensor-метода ([call.single-entity-and-axes]: запись `Callable` с `signatureDependent` в `MethodTable`
// абстрактных `:Tensor`/`:SparseTensor`). Вычисляет только сигнатуру и диагностическую причину
// отказа; выбор кандидата и запись `CallSelection` — общий method-путь (`resolveCall`).

#include "analysis/builtin_catalog.hpp"
#include "ast/ast_nodes.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/typer_base.hpp"
#include "types/type_id.hpp"

#include <span>
#include <string>

namespace trust {

struct TensorMethodSignatureResult {
    TypeId effectiveSignature{INVALID_TYPE_ID};
    MapperRange errorRange{};
    std::string errorText; ///< пусто — сигнатура вычислена

    [[nodiscard]] bool ok() const noexcept { return errorText.empty(); }
};

/// Эффективная сигнатура вызова shape-зависимого tensor-метода `tensorType`:
/// `result(effectiveShape) (argTypes)`; при нарушении условий — текст диагностики и её диапазон.
[[nodiscard]] TensorMethodSignatureResult resolveTensorMethodSignature(AnalysisContext& actx, const CallExpr& call, TypeId tensorType, TensorMethodId id,
                                                                       std::span<const TypeId> argTypes, std::span<const AstNodeBase* const> argNodes);

} // namespace trust
