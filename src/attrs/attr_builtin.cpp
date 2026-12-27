#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"

#include <string_view>
#include <vector>

namespace trust {
namespace {

using Carrier = AttrCarrier;
constexpr std::uint64_t cb(Carrier carrier) noexcept {
    return attrCarrierBit(carrier);
}

constexpr std::uint64_t kFunc = cb(Carrier::Function) | cb(Carrier::Method);
constexpr std::uint64_t kVar = cb(Carrier::Variable) | cb(Carrier::StaticMember);
constexpr std::uint64_t kLocalVar = cb(Carrier::LocalVariable);
constexpr std::uint64_t kField = cb(Carrier::Field);
constexpr std::uint64_t kType = cb(Carrier::Type);
constexpr std::uint64_t kAlias = cb(Carrier::TypeAlias);
constexpr std::uint64_t kParam = cb(Carrier::Parameter);
constexpr std::uint64_t kEnumMember = cb(Carrier::EnumMember);

constexpr BuiltinAttrRule rule(std::string_view name, std::uint64_t carriers, AttrArgKind arg_kind = AttrArgKind::None, bool analyzer = false,
                               bool codegen = false, std::uint8_t default_count = 0, bool scope_level = false, bool functional = false) noexcept {
    BuiltinAttrRule entry;
    entry.m_name = name;
    entry.m_defaultParamCount = default_count;
    entry.m_carriers = carriers;
    entry.m_argKind = arg_kind;
    entry.m_analyzer = analyzer;
    entry.m_codegen = codegen;
    entry.m_scopeLevel = scope_level;
    entry.m_functional = functional;
    return entry;
}

/// Единая таблица встроенных атрибутов: имя, дефолты, носители, вид аргумента, флаги.
/// `allAttrCarriers()` использован там, где применимость (или тип-носитель) проверяет
/// собственный проход-владелец (типы, ref-kind, интеграция, корутины и т.п.).
constexpr BuiltinAttrRule kBuiltinAttrRules[] = {
    rule(attr::Pure, allAttrCarriers()),
    rule(attr::Send, allAttrCarriers()),
    rule(attr::Sync, allAttrCarriers()),
    rule(attr::Thread, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::ThreadSafe, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::Const, kVar | kLocalVar | kField | kParam | cb(Carrier::Method) | cb(Carrier::TypeUsage) | cb(Carrier::NativeMember) | cb(Carrier::ReturnType),
         AttrArgKind::None, true, true),
    rule(attr::Mutable, kField, AttrArgKind::None, true, true),
    rule(attr::Optional, allAttrCarriers(), AttrArgKind::None, true, true),
    rule(attr::Inbounds, 0u, AttrArgKind::None, true, true),
    rule(attr::Hot, kFunc, AttrArgKind::None, true, true),
    rule(attr::Cold, kFunc, AttrArgKind::None, true, true),
    rule(attr::StackCheck, kFunc, AttrArgKind::None, true, true, 1),
    rule(attr::FuncConst, allAttrCarriers(), AttrArgKind::None, true, true, 0, false, true),
    rule(attr::FuncPure, allAttrCarriers(), AttrArgKind::None, true, true, 0, false, true),
    rule(attr::NoExcept, allAttrCarriers(), AttrArgKind::None, true, true, 0, false, /*functional=*/true),
    rule(attr::Inline, kFunc, AttrArgKind::None, true, true),
    rule(attr::Comptime, kFunc | kVar | cb(Carrier::IfStatement), AttrArgKind::None, true, true),
    rule(attr::CppStd, kFunc | kType | kAlias | cb(Carrier::TypeSynonym) | cb(Carrier::Variable) | cb(Carrier::NativeImport) | cb(Carrier::NativeMember),
         AttrArgKind::CppStandard, true, true, 2, /*scope_level=*/true),
    rule(attr::ThreadLocal, kVar | kLocalVar, AttrArgKind::None, true, true),
    rule(attr::NoReturn, kFunc, AttrArgKind::None, true, true, 0, false, true),
    rule(attr::WillReturn, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true, false, 0, false, true),
    rule(attr::Coroutine, kFunc | kType, AttrArgKind::None, true, true, 2),
    rule(attr::Awaitable, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::Link, allAttrCarriers(), AttrArgKind::None, false, true, 1, /*scope_level=*/true),
    rule(attr::Include, allAttrCarriers(), AttrArgKind::None, true, true, 3, /*scope_level=*/true),
    rule(attr::Export, cb(Carrier::Function) | cb(Carrier::Variable) | cb(Carrier::StaticMember) | cb(Carrier::NativeImport), AttrArgKind::None, true, true, 1),
    rule(attr::Matcher, allAttrCarriers(), AttrArgKind::None, true, true, 1),
    rule(attr::Reftype, allAttrCarriers(), AttrArgKind::None, true, true, 3),
    rule(attr::Deleter, allAttrCarriers(), AttrArgKind::None, true, true, 1),
    rule(attr::Dependent, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::Container, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::RefContract, kType | cb(Carrier::NativeImport), AttrArgKind::None, /*analyzer=*/true, false, 3),
    rule(attr::Releases, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::StaticView, kType | cb(Carrier::NativeImport), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::Pin, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true),
    rule(attr::Lifetime, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true, false, 2),
    rule(attr::Format, allAttrCarriers(), AttrArgKind::None, /*analyzer=*/true, false, 3),
    rule(attr::Virtual, cb(Carrier::Method) | cb(Carrier::BaseClass) | cb(Carrier::NativeMember), AttrArgKind::None, true, true),
    rule(attr::Override, cb(Carrier::Method), AttrArgKind::None, true, true),
    rule(attr::Supersede, cb(Carrier::Function), AttrArgKind::None, /*analyzer=*/true, /*codegen=*/false),
    rule(attr::Final, cb(Carrier::Method) | kType, AttrArgKind::None, true, true),
    rule(attr::EnableSharedFromThis, kType, AttrArgKind::None, /*analyzer=*/true, /*codegen=*/true),
    rule(attr::NoDiscard, kFunc | kType, AttrArgKind::None, true, true, 1),
    rule(attr::Deprecated, kFunc | kVar | kLocalVar | kField | kType | kAlias | kEnumMember, AttrArgKind::None, true, true, 1),
    rule(attr::MaybeUnused, kFunc | kVar | kLocalVar | kField | kParam | kType | kAlias | kEnumMember, AttrArgKind::None, true, true),
    rule(attr::NoUniqueAddress, kField, AttrArgKind::None, true, true),
    rule(attr::Likely, cb(Carrier::IfStatement), AttrArgKind::None, true, true),
    rule(attr::Unlikely, cb(Carrier::IfStatement), AttrArgKind::None, true, true),
    rule(attr::AlwaysInline, kFunc, AttrArgKind::None, true, true),
    rule(attr::NoInline, kFunc, AttrArgKind::None, true, true),
    rule(attr::Flatten, kFunc, AttrArgKind::None, true, true),
    rule(attr::Used, kFunc | cb(Carrier::Variable) | kEnumMember, AttrArgKind::None, true, true),
    rule(attr::Unused, kFunc | kVar | kLocalVar | kField | kParam | kEnumMember, AttrArgKind::None, true, true),
    rule(attr::Visibility, kFunc | cb(Carrier::Variable) | kType | kEnumMember, AttrArgKind::Visibility, true, true, 1),
    rule(attr::Aligned, cb(Carrier::Variable) | kLocalVar | kField | kType | kEnumMember, AttrArgKind::Alignment, true, true, 1),
    rule(attr::Packed, kField | kType, AttrArgKind::None, true, true),
    rule(attr::Section, kFunc | cb(Carrier::Variable) | kEnumMember, AttrArgKind::Section, true, true, 1),
};

} // namespace

std::span<const BuiltinAttrRule> builtinAttrRules() noexcept {
    return kBuiltinAttrRules;
}

const BuiltinAttrRule* builtinAttrRule(std::string_view name) noexcept {
    for (const BuiltinAttrRule& entry : kBuiltinAttrRules) {
        if (entry.m_name == name) {
            return &entry;
        }
    }
    return nullptr;
}

const char* attrCarrierName(AttrCarrier carrier) noexcept {
    switch (carrier) {
    case AttrCarrier::Variable:
        return "a variable declaration";
    case AttrCarrier::LocalVariable:
        return "a local variable";
    case AttrCarrier::Field:
        return "a non-static data member";
    case AttrCarrier::StaticMember:
        return "a static data member";
    case AttrCarrier::Parameter:
        return "a function parameter";
    case AttrCarrier::ReturnType:
        return "a function return type";
    case AttrCarrier::Function:
        return "a function declaration";
    case AttrCarrier::Method:
        return "a method declaration";
    case AttrCarrier::BaseClass:
        return "a base class in an inheritance list";
    case AttrCarrier::FunctionAlias:
        return "an alias declaration (no C++ declaration is generated)";
    case AttrCarrier::NativeImport:
        return "a native import (its C++ declaration comes from a header)";
    case AttrCarrier::Type:
        return "a type declaration";
    case AttrCarrier::TypeAlias:
        return "a type alias declaration";
    case AttrCarrier::TypeSynonym:
        return "a type synonym with no C++ declaration";
    case AttrCarrier::TypeUsage:
        return "a type usage (attributes apply to declarations, not type references)";
    case AttrCarrier::NativeMember:
        return "a native-class interface member (no C++ declaration is emitted)";
    case AttrCarrier::EnumMember:
        return "an enum/variant member";
    case AttrCarrier::DestructureNonDeclarationTarget:
        return "a destructuring target that declares no variable ('_', assignment or rest-mutation target)";
    case AttrCarrier::LiteralElement:
        return "a dictionary/array literal element (attributes apply to declarations)";
    case AttrCarrier::LambdaCapture:
        return "a lambda capture (captures are not declarations that accept attributes)";
    case AttrCarrier::IfStatement:
        return "an if statement";
    case AttrCarrier::Statement:
        return "a statement other than an if";
    case AttrCarrier::Count:
        break;
    }
    return "this declaration";
}

void AttrPool::registerBuiltinAttrs(AttrPool& pool) {
    for (const BuiltinAttrRule& entry : kBuiltinAttrRules) {
        std::vector<std::string_view> defaults(entry.m_defaultParams.begin(), entry.m_defaultParams.begin() + entry.m_defaultParamCount);
        pool.registerBuiltinAttr(entry.m_name, std::move(defaults), entry.m_analyzer, entry.m_codegen);
    }
}

} // namespace trust
