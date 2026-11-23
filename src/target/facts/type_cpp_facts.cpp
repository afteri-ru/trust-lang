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
constexpr std::string_view kOptionalInclude = "#include <optional>";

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
    {.name = "Optional", .cppName = {}, .includes = {kOptionalInclude}, .cppTemplate = "std::optional"},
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

namespace {

/// Ширина `wchar_t` ЦЕЛЕВОЙ платформы: Windows-ABI — 16 бит (UTF-16), прочие — 32 (UTF-32).
/// Пустой triple — хост-цель: ширина берётся у компилятора.
constexpr std::uint32_t wcharWidthOfTriple(std::string_view triple) noexcept {
    if (triple.empty()) {
        return static_cast<std::uint32_t>(sizeof(wchar_t) * 8);
    }
    const bool windows = triple.find("windows") != std::string_view::npos || triple.find("mingw") != std::string_view::npos ||
                         triple.find("cygwin") != std::string_view::npos;
    return windows ? 16u : 32u;
}

} // namespace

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
        return wcharWidthOfTriple(m_targetInfo.triple);
    }
    return std::nullopt;
}

} // namespace trust
