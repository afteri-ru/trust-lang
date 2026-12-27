// Целевые C++-факты ОБЪЯВЛЕНИЙ: C/C++-имя нативной привязки (импорт `x := %cpp ...;`, экспорт
// `@[export("...")@]`). ЕДИНСТВЕННЫЙ владелец факта ([fact.owner]); принадлежит контракту цели
// (`TargetContract`, `target/`), а НЕ языковой модели.
//
// Фазы (одно хранилище, один владелец — [fact.owner]):
//   * на фазе конвертации Term→AST (до появления `DeclId`) имя живёт во ВРЕМЕННОМ носителе узла
//     (`Decl::m_pendingNativeCppName`, деталь конвертера);
//   * `assignDeclarationIds` переносит его сюда под ключ `DeclId` ([identity.declaration-determinism]) и очищает узел: после
//     назначения id языковая модель целевое C++-имя НЕ хранит.
//
// Целевые факты ТИПА (C++-имя/include/libs/шаблон) — `CppTypeFacts` (см. `type_cpp_facts.hpp`).

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "location/decl_id.hpp"

namespace trust {

class DeclCppFacts {
  public:
    /// C/C++-имя нативной привязки объявления — целевой факт (единственное хранилище, [fact.owner]).
    void setCppName(DeclId id, std::string cppName);
    /// C/C++-имя нативной привязки; пусто — привязки нет.
    [[nodiscard]] std::string_view cppNameOf(DeclId id) const noexcept;

    /// Обязательные `#include`-директивы целевой функции/объявления (например `"#include <format>"`).
    void setRequiredIncludes(DeclId id, std::vector<std::string> includes);
    [[nodiscard]] std::span<const std::string> requiredIncludesOf(DeclId id) const noexcept;

    /// C-ABI-имя символа экспорта (`@[export("NAME")@]` без `::`, Model B(b)): реальное C++-имя
    /// объявления СОХРАНЯЕТСЯ, а `NAME` публикуется `asm`-меткой. Пусто — C-ABI-экспорта нет.
    void setCppAliasName(DeclId id, std::string cppAlias);
    /// C-ABI-имя символа экспорта; пусто — нет.
    [[nodiscard]] std::string_view cppAliasNameOf(DeclId id) const noexcept;

    /// Целевой факт «тело FREE-функции обязано быть в ЗАГОЛОВКЕ модуля» (C++-шаблон/`@[comptime@]`).
    /// Вычисляется ОДИН раз C++-бэкендом (правило `bodyMustBeInModuleHeader`) при построении проекции
    /// заголовка и сохраняется здесь; эмиссия заголовка читает факт, НЕ пересчитывая ([fact.single-derivation]/[backend.no-reanalysis]).
    void setBodyInHeader(DeclId id, bool value);
    /// Тело обязано быть в заголовке модуля (по умолчанию false).
    [[nodiscard]] bool bodyInHeaderOf(DeclId id) const noexcept;

  private:
    struct Facts {
        std::string cppName;                       ///< C/C++-имя нативной привязки (пусто — привязки нет)
        std::string cppAlias;                      ///< C-ABI-имя символа экспорта (пусто — C-ABI-экспорта нет)
        bool bodyInHeader = false;                 ///< тело free-функции обязано быть в заголовке модуля
        std::vector<std::string> requiredIncludes; ///< обязательные `#include`-директивы
    };

    struct DeclIdHash {
        std::size_t operator()(DeclId id) const noexcept {
            const std::uint64_t h = (static_cast<std::uint64_t>(id.ownerHash()) << 32) | id.ordinal();
            return static_cast<std::size_t>(h * 1099511628211ull);
        }
    };

    std::unordered_map<DeclId, Facts, DeclIdHash> m_byDecl;
};

} // namespace trust
