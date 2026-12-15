// Зона методов типа: наборы сигнатур, алиасы имён, статические члены.
#include "types/registry/method_table.hpp"

#include "types/func/fn_identity.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/registry/type_store.hpp"
#include "types/names/type_names.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace trust {

namespace {

/// A member of an EXTERNAL C++ symbol: a static member key (`ns::Class::name`) or a member of a
/// native class/template. External C++ does not distinguish `using`, so such duplicates must be
/// rejected by FFI identity (aliases expanded), not only by the nominal Trust identity.
bool isNativeMember(const TypeDescriptor& desc, const MethodKey& key, const MethodInfo& info) {
    if (key.isStatic || info.isNative) {
        return true;
    }
    if (!desc.data.has_value()) {
        return false;
    }
    return std::holds_alternative<NativeClassTypeData>(*desc.data) || std::holds_alternative<NativeTemplateTypeData>(*desc.data);
}

} // namespace

void MethodTable::addMethod(TypeId type, std::string_view trustSpelling, TypeId funcType, std::vector<std::string_view> aliases, CallableParamInfo params,
                            TemplateBinders binders, Visibility access, DeclId decl, bool isVirtual) {
    EXPECT(trustSpelling.find('%') == std::string_view::npos && "addMethod: method name is trust-only ('%' is a binding, not a name)");
    std::vector<MethodKey> aliasKeys;
    aliasKeys.reserve(aliases.size());
    for (std::string_view alias : aliases) {
        EXPECT(alias.find('%') == std::string_view::npos && "addMethod: method alias is trust-only ('%' is a binding, not a name)");
        aliasKeys.push_back(methodKeyFromSpelling(alias));
    }
    addMethodImpl(type, methodKeyFromSpelling(trustSpelling), false, funcType, std::move(aliasKeys), std::move(params), binders, access, decl, isVirtual);
}

void MethodTable::addMethod(TypeId type, MethodKey key, TypeId funcType, std::vector<MethodKey> aliases, CallableParamInfo params, TemplateBinders binders,
                            Visibility access, DeclId decl, bool isVirtual) {
    const TypeDescriptor* desc = m_store.descriptorOf(m_store.desugaredTypeId(type));
    const bool isNative =
        key.isStatic || (desc != nullptr && desc->data.has_value() &&
                         (std::holds_alternative<NativeClassTypeData>(*desc->data) || std::holds_alternative<NativeTemplateTypeData>(*desc->data)));
    addMethodImpl(type, std::move(key), isNative, funcType, std::move(aliases), std::move(params), binders, access, decl, isVirtual);
}

namespace {

/// Тело регистрации метода в ДЕСКРИПТОРЕ (собственном дескрипторе пользовательского типа или в
/// overlay встроенного): проверки формы ключа, добавление перегрузки и алиасов. ЕДИНАЯ точка для
/// addMethodImpl и addBuiltinMethod (без дублирования правил).
void registerMethodIntoDescriptor(TypeDescriptor& desc, MethodKey key, bool isNative, TypeId funcType, std::vector<MethodKey> aliases, CallableParamInfo params,
                                  TemplateBinders binders, const FunctionIdentity& identity, Visibility access, DeclId decl, bool isVirtual) {
    EXPECT(isUnqualifiedType(funcType) && "addMethod: function type id must not carry type-state flags");
    EXPECT(!key.name.empty() && "addMethod: empty method name");
    EXPECT(key.name.find('%') == std::string::npos && "addMethod: method name is trust-only ('%' is a binding, not a name)");
    EXPECT(key.isStatic == (key.name.find("::") != std::string::npos) && "addMethod: isStatic must match the qualified method name");
    // Инвариант «одна форма имени»: другой КЛЮЧ с тем же именем и константностью недопустим
    // (нативный и обычный член с одним именем — один метод, регистрируется ОДНОЙ формой).
    for (const auto& [k, info] : desc.methods) {
        (void)info;
        EXPECT((k == key || k.name != key.name || k.isConst != key.isConst) &&
               "addMethod: method already registered on type (other name form, same name+constness)");
    }
    // Запись ключа: ПЕРЕГРУЗКИ добавляются; C++-идентичный дубль сигнатуры - EXPECT.
    MethodInfo& info = desc.methods[key];
    EXPECT((!info.overloads.empty() || !info.isNative) && "addMethod: native form set before registration");
    EXPECT(info.overloads.empty() || info.isNative == isNative && "addMethod: native form differs from the registered entry");
    info.isNative = isNative;
    std::vector<CallableSignature>& overloads = info.overloads;
    const TypeId sig = getUnqualifiedType(funcType);
    for (const CallableSignature& existing : overloads) {
        EXPECT(identity.compare(existing.signature, binders, sig, binders, IdentityScope::kOverload) != SignatureRelation::kEquivalent &&
               "addMethod: method already registered on type (duplicate C++ signature)");
        // Нативный метод: внешний C++ не различает `using`-алиасы -> нужна FFI-идентичность.
        if (isNativeMember(desc, key, info)) {
            EXPECT(identity.compare(existing.signature, binders, sig, binders, IdentityScope::kInterop) != SignatureRelation::kEquivalent &&
                   "addMethod: native method signatures are indistinguishable in C++ (aliases)");
        }
    }
    // Целевой C++-суффикс метода НЕ хранится здесь: его владелец — контракт `target`
    // (`DeclCppFacts` по `DeclId`), сюда пишется только ключ-идентичность объявления (R1).
    overloads.push_back(CallableSignature{sig, std::move(params), decl, access, isVirtual});
    // Алиасы: новые доверенные имена этого метода. Обязаны повторять семантику цели
    // (static/const совпадают; нативность — свойство записи, не ключа) и не конфликтовать.
    for (const MethodKey& aliasKey : aliases) {
        EXPECT(aliasKey.isStatic == key.isStatic && "addMethod: alias and target must be both static or both non-static");
        EXPECT(aliasKey.isConst == key.isConst && "addMethod: alias and target must be both const or both non-const");
        EXPECT(!aliasKey.name.empty() && "addMethod: empty method alias");
        for (const auto& [k, entry] : desc.methods) {
            (void)entry;
            EXPECT(k.name != aliasKey.name && "addMethod: alias conflicts with an existing method");
        }
        EXPECT(!desc.methodAliases.count(aliasKey.name) && "addMethod: alias already registered");
        desc.methodAliases[aliasKey.name] = key;
    }
}

} // namespace

void MethodTable::addMethodImpl(TypeId type, MethodKey key, bool isNative, TypeId funcType, std::vector<MethodKey> aliases, CallableParamInfo params,
                                TemplateBinders binders, Visibility access, DeclId decl, bool isVirtual) {
    const TypeId canonical = m_store.desugaredTypeId(type);
    TypeDescriptor* desc = m_store.writableDescriptor(canonical);
    EXPECT(desc != nullptr && "addMethod: unknown type (methods can only be added to user-defined types)");
    registerMethodIntoDescriptor(*desc, std::move(key), isNative, funcType, std::move(aliases), std::move(params), binders, m_identity, access, decl,
                                 isVirtual);
}

void MethodTable::addBuiltinMethod(TypeId type, MethodKey key, TypeId funcType, CallableParamInfo params) {
    // Дескрипторы встроенных типов живут в иммутабельном ядре (BuiltinTypeCore): метод,
    // объявленный `.src`-реализацией (`=`-тело), складывается в per-instance overlay.
    const TypeId canonical = m_store.desugaredTypeId(type);
    EXPECT(m_store.isBuiltinType(canonical) && "addBuiltinMethod: methods are only allowed on built-in types");
    TypeDescriptor& desc = m_builtinMethods[canonical];
    registerMethodIntoDescriptor(desc, std::move(key), /*isNative=*/false, funcType, /*aliases=*/{}, std::move(params), /*binders=*/{}, m_identity,
                                 /*access=*/Visibility::Public, /*decl=*/{}, /*isVirtual=*/false);
}

void MethodTable::clearBuiltinMethods() noexcept {
    m_builtinMethods.clear();
    m_typeOperators.clear();
}

void MethodTable::addTypeOperator(TypeId owner, std::string name) {
    EXPECT(name.size() > 2 && name.front() == '_' && name.back() == '_' && "addTypeOperator: expected a system dunder name");
    const TypeId canonical = m_store.desugaredTypeId(owner);
    EXPECT(canonical != INVALID_TYPE_ID && "addTypeOperator: operator operand type is unresolved");
    m_typeOperators[canonical].insert(std::move(name));
}

bool MethodTable::providesTypeOperator(TypeId owner, std::string_view name) const {
    const TypeId canonical = m_store.desugaredTypeId(owner);
    const auto it = m_typeOperators.find(canonical);
    return it != m_typeOperators.end() && it->second.find(std::string(name)) != it->second.end();
}

void MethodTable::addMemberType(TypeId owner, std::string name, TypeId declaredType) {
    EXPECT(!name.empty() && "addMemberType: empty member type name");
    EXPECT(declaredType != INVALID_TYPE_ID && "addMemberType: declared member type is unresolved");
    // ЕДИНЫЙ вход регистрации член-типа: пользовательский дескриптор (в т.ч. абстрактный native-шаблон)
    // — запись в дескриптор; ВСТРОЕННЫЙ тип (дескриптор ядра иммутабелен) — в per-instance overlay
    // (симметрично overlay методов). Член-типы builtin определяются их `.src` тем же механизмом.
    const TypeId canonical = m_store.desugaredTypeId(owner);
    if (m_store.isBuiltinType(canonical)) {
        m_store.addBuiltinMemberType(canonical, std::move(name), declaredType);
        return;
    }
    TypeDescriptor* desc = m_store.writableDescriptor(canonical);
    EXPECT(desc != nullptr && "addMemberType: unknown owner type");
    desc->memberTypes[std::move(name)] = declaredType;
}

namespace {

bool descriptorHasMethodSignature(const TypeDescriptor& desc, const MethodKey& key, TypeId sig, TemplateBinders binders, const FunctionIdentity& identity) {
    for (const auto& [storedKey, info] : desc.methods) {
        if (storedKey.name != key.name || storedKey.isConst != key.isConst) {
            continue;
        }
        for (const CallableSignature& s : info.overloads) {
            if (identity.compare(s.signature, binders, sig, binders, IdentityScope::kOverload) == SignatureRelation::kEquivalent) {
                return true;
            }
            // Native member: also indistinguishable in C++ through alias-expanded signatures.
            if (isNativeMember(desc, storedKey, info) &&
                identity.compare(s.signature, binders, sig, binders, IdentityScope::kInterop) == SignatureRelation::kEquivalent) {
                return true;
            }
        }
    }
    return false;
}

bool descriptorHasMemberName(const TypeDescriptor& desc, const MethodKey& key) {
    for (const auto& [storedKey, info] : desc.methods) {
        (void)info;
        if (storedKey.name == key.name && storedKey.isConst == key.isConst) {
            return true;
        }
    }
    return false;
}

} // namespace

bool MethodTable::hasOwnMethodSignature(TypeId type, std::string_view trustSpelling, TypeId signature, TemplateBinders binders) const {
    return hasOwnMethodSignature(type, methodKeyFromSpelling(trustSpelling), signature, binders);
}

bool MethodTable::hasOwnMethodSignature(TypeId type, MethodKey key, TypeId signature, TemplateBinders binders) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const TypeDescriptor* desc = m_store.descriptorOf(canonical);
    if (desc == nullptr) {
        return false;
    }
    const TypeId sig = getUnqualifiedType(signature);
    if (descriptorHasMethodSignature(*desc, key, sig, binders, m_identity)) {
        return true;
    }
    // Методы `.src`-реализации встроенного типа живут в per-instance overlay.
    if (const auto it = m_builtinMethods.find(canonical); it != m_builtinMethods.end()) {
        return descriptorHasMethodSignature(it->second, key, sig, binders, m_identity);
    }
    return false;
}

std::optional<std::size_t> MethodTable::findOwnMethodOverloadIndex(TypeId type, MethodKey key, TypeId signature, TemplateBinders binders) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const TypeId sig = getUnqualifiedType(signature);
    const auto search = [&](const TypeDescriptor& desc) -> std::optional<std::size_t> {
        const auto it = desc.methods.find(key);
        if (it == desc.methods.end()) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < it->second.overloads.size(); ++i) {
            if (m_identity.compare(it->second.overloads[i].signature, binders, sig, binders, IdentityScope::kOverload) == SignatureRelation::kEquivalent) {
                return i;
            }
        }
        return std::nullopt;
    };
    if (const TypeDescriptor* desc = m_store.descriptorOf(canonical); desc != nullptr) {
        if (auto found = search(*desc); found.has_value()) {
            return found;
        }
    }
    if (const auto bit = m_builtinMethods.find(canonical); bit != m_builtinMethods.end()) {
        return search(bit->second);
    }
    return std::nullopt;
}

std::optional<CallableSignature> MethodTable::ownMethodOverload(TypeId type, MethodKey key, std::size_t index) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const auto pick = [&](const TypeDescriptor& desc) -> std::optional<CallableSignature> {
        const auto it = desc.methods.find(key);
        if (it == desc.methods.end() || index >= it->second.overloads.size()) {
            return std::nullopt;
        }
        return it->second.overloads[index];
    };
    if (const TypeDescriptor* desc = m_store.descriptorOf(canonical); desc != nullptr) {
        if (auto found = pick(*desc); found.has_value()) {
            return found;
        }
    }
    if (const auto bit = m_builtinMethods.find(canonical); bit != m_builtinMethods.end()) {
        return pick(bit->second);
    }
    return std::nullopt;
}

void MethodTable::completeMethodOverload(TypeId type, MethodKey key, std::size_t index, CallableParamInfo params, DeclId decl, Visibility access,
                                         bool isVirtual) {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const auto complete = [&](TypeDescriptor& desc) -> bool {
        const auto it = desc.methods.find(key);
        if (it == desc.methods.end() || index >= it->second.overloads.size()) {
            return false;
        }
        CallableSignature& entry = it->second.overloads[index];
        entry.params = std::move(params);
        entry.decl = decl;
        entry.access = access;
        entry.isVirtual = isVirtual;
        return true;
    };
    if (TypeDescriptor* desc = m_store.writableDescriptor(canonical); desc != nullptr && complete(*desc)) {
        return;
    }
    if (const auto bit = m_builtinMethods.find(canonical); bit != m_builtinMethods.end()) {
        if (complete(bit->second)) {
            return;
        }
    }
    FAULT("completeMethodOverload: method overload {}#{} is not registered on type", std::string(key.name), index);
}

bool MethodTable::hasOwnMemberName(TypeId type, std::string_view trustSpelling) const {
    return hasOwnMemberName(type, methodKeyFromSpelling(trustSpelling));
}

bool MethodTable::hasOwnMemberName(TypeId type, MethodKey key) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const TypeDescriptor* desc = m_store.descriptorOf(canonical);
    if (desc == nullptr) {
        return false;
    }
    if (descriptorHasMemberName(*desc, key)) {
        return true;
    }
    if (const auto it = m_builtinMethods.find(canonical); it != m_builtinMethods.end()) {
        return descriptorHasMemberName(it->second, key);
    }
    return false;
}

std::vector<TypeId> MethodTable::findStaticMethod(TypeId type, std::string_view name) const {
    // Единый поиск статического члена — `findStaticMethodInfo`; здесь только проекция сигнатур.
    const std::optional<MethodRef> info = findStaticMethodInfo(type, name);
    if (!info) {
        return {};
    }
    std::vector<TypeId> out;
    out.reserve(info->entries.size());
    for (const CallableSignature& entry : info->entries) {
        out.push_back(entry.signature);
    }
    return out;
}

std::optional<MethodRef> MethodTable::findStaticMethodInfo(TypeId type, std::string_view name) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    const auto findIn = [&](const TypeDescriptor& desc) -> std::optional<MethodRef> {
        for (const auto& [k, info] : desc.methods) {
            if (!k.isStatic) {
                continue;
            }
            if (utils::shortNameOf(k.name) == name && !info.overloads.empty()) {
                return MethodRef{k, canonical, info.overloads, info.isNative};
            }
        }
        return std::nullopt;
    };
    if (const TypeDescriptor* desc = m_store.descriptorOf(canonical); desc != nullptr) {
        if (auto found = findIn(*desc)) {
            return found;
        }
    }
    if (const auto it = m_builtinMethods.find(canonical); it != m_builtinMethods.end()) {
        if (auto found = findIn(it->second)) {
            return found;
        }
    }
    // Статические члены инстанса встроенного шаблона/контейнера объявлены у абстрактного владельца
    // (`:Str`, `:Vector`, …): собственный дескриптор + builtin-overlay владельца.
    const TypeId owner = memberOwnerBuiltinOf(m_store, canonical);
    if (owner != INVALID_TYPE_ID && owner != canonical) {
        if (const TypeDescriptor* desc = m_store.descriptorOf(owner); desc != nullptr) {
            if (auto found = findIn(*desc)) {
                return found;
            }
        }
        if (const auto it = m_builtinMethods.find(owner); it != m_builtinMethods.end()) {
            if (auto found = findIn(it->second)) {
                return found;
            }
        }
    }
    return std::nullopt;
}

} // namespace trust
