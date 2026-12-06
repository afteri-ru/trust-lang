// Реализация хранилища целевых C++-фактов типа и seed-таблицы интринсиков (см. заголовок).
#include "target/type_cpp_facts.hpp"
#include "target/target.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace trust {

namespace {

constexpr std::string_view kCstdintInclude = "#include <cstdint>";
constexpr std::string_view kMemoryInclude = "#include <memory>";

/// Seed встроенных интринсиков: единственный источник целевых C++-фактов этих типов (R1/R37).
/// Пользовательские факты приходят из реализации/объявления (см. `BuiltinRegistry`/semantic).
const std::vector<BuiltinCppSeedEntry> kBuiltinCppSeed = {
    {.name = "Bool", .cppName = "bool", .includes = {}},
    {.name = "Int8", .cppName = "int8_t", .includes = {kCstdintInclude}},
    {.name = "Int16", .cppName = "int16_t", .includes = {kCstdintInclude}},
    {.name = "Int32", .cppName = "int32_t", .includes = {kCstdintInclude}},
    {.name = "Int64", .cppName = "int64_t", .includes = {kCstdintInclude}},
    {.name = "UInt8", .cppName = "uint8_t", .includes = {kCstdintInclude}},
    {.name = "UInt16", .cppName = "uint16_t", .includes = {kCstdintInclude}},
    {.name = "UInt32", .cppName = "uint32_t", .includes = {kCstdintInclude}},
    {.name = "UInt64", .cppName = "uint64_t", .includes = {kCstdintInclude}},
    {.name = "Float32", .cppName = "float", .includes = {}},
    {.name = "Float64", .cppName = "double", .includes = {}},
    {.name = "Char", .cppName = "char", .includes = {}},
    {.name = "Char8", .cppName = "char8_t", .includes = {}},
    {.name = "Char16", .cppName = "char16_t", .includes = {}},
    {.name = "Char32", .cppName = "char32_t", .includes = {}},
    {.name = "WChar", .cppName = "wchar_t", .includes = {}},
    {.name = "allocator", .cppName = {}, .includes = {kMemoryInclude}, .cppTemplate = "std::allocator"},
};

} // namespace

const std::vector<BuiltinCppSeedEntry>& builtinCppSeed() {
    return kBuiltinCppSeed;
}

void TypeCppFacts::set(TypeId id, CppTypeFacts facts) {
    m_byType[id] = std::move(facts);
    m_user.insert(id);
}

void TypeCppFacts::seed(TypeId id, CppTypeFacts facts) {
    m_byType[id] = std::move(facts);
}

void TypeCppFacts::setCppStandard(TypeId id, std::optional<CppStandard> min, std::optional<CppStandard> removed) {
    if (!min.has_value() && !removed.has_value()) {
        return;
    }
    // `operator[]` создаёт запись с пустым cppName (рендерер тогда решает имя сам); НЕ помечает user
    // (предикат «реализовано» не затрагивается — тип регистрируется всегда, R1).
    CppTypeFacts& facts = m_byType[id];
    facts.minCppStandard = min;
    facts.removedCppStandard = removed;
}

const CppTypeFacts* TypeCppFacts::factsOf(TypeId id) const noexcept {
    const auto it = m_byType.find(id);
    return it == m_byType.end() ? nullptr : &it->second;
}

bool TypeCppFacts::hasUser(TypeId id) const noexcept {
    return m_user.contains(id);
}

std::string_view TypeCppFacts::cppNameOf(TypeId id) const noexcept {
    const CppTypeFacts* facts = factsOf(id);
    return facts != nullptr ? std::string_view(facts->cppName) : std::string_view{};
}

std::optional<std::uint32_t> TargetContract::charWidthOf(std::string_view cppName) const noexcept {
    if (cppName == "char" || cppName == "char8_t") {
        return 8u;
    }
    if (cppName == "char16_t") {
        return 16u;
    }
    if (cppName == "char32_t") {
        return 32u;
    }
    if (cppName == "wchar_t") {
        return osWcharWidth();
    }
    return std::nullopt;
}

} // namespace trust
