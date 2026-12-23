#pragma once

// Метаданные вызова, НЕ входящие в идентичность типа: имена параметров и наличие значения
// по умолчанию. Нужны для привязки именованных/опциональных аргументов к слотам сигнатуры.
// Значения по умолчанию и имена НЕ входят в TypeKey/суффикс перегрузки (C++-идентичность
// сигнатуры определяется только типами параметров).

#include "analysis/builtin_catalog.hpp"
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "location/decl_id.hpp"
#include "types/call/binders.hpp"
#include "types/type_id.hpp"
#include "types/visibility.hpp"

#include <cstdint>

namespace trust {

/// Единая идентичность вызываемой сущности ([call.single-entity-and-axes]/D-C1): совпадает с `DeclId` объявления; для
/// синтетических/builtin-вызовов — синтетический `DeclId` (зарезервированный диапазон ordinal).
using CallableId = DeclId;

/// Один параметр вызываемого набора: имя и наличие значения по умолчанию.
struct ParamSlot {
    std::string name;
    bool hasDefault = false;
};

struct CallableParamInfo {
    std::vector<ParamSlot> slots; ///< порядок = порядок объявленных параметров
    /// Объявление-владелец default-выражений (`DeclId`; `INVALID` — defaults отсутствуют либо метаданные
    /// native/builtin). Только ИДЕНТИЧНОСТЬ: узел AST остаётся собственностью объявления ([fact.owner]), адресация —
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

/// ОДНА запись вызываемой сущности ([call.single-entity-and-axes]): свободной функции, метода, оператора, конструктора,
/// синтетического/builtin-объявления. Единый элемент `Symbol::overloads` и `MethodRef::entries`.
/// Идентичность записи — `decl` (`DeclId`, валидна для ВСЕХ вызываемых сущностей, включая
/// синтетические/builtin); сигнатура — `signature` (`TypeId`); binder-контекст объявления —
/// `binders` (позиционная C++-идентичность перегрузки).
struct CallableOverload {
    TypeId signature{INVALID_TYPE_ID}; ///< интернированный FunctionTypeData (identity сигнатуры)
    CallableParamInfo params;          ///< имена/defaults (не входят в TypeKey)
    DeclId decl{};                     ///< единая идентичность вызываемой сущности ([call.single-entity-and-axes])
    /// C++-доступ МЕТОДА тела класса (Public по умолчанию; у свободных функций/встроенных
    /// методов всегда Public). Ставит семантика из `AstNodeBase::visibility`; читает проверка доступа.
    Visibility access{Visibility::Public};
    /// Метод объявлен `@[virtual@]` (или `@[override@]`, который сохраняет виртуальность). Факт
    /// хранится на сигнатуре-перегрузке: проверка `@[override@]` ищет ВИРТУАЛЬНЫЙ метод базы.
    bool isVirtual = false;
    /// Метод объявлен `@[final@]` (C++ `final`): переопределение в производных классах запрещено.
    /// Хранится рядом с `isVirtual` — перегрузка (вкл. оператор-методы) владеет фактом ([fact.owner]).
    bool isFinal = false;
    /// Свободная функция в области имени типа помечена `@[supersede@]` — явно заменяет
    /// существующее определение члена типа (семантический факт, отличный от `@[override@]`).
    bool isSupersede = false;
    /// Namespace-путь объявления свободной функции внутри его модуля (`ns::sub`; пусто —
    /// модульный уровень). Материализуется таблицей из ключа регистрации (владеющая строка:
    /// lifetime не зависит от пула ключей): кодоген печатает C++-имя ВЫБРАННОЙ перегрузки, а не
    /// spelling ссылки (слияние `using` из разных областей).
    std::string namespacePath;
    /// Константность члена (`@[const@]`/`^`): отличает const/non-const перегрузки одного метода
    /// (сигнатура функции константность не несёт). Для свободных функций/переменных — false.
    bool isConst = false;
    /// Binder-контекст объявления (`bindersOfDecl`): позиционная C++-идентичность перегрузки.
    TemplateBinders binders;
    /// Нативное C++-объявление (внешний символ: `FuncDecl::bindsNativeCpp`).
    bool nativeCpp = false;
    /// Forward-объявление без тела (завершается определением; запись заменяется).
    bool forwardDeclared = false;
    /// Сигнатура объявления — зависимая (tensor-метод: вычисляется из статической формы); `signature`
    /// хранит прототип-шаблон, конкретная сигнатура вызова — `CallSelection::effectiveSignature`.
    bool signatureDependent = false;
    /// Понижение аргументов вызова ([call.single-entity-and-axes]): print/format-понижение — свойство выбранной функции,
    /// а не формы вызова (см. `ArgumentLowering`).
    ArgumentLowering argumentLowering{ArgumentLowering::kDeclared};
};

/// Запись ВСТРОЕННОЙ (компиляторной) вызываемой операции ([call.single-entity-and-axes]): identity — `decl`, операция —
/// payload-вариант (intrinsic либо runtime-символ; невалидное/смешанное состояние невозможно
/// типом). Вид операции (`kind()`) — производный предикат варианта. `argumentLowering` —
/// ортогональный факт понижения аргументов вызова. Аналог `FunctionDecl` с `BuiltinID` в Clang /
/// `DefId` с `DefKind` в Rust.
struct BuiltinOp {
    DeclId decl{}; ///< единая идентичность вызываемой сущности ([call.single-entity-and-axes])
    std::variant<IntrinsicId, RuntimeSymbolId> operation;
    /// Понижение аргументов вызова ([call.single-entity-and-axes]): свойство выбранной операции (не формы вызова).
    ArgumentLowering argumentLowering{ArgumentLowering::kDeclared};

    /// Дефолтного payload нет: операция задаётся явно (забытая инициализация не даёт молчаливый assert).
    BuiltinOp() = delete;
    BuiltinOp(DeclId decl_, std::variant<IntrinsicId, RuntimeSymbolId> operation_, ArgumentLowering lowering = ArgumentLowering::kDeclared)
    : decl(decl_)
    , operation(operation_)
    , argumentLowering(lowering) {}

    [[nodiscard]] BuiltinOpKind kind() const noexcept {
        return std::holds_alternative<IntrinsicId>(operation) ? BuiltinOpKind::kIntrinsic : BuiltinOpKind::kRuntimeSymbol;
    }
    [[nodiscard]] std::optional<IntrinsicId> intrinsic() const noexcept {
        const IntrinsicId* id = std::get_if<IntrinsicId>(&operation);
        return id != nullptr ? std::optional<IntrinsicId>(*id) : std::nullopt;
    }
    [[nodiscard]] std::optional<RuntimeSymbolId> runtime() const noexcept {
        const RuntimeSymbolId* id = std::get_if<RuntimeSymbolId>(&operation);
        return id != nullptr ? std::optional<RuntimeSymbolId>(*id) : std::nullopt;
    }
};

} // namespace trust
