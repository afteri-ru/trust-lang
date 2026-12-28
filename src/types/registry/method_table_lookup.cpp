// Зона методов: ПОИСК метода по имени (собственный дескриптор, базы, абстрактные контейнеры).
#include "types/registry/method_table.hpp"

#include "types/func/fn_identity.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/registry/type_store.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace trust {

// Метод по структурному ключу дескриптора (nullptr-эквивалент — ключа нет/набор пуст).
// `entries` — value-проекция записей реестра с эффективными сигнатурами для `objectType`.
std::optional<MethodRef> MethodTable::methodRefByKey(const TypeDescriptor& desc, const MethodKey& key, TypeId objectType) const {
    const auto it = desc.methods.find(key);
    if (it == desc.methods.end() || it->second.overloads.empty()) {
        return std::nullopt;
    }
    return MethodRef{key, INVALID_TYPE_ID, projectOverloadsFor(objectType, it->second.overloads), it->second.isNative};
}

// Поиск метода в одном дескрипторе: алиас (имя → ключ цели) или метод с совпадающим именем
// (предпочтительно с точным совпадением константности запроса, иначе первый).
std::optional<MethodRef> MethodTable::findMethodInDescriptor(const TypeDescriptor& desc, const MethodKey& want, TypeId objectType) const {
    if (auto it = desc.methodAliases.find(want.name); it != desc.methodAliases.end()) {
        if (auto r = methodRefByKey(desc, it->second, objectType)) {
            return r;
        }
    }
    std::optional<MethodRef> pref;
    for (const auto& [key, entry] : desc.methods) {
        (void)entry;
        if (key.name != want.name) {
            continue;
        }
        if (key.isConst == want.isConst) {
            return methodRefByKey(desc, key, objectType);
        }
        if (!pref) {
            pref = methodRefByKey(desc, key, objectType);
        }
    }
    return pref;
}

// Копирует в `keys` ключи методов дескриптора; `includeAliases` — добавляет имена алиасов
// (ключ цели с подменённым именем): автодополнение показывает доверенное имя алиаса.
static void appendDescriptorMethodKeys(const TypeDescriptor& desc, bool includeAliases, std::vector<MethodKey>& keys) {
    const auto push = [&](const MethodKey& key) {
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
            keys.push_back(key);
        }
    };
    for (const auto& [key, info] : desc.methods) {
        (void)info;
        push(key);
    }
    if (!includeAliases) {
        return;
    }
    for (const auto& [alias, target] : desc.methodAliases) {
        MethodKey key = target;
        key.name = alias;
        push(key);
    }
}

std::optional<MethodRef> MethodTable::findMethodInfo(TypeId type, std::string_view trustSpelling) const {
    return findMethodInfo(type, methodKeyFromSpelling(trustSpelling));
}

std::optional<MethodRef> MethodTable::findMethodInfo(TypeId type, MethodKey want) const {
    const TypeId canonical = m_store.desugaredTypeId(type);
    if (want.name.empty()) {
        return std::nullopt;
    }
    // Handle-API ссылочных видов (`shared`/`weak`): методы принадлежат builtin-маркеру вида;
    // члены pointee на самой ссылке недоступны (нужно явное разыменование `*`/`**`).
    if (const std::optional<RefType> rk = typeRefOf(canonical); rk == RefType::kShared || rk == RefType::kWeak) {
        const TypeId owner = memberOwnerBuiltinOf(m_store, canonical);
        if (owner == INVALID_TYPE_ID) {
            return std::nullopt;
        }
        if (const TypeDescriptor* desc = m_store.descriptorOf(owner)) {
            if (auto r = findMethodInDescriptor(*desc, want, owner)) {
                return r;
            }
        }
        if (auto r = findInBuiltinMethods(owner, want)) {
            return r;
        }
        return std::nullopt;
    }
    // Методы, объявленные `.src`-реализацией встроенного типа (`=`-тело), живут в per-instance
    // overlay MethodTable (собственный дескриптор builtin иммутабелен).
    // Собственный дескриптор типа + базовые классы (наследование Record-типов): метод может быть
    // унаследован. Обход с защитой от циклов (производный не должен ссылаться на себя).
    std::vector<TypeId> pending{canonical};
    std::vector<TypeId> visited;
    while (!pending.empty()) {
        const TypeId cur = pending.back();
        pending.pop_back();
        if (std::find(visited.begin(), visited.end(), cur) != visited.end()) {
            continue;
        }
        visited.push_back(cur);
        // C++-модель неявной инстанциации: первый доступ к члену record-специализации (в т.ч.
        // базовой/унаследованной) материализует её методы из шаблона; повторный — no-op (мемо).
        if (m_materializer != nullptr) {
            m_materializer->materializeRecordInstanceMembers(cur);
        }
        if (const TypeDescriptor* desc = m_store.descriptorOf(cur)) {
            if (auto r = findMethodInDescriptor(*desc, want, cur)) {
                r->owner = cur; // объявивший тип: неявный object-параметр имеет этот тип
                return r;
            }
            for (const BaseClass& b : desc->baseClasses) {
                const TypeId bc = m_store.desugaredTypeId(b.type);
                if (bc != cur) {
                    pending.push_back(bc);
                }
            }
        }
        if (auto r = findInBuiltinMethods(cur, want)) {
            return r;
        }
    }
    // Единый владелец членов инстанса встроенного шаблона ([fact.owner]/[fact.single-derivation]): абстрактный builtin структурного
    // контейнера (`abstractBuiltinOfType`: Array/Vector/Range/Tensor/строка) ЛИБО маркер generic
    // native-шаблона (`templateOf`: Optional/Pair/…). Методы объявлены ОДИН раз на этом владельце
    // (дескриптор) или в его builtin-overlay (`.src`-реализация `=`). ОДИН путь вместо прежних
    // веток String/Range/Array/Tensor/native-template.
    const TypeId owner = memberOwnerBuiltinOf(m_store, canonical);
    if (owner != INVALID_TYPE_ID && owner != canonical) {
        if (const TypeDescriptor* desc = m_store.descriptorOf(owner)) {
            if (auto r = findMethodInDescriptor(*desc, want, owner)) {
                r->owner = owner; // владелец — абстрактный builtin (неявный объект-параметр имеет его тип)
                return r;
            }
        }
        if (auto r = findInBuiltinMethods(owner, want)) {
            return r;
        }
    }
    return std::nullopt;
}

std::optional<MethodRef> MethodTable::findInBuiltinMethods(TypeId builtinId, const MethodKey& want) const {
    const auto it = m_builtinMethods.find(builtinId);
    if (it == m_builtinMethods.end()) {
        return std::nullopt;
    }
    auto found = findMethodInDescriptor(it->second, want, builtinId);
    if (found) {
        found->owner = builtinId;
    }
    return found;
}

std::vector<MethodKey> MethodTable::methodKeysOf(TypeId type) const {
    return collectMemberKeys(type, /*includeAliases=*/false);
}

std::vector<MethodKey> MethodTable::memberKeysOf(TypeId type) const {
    return collectMemberKeys(type, /*includeAliases=*/true);
}

std::vector<MethodKey> MethodTable::collectMemberKeys(TypeId type, bool includeAliases) const {
    std::vector<MethodKey> keys;
    const TypeId canonical = m_store.desugaredTypeId(type);
    if (canonical == INVALID_TYPE_ID) {
        return keys;
    }
    if (const std::optional<RefType> rk = typeRefOf(canonical); rk == RefType::kShared || rk == RefType::kWeak) {
        const TypeId owner = memberOwnerBuiltinOf(m_store, canonical);
        if (owner == INVALID_TYPE_ID) {
            return keys;
        }
        if (const TypeDescriptor* desc = m_store.descriptorOf(owner)) {
            appendDescriptorMethodKeys(*desc, includeAliases, keys);
        }
        if (const auto it = m_builtinMethods.find(owner); it != m_builtinMethods.end()) {
            appendDescriptorMethodKeys(it->second, includeAliases, keys);
        }
        return keys;
    }
    // Собственный дескриптор + overlay встроенных + базовые классы (как findMethodInfo).
    // Защита от циклов наследования.
    std::vector<TypeId> pending{canonical};
    std::vector<TypeId> visited;
    while (!pending.empty()) {
        const TypeId cur = pending.back();
        pending.pop_back();
        if (std::find(visited.begin(), visited.end(), cur) != visited.end()) {
            continue;
        }
        visited.push_back(cur);
        if (m_materializer != nullptr) {
            m_materializer->materializeRecordInstanceMembers(cur);
        }
        if (const TypeDescriptor* desc = m_store.descriptorOf(cur)) {
            appendDescriptorMethodKeys(*desc, includeAliases, keys);
            for (const BaseClass& b : desc->baseClasses) {
                const TypeId bc = m_store.desugaredTypeId(b.type);
                if (bc != cur) {
                    pending.push_back(bc);
                }
            }
        }
        if (const auto it = m_builtinMethods.find(cur); it != m_builtinMethods.end()) {
            appendDescriptorMethodKeys(it->second, includeAliases, keys);
        }
    }
    // Единый владелец членов инстанса встроенного шаблона (зеркалит findMethodInfo): абстрактный
    // builtin структурного контейнера ЛИБО маркер generic native-шаблона; дескриптор + builtin-overlay.
    const TypeId owner = memberOwnerBuiltinOf(m_store, canonical);
    if (owner != INVALID_TYPE_ID && owner != canonical) {
        if (const TypeDescriptor* desc = m_store.descriptorOf(owner)) {
            appendDescriptorMethodKeys(*desc, includeAliases, keys);
        }
        if (const auto it = m_builtinMethods.find(owner); it != m_builtinMethods.end()) {
            appendDescriptorMethodKeys(it->second, includeAliases, keys);
        }
    }
    return keys;
}

} // namespace trust
