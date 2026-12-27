#pragma once

// Значения таблицы символов: результат регистрации, символ и его перегрузки.
// Без поведения таблицы: подсистемы (скоупы/реестр/поверхность/сайты/алиасы) включают этот
// заголовок, не завися от фасада SymbolTable.

#include "types/call.hpp"
#include "types/registry/callable_registry.hpp"
#include "types/type_id.hpp"
#include "utils/error.hpp"
#include "utils/string_interner.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

class AstNodeBase;

/// Стабильное имя символа: view в StringInterner (временные строки безопасны).
[[nodiscard]] inline std::string_view stableSymbolName(std::string_view name) {
    return internText(name);
}

/// Результат регистрации символа с поддержкой завершения forward-объявления.
enum class DeclResult {
    Inserted,          ///< Новое имя вставлено в текущий скоуп.
    Completed,         ///< Существующее forward-объявление завершено определением (символ обновлён).
    Overloaded,        ///< Набор перегрузок расширен функцией с ОТЛИЧАЮЩЕЙСЯ сигнатурой.
    AlreadyRegistered, ///< Тот же узел AST уже зарегистрирован (повторный/ромбовидный импорт): не дубль.
    Duplicate,         ///< Имя занято: точный дубль / конфликт kinds (func vs var).
    SignatureMismatch, ///< C++-идентичная сигнатура, но структурно иная (напр. переименованы binder'ы).
};

/// Месторасположение переменной (физическая память) - как принято в компиляторах.
/// Фиксируется анализатором имён при создании переменной.
/// Единый источник: X-макрос генерирует и enum, и читаемые имена (storageName в debug_scope.hpp).
#define TRUST_STORAGE_NAMES(O)                                 \
    /* глобальный сегмент данных (модуль/глобальный скоуп) */  \
    O(Global, "global")                                        \
    /* стек (функция/блок) */                                  \
    O(Local, "local")                                          \
    /* статические данные области имён (имя содержит '::') */  \
    O(Static, "static")                                        \
    /* TLS-сегмент (атрибут @[thread_local@]) */               \
    O(ThreadLocal, "thread")                                   \
    /* поле экземпляра record/class (не статическое данное) */ \
    O(Field, "field")

enum class Storage {
#define TRUST_STORAGE_ENUM(name, text) name,
    TRUST_STORAGE_NAMES(TRUST_STORAGE_ENUM)
#undef TRUST_STORAGE_ENUM
};

/// Перегрузки вызываемой сущности на привязке имени — единая запись `CallableOverload` ([call.single-entity-and-axes],
/// определена в `types/call/callable_info.hpp`): сигнатура + метаданные + идентичность (`DeclId`).

/// Symbol entry stored in the symbol table.
/// Узел объявления (decl) - источник истины: kind, range, атрибуты и определение (init/body).
/// QualType type - type-state места: identity + const/inferred.
/// Identity-часть — `type.getTypeId()`; состояние — методы `isConst()/isInferred()`.
/// Flow-факты (definite assignment) вычисляет CFG/dataflow-проход (semantic/definite_assignment).
/// Элемент словаря, известный из литерала-инициализатора/append: ОДИН контейнер записей ([fact.no-ordinal-coupling]).
struct DictSlot {
    std::string name; ///< ключ; пусто — позиционный/неизвестный
    QualType type;    ///< тип значения элемента
};

struct Symbol {
    std::string_view name;             ///< Каноническое имя (view: AST/StringInterner).
    QualType type;                     ///< Type-state места (identity + const/inferred).
    AstNodeBase* decl = nullptr;       ///< Узел объявления; невладеющая ссылка.
    Storage storage = Storage::Global; ///< Месторасположение переменной (физическая память).
    /// Диагностический recovery-факт: объявление зарегистрировано после ошибки сигнатуры;
    /// имя занято (каскад `undefined name` подавлен), вызов типизируется как невалидный.
    bool declaredInvalid = false;
    /// Элементы словаря (порядок = порядок литерала/append); nullopt — состав неизвестен ([fact.no-ordinal-coupling]).
    std::optional<std::vector<DictSlot>> dictElements;

    /// Индексы перегрузок функционального имени в `CallableRegistry` (`CallableId` = `DeclId`);
    /// пуст для не-функций (записи принадлежат единому реестру, [call.single-entity-and-axes]/D-C2). Выбор сигнатуры — резолвер.
    std::vector<CallableId> overloads;
};

/// Основная (первая) объявленная сигнатура вызываемого символа (проекция записи реестра).
[[nodiscard]] inline TypeId primarySignature(const CallableRegistry& callables, const Symbol& sym) {
    EXPECT(!sym.overloads.empty() && "primarySignature requires a callable symbol");
    return callables.get(sym.overloads.front()).signature;
}

/// Проекция набора сигнатур (identity) символа в порядке набора (записи — в `CallableRegistry`).
/// Требует вызываемый символ (непустой `overloads`): для не-функции проекция не определена.
[[nodiscard]] inline std::vector<TypeId> overloadSignatures(const CallableRegistry& callables, const Symbol& sym) {
    EXPECT(!sym.overloads.empty() && "overloadSignatures requires a callable symbol");
    std::vector<TypeId> out;
    out.reserve(sym.overloads.size());
    for (const CallableId id : sym.overloads) {
        out.push_back(callables.get(id).signature);
    }
    return out;
}

} // namespace trust
