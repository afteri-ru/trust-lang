#pragma once

// Общее иммутабельное ядро встроенных типов: строится ОДИН раз и разделяется всеми
// экземплярами TypeSystem. Пользовательские типы живут в каждом экземпляре отдельно.
// Таблица `structural` — стартовая таблица интернирования seed-структурных типов (сигнатуры
// методов встроенных типов, `Array<Int64>` для `%shape^` и т.п.). Инстанс продолжает её,
// иначе та же структура получила бы второй TypeId.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "types/names/storage_key.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/callable_registry.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

namespace trust {

struct BuiltinTypeCore {
    std::deque<TypeDescriptor> descriptors;                            ///< index = registry_index - 1
    std::unordered_map<StorageKey, TypeId, StorageKeyHash> name_to_id; ///< встроенные имена (+ cpp-имена)
    std::size_t builtinCount = 0;                                      ///< = descriptors.size()
    std::unordered_map<TypeKey, TypeId, TypeKeyHash> structural;
    /// Канонический TypeId TChar-строки (`std::basic_string<TChar>`): у инстанса нет
    /// пользовательского имени (в C++ такого класса-имени нет); идентичность — инстанс
    /// шаблона с элементом `TChar` (единственный аксессор — `TypeStore::tcharStringType`).
    TypeId tcharStringType = INVALID_TYPE_ID;
    /// Записи вызываемых сущностей ядра (seed для `TypeSystem::m_callables`; [call.single-entity-and-axes]/D-C2).
    CallableRegistry callables;

    /// Канонические имена встроенных типов в порядке регистрации (проекция, не адрес дескриптора:
    /// §4/[fact.ownership-model-completeness] — `TypeDescriptor` наружу не выдаётся).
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
};

} // namespace trust
