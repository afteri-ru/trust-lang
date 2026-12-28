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
constexpr std::string_view kStringInclude = "#include <string>";

/// Seed встроенных интринсиков: единственный источник целевых C++-фактов этих типов ([fact.owner]/[target.facts-owner]).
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
    {.name = "std::allocator", .cppName = {}, .includes = {kMemoryInclude}, .cppTemplate = "std::allocator"},
    {.name = "std::char_traits", .cppName = {}, .includes = {kStringInclude}, .cppTemplate = "std::char_traits"},
};

} // namespace

const std::vector<BuiltinCppSeedEntry>& builtinCppSeed() {
    return kBuiltinCppSeed;
}

namespace {

constexpr std::string_view kTrustedCppInclude = "@stdlib/trusted-cpp.hpp";
constexpr std::string_view kTrustedCppSyncInclude = "@stdlib/trusted-cpp-sync.hpp";

/// Seed целевых фактов вида ссылки: C++-имя шаблона обёртки и её include ([fact.owner]/[target.facts-owner]).
const std::vector<BuiltinRefCppSeedEntry> kBuiltinRefCppSeed = {
    {.kind = RefType::kShared, .cppTemplate = "std::shared_ptr", .includes = {kMemoryInclude, kTrustedCppInclude}},
    {.kind = RefType::kWeak, .cppTemplate = "std::weak_ptr", .includes = {kMemoryInclude, kTrustedCppInclude}},
    {.kind = RefType::kUnique, .cppTemplate = "std::unique_ptr", .includes = {kMemoryInclude, kTrustedCppInclude}},
};

} // namespace

const std::vector<BuiltinRefCppSeedEntry>& builtinRefCppSeed() {
    return kBuiltinRefCppSeed;
}

CppTypeFacts cppTypeFactsFromSeed(const BuiltinCppSeedEntry& entry) {
    CppTypeFacts facts;
    facts.cppName = std::string(entry.cppName);
    facts.cppTemplate = std::string(entry.cppTemplate);
    for (const std::string_view include : entry.includes) {
        facts.preprocIncludes.emplace_back(include);
    }
    return facts;
}

void seedBuiltinRefCppFacts(TypeCppFacts& facts) {
    for (const BuiltinRefCppSeedEntry& entry : builtinRefCppSeed()) {
        RefCppFacts ref;
        ref.cppTemplate = std::string(entry.cppTemplate);
        for (const std::string_view include : entry.includes) {
            ref.includes.emplace_back(include);
        }
        facts.seedRef(entry.kind, std::move(ref));
    }
}

void TypeCppFacts::seedRef(RefType kind, RefCppFacts facts) {
    m_refByKind.insert_or_assign(kind, std::move(facts));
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
    // (предикат «реализовано» не затрагивается — тип регистрируется всегда, [fact.owner]).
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

const RefCppFacts* TypeCppFacts::refFactsOf(RefType kind) const noexcept {
    const auto it = m_refByKind.find(kind);
    return it == m_refByKind.end() ? nullptr : &it->second;
}

std::string_view TypeCppFacts::refCppTemplateOf(RefType kind) const noexcept {
    const RefCppFacts* facts = refFactsOf(kind);
    return facts != nullptr ? std::string_view(facts->cppTemplate) : std::string_view{};
}

std::vector<std::string> TypeCppFacts::refIncludesOf(RefType kind, bool sync) const {
    std::vector<std::string> includes;
    if (const RefCppFacts* facts = refFactsOf(kind); facts != nullptr) {
        includes = facts->includes;
    }
    if (sync) {
        includes.emplace_back(kTrustedCppSyncInclude);
    }
    return includes;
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
