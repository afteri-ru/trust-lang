// Целевые C++-факты ТИПА (C++-имя, целевые `#include`, библиотеки линковки, C++-имя нативного
// шаблона) — ЕДИНСТВЕННЫЙ владелец ([fact.owner]/[target.facts-owner]). Владелец — per-run `TargetContract` (компонент
// `target`), а НЕ языковая модель (`types`). Ключ — КАНОНИЧЕСКИЙ `TypeId` (канонизация — у
// вызывающего через `TypeStore::cppFactsKeyOf`; `target` не зависит от `types`).
//
// Seed встроенных интринсиков (`builtinCppSeed`) и вида ссылки (`builtinRefCppSeed`) объявляется
// статическими таблицами; `Pipeline` (и тестовая фикстура) связывают «имя↔TypeId» и засевают контракт.
//

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "trust/type_state.hpp"    // TypeId/std::hash<TypeId> — единый заголовок контракта представления
#include "target/cpp_standard.hpp" // CppStandard — требование стандарта, объявленное на типе

namespace trust {

/// Целевые C++-факты одного типа. Отдельного статуса реализации нет: факты пишет либо seed
/// встроенного типа, либо загрузка реализации (`Name = %cpp { ... };`), либо объявление
/// нативного класса/шаблона.
struct CppTypeFacts {
    std::string cppName;                      ///< C++-имя типа (пусто — C++-имя решает рендерер)
    std::vector<std::string> preprocIncludes; ///< директивы препроцессора; первый — основной
    std::vector<std::string> libs;            ///< логические библиотеки `@[link("name")@]` (on-use)
    std::string cppTemplate;                  ///< C++-имя нативного шаблона (пусто — не шаблон)
    /// Требование стандарта из `@[cpp_std("c++NN"[, "removed"])@]` объявления типа ([target.facts-owner], как libs/include).
    /// Проверяется ON-USE (TypeNameResolver), НЕ на эмиссии объявления: тип регистрируется всегда.
    std::optional<CppStandard> minCppStandard;
    std::optional<CppStandard> removedCppStandard; ///< второй аргумент (`removed`), если задан
};

/// Строка seed-таблицы встроенных интринсиков: trust-имя → целевые C++-факты.
struct BuiltinCppSeedEntry {
    std::string_view name;
    std::string_view cppName;
    std::vector<std::string_view> includes;
    /// C++-имя нативного шаблона (пусто — не шаблон; `std::optional` и т.п.).
    std::string_view cppTemplate;
};

/// Целевые C++-факты ВИДА ССЫЛКИ (C++-имя шаблона обёртки и её include). Ключ — `RefType`
/// (ось представления `trust/type_state.hpp`); владелец — `TypeCppFacts` ([fact.owner]/[target.facts-owner]).
struct RefCppFacts {
    std::string cppTemplate;           ///< C++-имя шаблона обёртки (`std::shared_ptr`, …)
    std::vector<std::string> includes; ///< базовые include-директивы вида (без sync-добавки)
};

/// Строка seed-таблицы целевых фактов вида ссылки.
struct BuiltinRefCppSeedEntry {
    RefType kind;
    std::string_view cppTemplate;
    std::vector<std::string_view> includes;
};

/// Статическая seed-таблица целевых фактов вида ссылки (владелец — `target`).
[[nodiscard]] const std::vector<BuiltinRefCppSeedEntry>& builtinRefCppSeed();

/// Статическая seed-таблица целевых фактов встроенных интринсиков (владелец — `target`).
[[nodiscard]] const std::vector<BuiltinCppSeedEntry>& builtinCppSeed();

/// Проекция строки seed-таблицы в целевые факты (единая точка seed → `CppTypeFacts`).
[[nodiscard]] CppTypeFacts cppTypeFactsFromSeed(const BuiltinCppSeedEntry& entry);

/// Хранилище целевых C++-фактов типа (карта `TypeId → CppTypeFacts`). Per-run.
class TypeCppFacts {
  public:
    /// Факты реализации/объявления (user) — «загружена реализация». Помечает ключ как user.
    void set(TypeId id, CppTypeFacts facts);
    /// Seed-факты встроенного интринсика — НЕ помечают ключ как user (предикат `hasUser`).
    void seed(TypeId id, CppTypeFacts facts);
    /// Seed целевых фактов вида ссылки (C++-имя шаблона и include).
    void seedRef(RefType kind, RefCppFacts facts);

    /// Записать ТОЛЬКО требование стандарта, объявленное на объявлении типа (`@[cpp_std@]`), не трогая
    /// прочие факты и НЕ помечая ключ как user: тип регистрируется всегда, требование проверяется
    /// on-use (TypeNameResolver). Создаёт запись при отсутствии (cppName пуст — решает рендерер).
    void setCppStandard(TypeId id, std::optional<CppStandard> min, std::optional<CppStandard> removed);

    [[nodiscard]] const CppTypeFacts* factsOf(TypeId id) const noexcept;
    /// Есть ли ПОЛЬЗОВАТЕЛЬСКАЯ реализация (не seed) — предикат «реализовано».
    [[nodiscard]] bool hasUser(TypeId id) const noexcept;
    [[nodiscard]] std::string_view cppNameOf(TypeId id) const noexcept;
    [[nodiscard]] const RefCppFacts* refFactsOf(RefType kind) const noexcept;
    /// C++-имя шаблона обёртки вида ссылки (пусто — факт не засеян/вид не шаблонный).
    [[nodiscard]] std::string_view refCppTemplateOf(RefType kind) const noexcept;
    /// Include-директивы вида ссылки; `sync` добавляет заголовок синхронизации.
    [[nodiscard]] std::vector<std::string> refIncludesOf(RefType kind, bool sync) const;

  private:
    std::unordered_map<TypeId, CppTypeFacts> m_byType;
    std::unordered_set<TypeId> m_user;
    std::map<RefType, RefCppFacts> m_refByKind;
};

/// Заполнить хранилище целевыми фактами всех видов ссылки из `builtinRefCppSeed` (единая точка seed).
void seedBuiltinRefCppFacts(TypeCppFacts& facts);

} // namespace trust
