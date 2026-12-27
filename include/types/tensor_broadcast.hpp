#pragma once

// types/tensor_broadcast.hpp - ЕДИНСТВЕННЫЙ владелец ([fact.owner]/[fact.single-derivation]) правила broadcasting СТАТИЧЕСКИХ форм
// тензора: совместимость двух форм и форма результата поэлементной операции (сравнение/арифметика/
// логика). Правило то же, что NumPy/torch (выравнивание осей справа; размерности равны либо одна из
// них равна 1). Общий для семантики (вывод типа результата тензорной бинарной операции); факт не
// хранится — это чистая функция над формами (аксессор `tensorDimensions`).

#include <algorithm>
#include <cstdint>
#include <vector>

namespace trust {

/// Результат вывода формы broadcast: совместимость + форма результата.
struct TensorBroadcastShape {
    bool compatible = true;
    std::vector<uint64_t> shape;
};

/// Свести две СТАТИЧЕСКИЕ формы по правилу broadcast. Пустая форма — ранг неизвестен/динамический:
/// результат статически не выводится (пустая форма), совместимость НЕ опровергается (runtime
/// проверяет фактическую форму). Несовместимые размерности (не равны и ни одна не 1) —
/// `compatible = false` с пустой формой.
[[nodiscard]] inline TensorBroadcastShape broadcastTensorShapes(const std::vector<uint64_t>& lhs, const std::vector<uint64_t>& rhs) {
    TensorBroadcastShape out;
    if (lhs.empty() || rhs.empty()) {
        return out; // динамическая/неизвестная форма: статический вывод невозможен
    }
    const std::size_t rank = std::max(lhs.size(), rhs.size());
    out.shape.resize(rank, 0);
    for (std::size_t i = 0; i < rank; ++i) {
        // Выравнивание справа: недостающие ведущие оси трактуются как 1.
        const uint64_t l = (i < rank - lhs.size()) ? 1 : lhs[i - (rank - lhs.size())];
        const uint64_t r = (i < rank - rhs.size()) ? 1 : rhs[i - (rank - rhs.size())];
        if (l == r) {
            out.shape[i] = l;
        } else if (l == 1) {
            out.shape[i] = r;
        } else if (r == 1) {
            out.shape[i] = l;
        } else {
            out.compatible = false;
            out.shape.clear();
            return out;
        }
    }
    return out;
}

} // namespace trust