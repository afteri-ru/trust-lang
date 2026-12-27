// Идентичность объявления (`DeclId`): детерминированный id, назначаемый владельцем представления
// в порядке объявлений модуля-владельца ([fact.identity]/[identity.declaration-determinism]). Не зависит от порядка анализа/адресов и переживает
// клонирование; синтетические объявления, не имеющие AST-узла, получают DeclId из зарезервированного
// диапазона ordinal (старший бит) — единый владелец `syntheticDeclId` ([call.single-entity-and-axes]).
#pragma once

#include <cstdint>
#include <string_view>

namespace trust {

/// Идентификатор объявления: `ownerHash` (стабильный хеш логического имени модуля-владельца) + порядковый
/// номер объявления в модуле. Значение 0 (ordinal == 0) — «id отсутствует» (синтетика, неидентифицируемый узел).
class DeclId {
  public:
    DeclId() = default;

    [[nodiscard]] static DeclId fromParts(std::uint32_t ownerHash, std::uint32_t ordinal) noexcept {
        return DeclId{(static_cast<std::uint64_t>(ownerHash) << 32) | ordinal};
    }

    [[nodiscard]] bool isValid() const noexcept { return ordinal() != 0; }
    /// Упакованное значение id (ownerHash<<32 | ordinal) — детерминированный ключ таблиц фактов.
    [[nodiscard]] std::uint64_t value() const noexcept { return m_value; }
    [[nodiscard]] std::uint32_t ownerHash() const noexcept { return static_cast<std::uint32_t>(m_value >> 32); }
    [[nodiscard]] std::uint32_t ordinal() const noexcept { return static_cast<std::uint32_t>(m_value & 0xFFFFFFFFu); }

    friend bool operator==(DeclId a, DeclId b) noexcept { return a.m_value == b.m_value; }
    friend bool operator!=(DeclId a, DeclId b) noexcept { return a.m_value != b.m_value; }
    /// Полный детерминированный порядок по значению id: упорядоченные контейнеры с ключом `DeclId`
    /// (например, таблицы фактов кодогена) итерируются одинаково при одинаковом входе ([determinism.reproducibility]).
    friend bool operator<(DeclId a, DeclId b) noexcept { return a.m_value < b.m_value; }

  private:
    explicit DeclId(std::uint64_t value) noexcept
    : m_value(value) {}

    std::uint64_t m_value = 0;
};

/// Стабильный 32-битный хеш логического имени модуля-владельца (FNV-1a). Одинаковое имя — одинаковый хеш
/// на любом прогоне; смена имени модуля меняет id его объявлений (владелец id — объявление, [identity.declaration-determinism]).
[[nodiscard]] inline std::uint32_t declarationOwnerHash(std::string_view moduleLogicalName) noexcept {
    std::uint32_t h = 2166136261u;
    for (const char c : moduleLogicalName) {
        h ^= static_cast<unsigned char>(c);
        h *= 16777619u;
    }
    return h;
}

/// Коллизия владельца `DeclId`: ДВА РАЗНЫХ логических имени дают один 32-битный `ownerHash`.
/// Такая пара адресует один и тот же ключ в целевых хранилищах (`DeclCppFacts`) — молчаливое
/// слияние фактов двух модулей, поэтому вызывающий обязан превратить это в ICE (диагностика
/// с обоими именами). Одинаковые имена коллизией не являются.
[[nodiscard]] inline bool declarationOwnerHashCollision(std::string_view a, std::string_view b) noexcept {
    return a != b && declarationOwnerHash(a) == declarationOwnerHash(b);
}

/// Зарезервированный диапазон ordinal синтетических объявлений (старший бит): не пересекается с
/// pre-order id AST-объявлений модуля (`assignDeclarationIds` держит ordinal ниже границы).
inline constexpr std::uint32_t kSyntheticDeclOrdinalBase = 0x80000000u;

/// Логический владелец синтетических объявлений встроенных/types-доменов (нет AST-модуля).
inline constexpr std::string_view kBuiltinSyntheticDeclOwner = "\\builtin-synthetic";

/// Хеш дискриминатора синтетического объявления (FNV-1a 32): детерминированный ключ, не зависит
/// от порядка анализа/счётчиков сессии ([identity.declaration-determinism]/[determinism.reproducibility]).
[[nodiscard]] inline std::uint32_t syntheticDeclDiscriminatorHash(std::string_view discriminator) noexcept {
    std::uint32_t h = 2166136261u;
    for (const char c : discriminator) {
        h ^= static_cast<unsigned char>(c);
        h *= 16777619u;
    }
    return h;
}

/// ЕДИНСТВЕННЫЙ владелец вычисления синтетического `DeclId` ([call.single-entity-and-axes]): ключ — `(ownerHash,
/// discriminator)`; ordinal детерминированно выводится из дискриминатора в зарезервированном
/// диапазоне ([identity.declaration-determinism]/[determinism.reproducibility]: порядок вызовов и адреса в id не входят). Повторный запрос с тем же
/// ключом возвращает тот же id.
[[nodiscard]] inline DeclId syntheticDeclId(std::uint32_t ownerHash, std::string_view discriminator) noexcept {
    const std::uint32_t ordinal = kSyntheticDeclOrdinalBase | (syntheticDeclDiscriminatorHash(discriminator) & 0x7FFFFFFFu);
    return DeclId::fromParts(ownerHash, ordinal);
}

/// Хеш логического владельца синтетических объявлений встроенных типов (`\builtin-synthetic`).
[[nodiscard]] inline std::uint32_t builtinSyntheticOwnerHash() noexcept {
    return declarationOwnerHash(kBuiltinSyntheticDeclOwner);
}

} // namespace trust
