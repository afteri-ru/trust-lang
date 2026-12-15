#pragma once

// Метаданные вызова, НЕ входящие в идентичность типа: имена параметров и наличие значения
// по умолчанию. Нужны для привязки именованных/опциональных аргументов к слотам сигнатуры.
// Значения по умолчанию и имена НЕ входят в TypeKey/суффикс перегрузки (C++-идентичность
// сигнатуры определяется только типами параметров).

#include <cstddef>
#include <string>
#include <vector>

#include "location/decl_id.hpp"
#include "types/type_id.hpp"
#include "types/visibility.hpp"

namespace trust {

/// Один параметр вызываемого набора: имя и наличие значения по умолчанию.
struct ParamSlot {
    std::string name;
    bool hasDefault = false;
};

struct CallableParamInfo {
    std::vector<ParamSlot> slots; ///< порядок = порядок объявленных параметров
    /// Объявление-владелец default-выражений (`DeclId`; `INVALID` — defaults отсутствуют либо метаданные
    /// native/builtin). Только ИДЕНТИЧНОСТЬ: узел AST остаётся собственностью объявления (R1), адресация —
    /// через `DeclNodeIndex`. При завершении forward-объявления определением владелец переносится.
    DeclId defaultsDecl{};

    /// Число обязательных параметров: первый параметр с default и все последующие считаются
    /// опциональными (C++-совместимое требование «defaults только в хвосте»).
    [[nodiscard]] std::size_t requiredCount() const noexcept {
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].hasDefault) {
                return i;
            }
        }
        return slots.size();
    }

    [[nodiscard]] bool hasAnyDefault() const noexcept {
        for (const ParamSlot& slot : slots) {
            if (slot.hasDefault) {
                return true;
            }
        }
        return false;
    }
};

/// ОДНА сигнатура вызываемого набора: identity + метаданные параметров + C++-суффикс.
/// Единый элемент для `Symbol::overloads` и `TypeDescriptor::methods[key]`.
struct CallableSignature {
    TypeId signature{INVALID_TYPE_ID}; ///< интернированный FunctionTypeData (identity)
    CallableParamInfo params;          ///< имена/defaults (не входят в TypeKey)
    /// Идентичность объявления метода — ЯЗЫКОВЫЙ ключ (R1): второй копии сигнатуры в `types` нет.
    /// Пусто — у синтетического/builtin-метода нет объявления.
    DeclId decl{};
    /// C++-доступ МЕТОДА тела класса (Public по умолчанию; у свободных функций/встроенных
    /// методов всегда Public). Ставит семантика из `AstNodeBase::visibility`; читает проверка доступа.
    Visibility access{Visibility::Public};
    /// Метод объявлен `@[virtual@]` (или `@[override@]`, который сохраняет виртуальность). Факт
    /// хранится на сигнатуре-перегрузке: проверка `@[override@]` ищет ВИРТУАЛЬНЫЙ метод базы.
    bool isVirtual = false;
};

} // namespace trust
