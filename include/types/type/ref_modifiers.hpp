#pragma once

// ЕДИНЫЙ владелец осей-модификаторов ссылочного узла `RefTypeData`: канонический порядок осей
// (он же порядок детей `TypeKey`, кода идентичности, отображения и сбора инклюдов), читающие
// аксессоры и матрица применимости к виду ссылки. Потребители не перечисляют поля по одному.
// Новая ось добавляется здесь (enum + switch-таблицы) и в `RefTypeData`; больше нигде.

#include "types/type/data_payload.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace trust {

class TypeStore;

/// Ось-модификатор узла ссылки в КАНОНИЧЕСКОМ порядке.
enum class RefModifierAxis : std::uint8_t {
    kDeleter = 0,
    kAccessPolicy = 1,
    kImpl = 2,
};

constexpr std::size_t kRefModifierAxisCount = 3;

/// Значение оси; `INVALID_TYPE_ID` — ось не задана.
[[nodiscard]] TypeId refModifierOf(const RefTypeData& data, RefModifierAxis axis) noexcept;

/// Запись оси (единственное место соответствия «ось → поле» для подстановки/построения).
void setRefModifier(RefTypeData& data, RefModifierAxis axis, TypeId value) noexcept;

/// Итерация ЗАДАННЫХ осей в каноническом порядке: `fn(axis, typeId)`.
template <typename F>
void forEachRefModifier(const RefTypeData& data, F&& fn) {
    for (std::size_t i = 0; i < kRefModifierAxisCount; ++i) {
        const auto axis = static_cast<RefModifierAxis>(i);
        const TypeId value = refModifierOf(data, axis);
        if (value != INVALID_TYPE_ID) {
            fn(axis, value);
        }
    }
}

/// Префикс кодекса идентичности оси (`D`/`P`/`I`).
[[nodiscard]] std::string_view refModifierCode(RefModifierAxis axis) noexcept;

/// Применимость оси к виду ссылки — ЕДИНАЯ матрица (семантика/валидация не дублируют условия).
[[nodiscard]] constexpr bool refModifierApplicable(RefType kind, RefModifierAxis axis) noexcept {
    switch (axis) {
    case RefModifierAxis::kDeleter:
        return kind == RefType::kUnique || kind == RefType::kShared;
    case RefModifierAxis::kAccessPolicy:
    case RefModifierAxis::kImpl:
        return kind == RefType::kShared || kind == RefType::kWeak;
    }
    return false;
}

/// Читающие аксессоры осей по типу-ссылке (единственный путь для потребителей вне types-зоны).
[[nodiscard]] TypeId refDeleterOf(const TypeStore& store, TypeId refType);
[[nodiscard]] TypeId refAccessPolicyOf(const TypeStore& store, TypeId refType);
[[nodiscard]] TypeId refImplOf(const TypeStore& store, TypeId refType);

} // namespace trust
