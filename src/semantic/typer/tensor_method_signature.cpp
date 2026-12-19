#include "semantic/typer/tensor_method_signature.hpp"

#include "ast/token_base.hpp"
#include "types/call/int_literal.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"

#include <cstdint>
#include <format>
#include <vector>

namespace trust {

TensorMethodSignatureResult resolveTensorMethodSignature(AnalysisContext& actx, const CallExpr& call, TypeId tensorType, TensorMethodId id,
                                                         std::span<const TypeId> argTypes, std::span<const AstNodeBase* const> argNodes) {
    TypeSystem& reg = actx.registry();
    const TypeId elem = reg.read().store().tensorElementType(tensorType);
    const bool boolElem = reg.read().store().desugaredTypeId(elem) == reg.read().store().desugaredTypeId(reg.read().getType(type::Bool));
    const bool sparse = reg.read().store().isSparseTensorType(tensorType);
    const std::size_t argc = argNodes.size();
    const std::string name(tensorMethodName(id));
    const auto finish = [&](TypeId result) {
        TensorMethodSignatureResult out;
        out.effectiveSignature = reg.interner().getOrCreateFunctionType(result, std::vector<TypeId>(argTypes.begin(), argTypes.end()));
        return out;
    };
    const auto fail = [&](const MapperRange& range, std::string msg) {
        TensorMethodSignatureResult out;
        out.errorRange = range;
        out.errorText = std::move(msg);
        return out;
    };
    const auto tensorOf = [&](const std::vector<uint64_t>& shape) { return reg.interner().getOrCreateTensorType(elem, shape, sparse); };
    const auto& src = reg.read().store().tensorDimensions(tensorType);
    switch (id) {
    case TensorMethodId::kSum: {
        if (argc != 0) {
            return fail(call.range(), "sum() takes no arguments");
        }
        if (boolElem) {
            return fail(call.range(), "sum() is not defined for Bool tensors");
        }
        return finish(tensorOf({}));
    }
    case TensorMethodId::kMatmul: {
        if (argc != 1 || argNodes.front() == nullptr) {
            return fail(call.range(), "matmul() requires exactly one tensor argument");
        }
        const TypeId other = actx.facts().exprType(*argNodes.front());
        if (!reg.read().store().isTensorType(other)) {
            return fail(call.range(), "matmul() argument must be a tensor");
        }
        if (reg.read().store().desugaredTypeId(reg.read().store().tensorElementType(other)) != reg.read().store().desugaredTypeId(elem)) {
            return fail(call.range(), "matmul() requires tensors with the same element type");
        }
        const auto& rs = reg.read().store().tensorDimensions(other);
        std::vector<uint64_t> shape;
        if (src.size() == 1 && rs.size() == 1) {
            if (src[0] != rs[0]) {
                return fail(call.range(), "matmul() vector lengths do not match");
            }
            // vector·vector → 0-dim tensor (scalar)
        } else if (src.size() == 2 && rs.size() == 2) {
            if (src[1] != rs[0]) {
                return fail(call.range(), "matmul() inner dimensions do not match");
            }
            shape = {src[0], rs[1]};
        } else if (!src.empty() && !rs.empty()) {
            return fail(call.range(), "matmul() supports 1-D and 2-D tensors only");
        }
        return finish(tensorOf(shape));
    }
    case TensorMethodId::kAbs:
    case TensorMethodId::kExp:
    case TensorMethodId::kLog:
    case TensorMethodId::kSqrt:
    case TensorMethodId::kNeg: {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        const bool needsFloat = id == TensorMethodId::kExp || id == TensorMethodId::kLog || id == TensorMethodId::kSqrt;
        if (boolElem || (needsFloat && reg.read().groupOf(elem) != Group::kNumbers)) {
            return fail(call.range(), std::format("{}() requires a numeric{} tensor", name, needsFloat ? " floating-point" : ""));
        }
        return finish(tensorType);
    }
    case TensorMethodId::kMax:
    case TensorMethodId::kMin:
    case TensorMethodId::kMean: {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        if (boolElem || (id == TensorMethodId::kMean && reg.read().groupOf(elem) != Group::kNumbers)) {
            return fail(call.range(), std::format("{}() requires a numeric{} tensor", name, id == TensorMethodId::kMean ? " floating-point" : ""));
        }
        return finish(tensorOf({}));
    }

    case TensorMethodId::kTranspose: {
        if (argc != 0) {
            return fail(call.range(), "transpose() takes no arguments");
        }
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        if (src.size() != 2) {
            return fail(call.range(), "transpose() requires a two-dimensional tensor");
        }
        return finish(tensorOf({src[1], src[0]}));
    }
    case TensorMethodId::kFlatten: {
        if (argc != 0) {
            return fail(call.range(), "flatten() takes no arguments");
        }
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        uint64_t count = 1;
        for (const uint64_t d : src) {
            count *= d;
        }
        return finish(tensorOf({count}));
    }
    case TensorMethodId::kSqueeze: {
        if (argc != 0) {
            return fail(call.range(), "squeeze() takes no arguments");
        }
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        std::vector<uint64_t> shape;
        for (const uint64_t d : src) {
            if (d != 1) {
                shape.push_back(d);
            }
        }
        return finish(tensorOf(shape));
    }
    // unsqueeze(axis): вставить ось размера 1 в позицию axis.
    case TensorMethodId::kUnsqueeze: {
        if (argc != 1 || argNodes.front() == nullptr || argNodes.front()->kind() != ParserToken::Kind::IntLiteral) {
            return fail(call.range(), "unsqueeze(axis) requires one integer literal axis");
        }
        unsigned long long axis = 0;
        if (!parseDecimalUInt(requiredText(*argNodes.front()), axis)) {
            return fail(argNodes.front()->range(), "unsqueeze() axis is out of range");
        }
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        if (axis > src.size()) {
            return fail(argNodes.front()->range(), "unsqueeze() axis is out of range");
        }
        std::vector<uint64_t> shape = src;
        shape.insert(shape.begin() + static_cast<long>(axis), 1);
        return finish(tensorOf(shape));
    }
    // toSparse()/toDense(): смена вида хранения (dense<->sparse COO); dtype/форма сохраняются.
    case TensorMethodId::kToSparse:
    case TensorMethodId::kToDense: {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        return finish(reg.interner().getOrCreateTensorType(elem, src, id == TensorMethodId::kToSparse));
    }
    // reshape(d1, d2, ...): форма обязана быть статически известной.
    case TensorMethodId::kReshape: {
        if (argc == 0) {
            return fail(call.range(), "reshape() requires at least one dimension");
        }
        std::vector<uint64_t> shape;
        for (const AstNodeBase* arg : argNodes) {
            if (arg == nullptr || arg->kind() != ParserToken::Kind::IntLiteral) {
                return fail(arg != nullptr ? arg->range() : call.range(), "reshape() dimensions must be integer literals");
            }
            unsigned long long v = 0;
            if (!parseDecimalUInt(requiredText(*arg), v)) {
                return fail(arg->range(), std::format("reshape() dimension '{}' is out of range", std::string(requiredText(*arg))));
            }
            shape.push_back(v);
        }
        if (!src.empty()) {
            uint64_t srcCount = 1;
            uint64_t dstCount = 1;
            for (const uint64_t d : src) {
                srcCount *= d;
            }
            for (const uint64_t d : shape) {
                dstCount *= d;
            }
            if (srcCount != dstCount) {
                return fail(call.range(), "reshape() changes the number of elements");
            }
        }
        return finish(reg.interner().getOrCreateTensorType(elem, shape, sparse));
    }
    case TensorMethodId::kCount:
        break;
    }
    FAULT("resolveTensorMethodSignature: tensor method '{}' has no handler", name);
    return {};
}

} // namespace trust
