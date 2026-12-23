#include "types/registry/callable_registry.hpp"

#include "utils/error.hpp"

#include <utility>
#include <variant>

namespace trust {

CallableId CallableRegistry::add(CallableOverload record) {
    EXPECT(record.decl.isValid() && "CallableRegistry::add: callable identity (DeclId) is required ([call.single-entity-and-axes])");
    const CallableId id = record.decl;
    // Идентичность — ключ единственной записи ([call.single-entity-and-axes]/[fact.owner]): повторное добавление — дефект владельца
    // (изменение записи идёт через update/replace), а не тихая перезапись.
    EXPECT(!m_records.contains(id) && "CallableRegistry::add: callable identity is already registered");
    m_records.emplace(id, Record{std::move(record)});
    return id;
}

void CallableRegistry::ensureOverload(CallableOverload record) {
    EXPECT(record.decl.isValid() && "CallableRegistry::ensureOverload: callable identity (DeclId) is required ([call.single-entity-and-axes])");
    const CallableId id = record.decl;
    const auto it = m_records.find(id);
    if (it != m_records.end()) {
        if (const CallableOverload* existing = std::get_if<CallableOverload>(&it->second)) {
            EXPECT(existing->signature == record.signature && "CallableRegistry::ensureOverload: synthetic overload signature mismatch");
            EXPECT(existing->signatureDependent == record.signatureDependent && "CallableRegistry::ensureOverload: synthetic overload signature kind mismatch");
            EXPECT(existing->argumentLowering == record.argumentLowering && "CallableRegistry::ensureOverload: synthetic overload argument lowering mismatch");
            return;
        }
        FAULT("CallableRegistry::ensureOverload: synthetic DeclId collides with a builtin operation (id={})", id.value());
    }
    m_records.emplace(id, Record{std::move(record)});
}

void CallableRegistry::addBuiltin(BuiltinOp record) {
    EXPECT(record.decl.isValid() && "CallableRegistry::addBuiltin: callable identity (DeclId) is required ([call.single-entity-and-axes])");
    const CallableId id = record.decl;
    const auto it = m_records.find(id);
    if (it != m_records.end()) {
        // Коллизия синтетического DeclId: два разных дискриминатора дали один id — молчаливое
        // слияние операций запрещено ([call.single-entity-and-axes]/[identity.declaration-determinism]). Повтор той же операции идемпотентен.
        const BuiltinOp* existing = std::get_if<BuiltinOp>(&it->second);
        if (existing != nullptr && existing->operation == record.operation) {
            return;
        }
        FAULT("CallableRegistry::addBuiltin: synthetic DeclId collision (id={}, existing={}, incoming={})", id.value(),
              existing != nullptr ? static_cast<unsigned>(existing->kind()) : 255u, static_cast<unsigned>(record.kind()));
    }
    m_records.emplace(id, Record{std::move(record)});
}

CallableId CallableRegistry::replace(CallableId oldId, CallableOverload record) {
    EXPECT(record.decl.isValid() && "CallableRegistry::replace: callable identity (DeclId) is required ([call.single-entity-and-axes])");
    const CallableId newId = record.decl;
    if (oldId != newId) {
        m_records.erase(oldId);
        EXPECT(!m_records.contains(newId) && "CallableRegistry::replace: target identity is already registered");
    }
    const auto it = m_records.find(newId);
    if (it != m_records.end()) {
        EXPECT(std::holds_alternative<CallableOverload>(it->second) && "CallableRegistry::replace: target identity is a builtin operation");
        it->second = Record{std::move(record)};
    } else {
        m_records.emplace(newId, Record{std::move(record)});
    }
    return newId;
}

void CallableRegistry::update(CallableOverload record) {
    EXPECT(record.decl.isValid() && "CallableRegistry::update: callable identity (DeclId) is required ([call.single-entity-and-axes])");
    const auto it = m_records.find(record.decl);
    EXPECT(it != m_records.end() && "CallableRegistry::update: callable is not registered");
    if (it != m_records.end()) {
        EXPECT(std::holds_alternative<CallableOverload>(it->second) && "CallableRegistry::update: builtin operation is not an updatable overload");
        if (std::holds_alternative<CallableOverload>(it->second)) {
            it->second = Record{std::move(record)};
        }
    }
}

void CallableRegistry::erase(CallableId id) noexcept {
    m_records.erase(id);
}

bool CallableRegistry::contains(CallableId id) const noexcept {
    return id.isValid() && m_records.contains(id);
}

bool CallableRegistry::containsOverload(CallableId id) const noexcept {
    if (!id.isValid()) {
        return false;
    }
    const auto it = m_records.find(id);
    return it != m_records.end() && std::holds_alternative<CallableOverload>(it->second);
}

const CallableOverload* CallableRegistry::find(CallableId id) const noexcept {
    if (!id.isValid()) {
        return nullptr;
    }
    const auto it = m_records.find(id);
    if (it == m_records.end()) {
        return nullptr;
    }
    return std::get_if<CallableOverload>(&it->second);
}

const CallableOverload& CallableRegistry::get(CallableId id) const {
    const CallableOverload* record = find(id);
    EXPECT(record != nullptr && "CallableRegistry::get: declared overload identity is not registered");
    return *record;
}

const BuiltinOp* CallableRegistry::builtinOpOf(CallableId id) const noexcept {
    if (!id.isValid()) {
        return nullptr;
    }
    const auto it = m_records.find(id);
    if (it == m_records.end()) {
        return nullptr;
    }
    return std::get_if<BuiltinOp>(&it->second);
}

ArgumentLowering CallableRegistry::argumentLoweringOf(CallableId id) const {
    if (!id.isValid()) {
        return ArgumentLowering::kDeclared;
    }
    const auto it = m_records.find(id);
    EXPECT(it != m_records.end() && "CallableRegistry::argumentLoweringOf: valid callable identity is not registered ([call.single-entity-and-axes])");
    if (const CallableOverload* overload = std::get_if<CallableOverload>(&it->second)) {
        return overload->argumentLowering;
    }
    return std::get<BuiltinOp>(it->second).argumentLowering;
}

const CallableRegistry::Record* CallableRegistry::recordOf(CallableId id) const noexcept {
    if (!id.isValid()) {
        return nullptr;
    }
    const auto it = m_records.find(id);
    return it == m_records.end() ? nullptr : &it->second;
}

void CallableRegistry::setNamespacePathIfEmpty(CallableId id, std::string_view path) {
    auto it = m_records.find(id);
    CallableOverload* overload = it != m_records.end() ? std::get_if<CallableOverload>(&it->second) : nullptr;
    EXPECT(overload != nullptr && "CallableRegistry::setNamespacePathIfEmpty: callable is not registered");
    if (overload != nullptr && overload->namespacePath.empty()) {
        overload->namespacePath = std::string(path);
    }
}

std::vector<CallableOverload> CallableRegistry::project(std::span<const CallableId> ids) const {
    std::vector<CallableOverload> out;
    out.reserve(ids.size());
    for (const CallableId id : ids) {
        out.push_back(get(id));
    }
    return out;
}

void CallableRegistry::resetFrom(const CallableRegistry& source) {
    m_records = source.m_records;
}

void CallableRegistry::clear() noexcept {
    m_records.clear();
}

} // namespace trust
