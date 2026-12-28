#pragma once

// semantic/typer/tensor_source_check.hpp - ЕДИНСТВЕННЫЙ владелец ([fact.single-derivation]) правил:
//   1) «статическая форма tensor-литерала из вложенности» (inferTensorShapeFromNesting);
//   2) «источник-литерал (строка/словарь/диапазон) совместим со статической формой тензора-цели».
// Общий для ОБЕИХ поверхностей объявленной конверсии источник→тензор:
//   - присваивание/инициализация `t :T := str|dict`  (TyperBase::checkAssignmentNarrowing);
//   - конструкция `:Tensor[dims](str|dict)`           (ContainerTyper::analyzeDictLiteral).
// Одно правило — один путь вычисления; второго места проверки размерности нет.

#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "utils/strings.hpp"
#include "stdlib/core/builtin/rational.hpp" // trust::Rational/BigInteger: точный статический счёт рационального диапазона

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace trust::tensor_source {

/// Вложенный литерал тензора/массива: `[...]` (ArrayInit) либо `(...)` (DictLiteral).
[[nodiscard]] inline bool isNestedArrayLiteral(const AstNodeBase* node) {
    return node != nullptr && (node->kind() == ParserToken::Kind::ArrayInit || node->kind() == ParserToken::Kind::DictLiteral);
}

/// Форма тензора из ВЛОЖЕННОСТИ литерала (row-major): каждый уровень `[...]`/`(...)` добавляет
/// размерность. Смешение вложенного литерала и скаляра на одном уровне либо несовпадение форм
/// вложенных уровней — не прямоугольно (форма не определена → nullopt).
[[nodiscard]] inline std::optional<std::vector<uint64_t>> inferTensorShapeFromNesting(const DictLiteralNode& node) {
    uint64_t width = 0;
    std::optional<std::vector<uint64_t>> childShape;
    bool anyArray = false;
    bool anyScalar = false;
    for (const auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        const auto& a = static_cast<const ElementMember&>(*el);
        if (!a.m_value) {
            continue;
        }
        ++width;
        if (isNestedArrayLiteral(a.m_value.get())) {
            anyArray = true;
            auto sub = inferTensorShapeFromNesting(static_cast<const DictLiteralNode&>(*a.m_value));
            if (!sub) {
                return std::nullopt;
            }
            if (!childShape) {
                childShape = std::move(sub);
            } else if (*childShape != *sub) {
                return std::nullopt;
            }
        } else {
            anyScalar = true;
        }
    }
    if (anyArray && anyScalar) {
        return std::nullopt;
    }
    std::vector<uint64_t> out;
    out.push_back(width);
    if (childShape) {
        out.insert(out.end(), childShape->begin(), childShape->end());
    }
    return out;
}

/// Число элементов строкового литерала, если оно статически достоверно. Источник — семейство
/// СТРОКИ (не элемента тензора): у байтовой строки (`std::string`/`std::u8string`) элемент — байт, поэтому
/// число элементов = числу байт текста (широкий тензор просто хранит эти байты расширенными).
/// У ШИРОКОЙ строки (`u`/`U`/`L`, текст источника — UTF-8) длина в байтах ≠ числу кодовых единиц:
/// для получения последнего строку нужно декодировать, поэтому статическую проверку не производим
/// (runtime reshape проверяет фактическую длину). Кодовые точки — свойство ШИРОКОЙ строки, а не
/// байтовой (байтовая строка даёт байтовые коды).
[[nodiscard]] inline std::optional<int64_t> stringLiteralElementCount(const AstNodeBase* value) {
    if (value == nullptr) {
        return std::nullopt;
    }
    const ParserToken::Kind kind = value->kind();
    if (kind == ParserToken::Kind::StrChar || kind == ParserToken::Kind::StrChar8) {
        return static_cast<int64_t>(requiredText(*value).size());
    }
    return std::nullopt;
}

/// Статическое число элементов диапазона `start..stop[..step]` (полуоткрытый `[start, stop)`).
/// Диспетчеризация по ГРУППЕ литералов (как в рантайме `trust::Range::count`):
///  - все операнды — ЦЕЛОЧИСЛЕННЫЕ литералы → `uint64_t` (широчайший целый), точный ceil без переполнения;
///  - есть ВЕЩЕСТВЕННЫЙ литерал (`FloatLiteral`) → `double` с тем же допуском (1e-9), что `floatCount_`;
///  - есть `RationalLiteral` → `trust::Rational` (та же арифметика, что `Range<Rational>::count`).
/// Переменные / унарный шаг / смешение float+Rational → nullopt (runtime reshape проверяет длину).
[[nodiscard]] inline std::optional<int64_t> rangeLiteralElementCount(const AstNodeBase* value) {
    if (value == nullptr || value->kind() != ParserToken::Kind::RangeExpr) {
        return std::nullopt;
    }
    const auto& r = static_cast<const RangeExpr&>(*value);
    // Операнды: start, stop, [step].
    std::array<const AstNodeBase*, 3> ops{};
    int count = 0;
    if (r.start()) {
        ops[count++] = r.start().get();
    }
    if (r.stop()) {
        ops[count++] = r.stop().get();
    }
    if (r.hasStep() && r.step()) {
        ops[count++] = r.step().get();
    }
    if (count < 2) {
        return std::nullopt;
    }
    bool anyFloat = false;
    bool anyRational = false;
    for (int i = 0; i < count; ++i) {
        const ParserToken::Kind k = ops[i]->kind();
        if (k == ParserToken::Kind::FloatLiteral) {
            anyFloat = true;
        } else if (k == ParserToken::Kind::RationalLiteral) {
            anyRational = true;
        } else if (k != ParserToken::Kind::IntLiteral) {
            return std::nullopt; // переменная/иное — статически не считаем (runtime reshape)
        }
    }
    if (anyFloat && anyRational) {
        return std::nullopt; // смешение float/Rational несовместимо (анализатор отвергает); runtime
    }
    if (anyFloat) {
        // Вещественный диапазон: double + допуск, идентичный floatCount_ в range.hpp.
        const auto dOf = [](const AstNodeBase* n, double& out) -> bool {
            const std::string text = stripDigitSeparators(requiredText(*n));
            if (text.empty()) {
                return false;
            }
            char* end = nullptr;
            const double v = std::strtod(text.c_str(), &end);
            if (end == text.c_str() || (end != nullptr && *end != '\0')) {
                return false; // хвост (например, `1\3`/комплекс) — не чистый float
            }
            out = v;
            return true;
        };
        double start = 0.0;
        double stop = 0.0;
        double step = 1.0;
        if (!dOf(ops[0], start) || !dOf(ops[1], stop) || (r.hasStep() && !dOf(ops[2], step)) || step == 0.0) {
            return std::nullopt;
        }
        const double q = (stop - start) / step;
        if (q <= 0.0) {
            return int64_t{0};
        }
        const double n = std::ceil(q - 1e-9);
        if (n < 0.0 || n > static_cast<double>(std::numeric_limits<int64_t>::max())) {
            return std::nullopt;
        }
        return static_cast<int64_t>(n);
    }
    if (anyRational) {
        // Точный счёт полуоткрытого рационального диапазона ТОЙ ЖЕ арифметикой `trust::Rational`, что и
        // рантайм (`Range<Rational>::count`): count = ceil((stop-start)/step) для шага > 0.
        const auto ratOf = [](const AstNodeBase* n, trust::Rational& out) -> bool {
            const std::string text = stripDigitSeparators(requiredText(*n));
            try {
                if (n->kind() == ParserToken::Kind::RationalLiteral) {
                    out = trust::Rational(text); // "num\\den"
                    return true;
                }
                if (n->kind() == ParserToken::Kind::IntLiteral) {
                    out = trust::Rational(trust::BigInteger(text)); // целое как value/1 (без лимита uint64)
                    return true;
                }
            } catch (...) {
                return false;
            }
            return false;
        };
        trust::Rational start(0);
        trust::Rational stop(0);
        trust::Rational step(1);
        if (!ratOf(ops[0], start) || !ratOf(ops[1], stop) || (r.hasStep() && !ratOf(ops[2], step))) {
            return std::nullopt;
        }
        const trust::Rational zero(0);
        if (!(step > zero) && !(step < zero)) {
            return std::nullopt; // нулевой шаг
        }
        const bool forward = step > zero;
        if (forward ? !(start < stop) : !(start > stop)) {
            return int64_t{0};
        }
        const trust::Rational ratio = (stop - start) / step;
        const int64_t whole = ratio.GetAsInteger();
        const int64_t total = ratio.isInteger() ? whole : whole + 1;
        return total > 0 ? total : int64_t{0};
    }
    // Целочисленный диапазон: uint64 (широчайший целый).
    const auto u64Of = [](const AstNodeBase* n, uint64_t& out) -> bool {
        unsigned long long v = 0;
        if (!parseDecimalUInt(requiredText(*n), v)) {
            return false;
        }
        out = static_cast<uint64_t>(v);
        return true;
    };
    uint64_t start = 0;
    uint64_t stop = 0;
    uint64_t step = 1; // дефолтный шаг всегда +1
    if (!u64Of(ops[0], start) || !u64Of(ops[1], stop) || (r.hasStep() && (!u64Of(ops[2], step) || step == 0))) {
        return std::nullopt;
    }
    if (stop <= start) {
        return int64_t{0}; // полуоткрытый [start, stop): пустой (в т.ч. start == stop)
    }
    const uint64_t within = stop - start;
    const uint64_t total = within / step + ((within % step) != 0 ? 1u : 0u);
    if (total > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return std::nullopt;
    }
    return static_cast<int64_t>(total);
}

/// Проверка совместимости источника-ЛИТЕРАЛА (строка/словарь/диапазон) со статической формой цели.
/// `nullopt` — совместимо либо статически неопределимо (проверит runtime reshape); иначе — текст
/// причины (диагностику с нужным диапазоном выдаёт вызывающий).
[[nodiscard]] inline std::optional<std::string> tensorSourceShapeError(const AstNodeBase* value, const std::vector<uint64_t>& targetDims) {
    if (value == nullptr || targetDims.empty()) {
        return std::nullopt;
    }
    int64_t expected = 1;
    for (const uint64_t d : targetDims) {
        expected *= static_cast<int64_t>(d);
    }
    if (const std::optional<int64_t> rangeCount = rangeLiteralElementCount(value); rangeCount.has_value()) {
        if (*rangeCount != expected) {
            return std::format("tensor range initializer has {} element(s), but the declared shape requires {}", *rangeCount, expected);
        }
        return std::nullopt;
    }
    if (const std::optional<int64_t> count = stringLiteralElementCount(value); count.has_value()) {
        if (*count != expected) {
            return std::format("tensor string initializer has {} element(s), but the declared shape requires {}", *count, expected);
        }
        return std::nullopt;
    }
    if (isNestedArrayLiteral(value)) {
        const std::optional<std::vector<uint64_t>> shape = inferTensorShapeFromNesting(static_cast<const DictLiteralNode&>(*value));
        if (!shape.has_value()) {
            return std::string("tensor initializer is not rectangular");
        }
        int64_t count = 1;
        for (const uint64_t d : *shape) {
            count *= static_cast<int64_t>(d);
        }
        if (count != expected) {
            return std::format("tensor initializer has {} element(s), but the declared shape requires {}", count, expected);
        }
    }
    return std::nullopt;
}

} // namespace trust::tensor_source