// Целевые привязки нативных методов: метод встроенного типа → литеральное C++-имя
// реализации (делегат) + ФОРМА доступа оператора `[]`. ЕДИНСТВЕННЫЙ владелец ([fact.owner]); принадлежит
// контракту цели (`TargetContract`), а НЕ языковой модели ([target.facts-owner]). Заполняет семантика
// (`=`-тело builtin), читает кодоген.
// Ключ — десугарированный `TypeId` владельца; fallback «структурный контейнер → абстрактный
// builtin» применяет читатель (языковой предикат `BuiltinRegistry::abstractBuiltinOf`).

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include "trust/type_state.hpp" // TypeId/std::hash<TypeId>

namespace trust {

/// Форма ЦЕЛЕВОГО C++-доступа оператора `[]` ([target.facts-owner]): задаётся native-привязкой `_getitem_`
/// (написание делегата: `at`/`operator[]`/`operator()`), а не видом контейнера. Кодоген печатает
/// форму из привязки — компиляторных веток по виду типа нет.
enum class SubscriptForm : std::uint8_t {
    kMemberMethod,      ///< (obj).<member>(args) — привязка к именованному члену (напр. `at`)
    kSubscript,         ///< (obj)[args] — C++ `operator[]`
    kMultidimSubscript, ///< (obj)[a, b, ...] — C++23 многомерный `operator[]`
    kCall,              ///< (obj)(args) — C++ `operator()`
    kFreeFunction,      ///< trust::<fn>((obj), args) — свободная рантайм-функция индексации
};

class MethodDelegates {
  public:
    /// Привязка реализации метода builtin: `method` → литеральное C++-имя `delegate`.
    /// Форма доступа выводится из spelling'а делегата (единый кодек, [fact.owner]).
    void set(TypeId owner, std::string method, std::string delegate);
    /// Делегат метода у ВЛАДЕЛЬЦА `owner` (без fallback'ов); nullptr — привязки нет.
    [[nodiscard]] const std::string* findByOwner(TypeId owner, std::string_view method) const noexcept;
    /// Форма доступа оператора `[]` по привязке ([target.facts-owner]). Привязки нет → `kMemberMethod` (вызывающий
    /// отличает подписочную форму по ОТСУТСТВИЮ делегата, а не по этой проекции).
    [[nodiscard]] SubscriptForm subscriptFormOf(TypeId owner, std::string_view method) const noexcept;

  private:
    struct Binding {
        std::string cppName;                               ///< литеральное C++-имя члена/оператора
        SubscriptForm form = SubscriptForm::kMemberMethod; ///< форма доступа (для `[]`)
    };

    std::unordered_map<TypeId, std::unordered_map<std::string, Binding>> m_byOwner;
};

} // namespace trust
