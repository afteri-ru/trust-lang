#pragma once

// Значения таблицы символов: результат регистрации, символ и его перегрузки.
// Без поведения таблицы: подсистемы (скоупы/реестр/поверхность/сайты/алиасы) включают этот
// заголовок, не завися от фасада SymbolTable.

#include "types/call.hpp"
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

/// Одна перегрузка функции на привязке имени: сигнатура + метаданные вызова + объявление.
/// Элементы набора самодостаточны: сигнатура, метаданные вызова и объявление в одном элементе.
struct SymbolOverload {
    TypeId signature{INVALID_TYPE_ID}; ///< интернированный FunctionTypeData
    CallableParamInfo params;          ///< имена/defaults параметров объявления
    AstNodeBase* decl = nullptr;       ///< узел объявления (FuncDecl) перегрузки
    /// Namespace-путь объявления внутри его модуля (`ns::sub`; пусто — модульный уровень).
    /// Материализуется таблицей из ключа регистрации: кодоген обязан печатать C++-имя
    /// ВЫБРАННОЙ перегрузки, а не spelling ссылки (слияние `using` из разных областей).
    std::string_view namespacePath;
    /// Константность члена (`@[const@]`/`^`): отличает const/non-const перегрузки одного метода
    /// (сигнатура функции константность не несёт). Для свободных функций/переменных — false.
    bool isConst = false;
};

/// Symbol entry stored in the symbol table.
/// Узел объявления (decl) - источник истины: kind, range, атрибуты и определение (init/body).
/// QualType type - type-state места: identity + const/inferred.
/// Identity-часть — `type.getTypeId()`; состояние — методы `isConst()/isInferred()`.
/// Flow-факты (definite assignment) вычисляет CFG/dataflow-проход (semantic/definite_assignment).
/// Элемент словаря, известный из литерала-инициализатора/append: ОДИН контейнер записей (R14).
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
    /// Элементы словаря (порядок = порядок литерала/append); nullopt — состав неизвестен (R14).
    std::optional<std::vector<DictSlot>> dictElements;

    /// Набор перегрузок функционального имени; пуст для не-функций (выбор сигнатуры — резолвер).
    std::vector<SymbolOverload> overloads;
};

/// Проекция набора сигнатур (identity) символа в порядке набора. Требует вызываемый символ
/// (непустой `overloads`): для не-функции проекция не определена.
[[nodiscard]] inline std::vector<TypeId> overloadSignatures(const Symbol& sym) {
    EXPECT(!sym.overloads.empty() && "overloadSignatures requires a callable symbol");
    std::vector<TypeId> out;
    out.reserve(sym.overloads.size());
    for (const SymbolOverload& overload : sym.overloads) {
        out.push_back(overload.signature);
    }
    return out;
}

} // namespace trust
