#pragma once

// Общее иммутабельное ядро встроенных типов: строится ОДИН раз и разделяется всеми
// экземплярами TypeSystem. Пользовательские типы живут в каждом экземпляре отдельно.
// Таблица `structural` — стартовая таблица интернирования seed-структурных типов (сигнатуры
// методов встроенных типов, `Array<Int64>` для `%shape^` и т.п.). Инстанс продолжает её,
// иначе та же структура получила бы второй TypeId.

#include <cstddef>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "types/names/storage_key.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

namespace trust {

struct BuiltinTypeCore {
    std::deque<TypeDescriptor> descriptors;                            ///< index = registry_index - 1
    std::unordered_map<StorageKey, TypeId, StorageKeyHash> name_to_id; ///< встроенные имена (+ cpp-имена)
    std::size_t builtinCount = 0;                                      ///< = descriptors.size()
    std::unordered_map<TypeKey, TypeId, TypeKeyHash> structural;

    /// Канонические имена встроенных типов в порядке регистрации (проекция, не адрес дескриптора:
    /// §4/R49 — `TypeDescriptor` наружу не выдаётся).
    [[nodiscard]] std::vector<std::string_view> typeNames() const {
        std::vector<std::string_view> names;
        names.reserve(descriptors.size());
        for (const TypeDescriptor& descriptor : descriptors) {
            names.push_back(descriptor.name);
        }
        return names;
    }

    /// true — имя принадлежит встроенному типу.
    [[nodiscard]] bool containsType(std::string_view type_name) const {
        for (const TypeDescriptor& descriptor : descriptors) {
            if (descriptor.name == type_name) {
                return true;
            }
        }
        return false;
    }

    /// Члены встроенного типа: (bare-имя, вызываемый). Вызываемый — метод, алиас метода либо поле
    /// функционального типа. Проекция ВЛАДЕЛЬЦА ядра: потребители (LSP-автодополнение) не читают
    /// `TypeDescriptor` напрямую. Пусто — имя не встроенный тип.
    [[nodiscard]] std::vector<std::pair<std::string, bool>> membersOf(std::string_view type_name) const {
        std::vector<std::pair<std::string, bool>> members;
        const TypeDescriptor* descriptor = nullptr;
        for (const TypeDescriptor& candidate : descriptors) {
            if (candidate.name == type_name) {
                descriptor = &candidate;
                break;
            }
        }
        if (descriptor == nullptr) {
            return members;
        }
        for (const auto& [key, info] : descriptor->methods) {
            (void)info;
            members.emplace_back(key.name, true);
        }
        for (const auto& [alias, target] : descriptor->methodAliases) {
            (void)target;
            members.emplace_back(alias, true);
        }
        if (!descriptor->data.has_value()) {
            return members;
        }
        const auto* tuple = std::get_if<TupleTypeData>(&*descriptor->data);
        if (tuple == nullptr) {
            return members;
        }
        for (const auto& element : tuple->elements) {
            if (element.name.empty()) {
                continue;
            }
            const TypeId element_type = element.type.getTypeId();
            members.emplace_back(element.name, element_type.isValid() && typeGroupOf(element_type) == Group::kCallable);
        }
        return members;
    }
};

} // namespace trust
