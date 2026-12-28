// Зона хранения типов: дескрипторы, registry_index, проекции identity/поля/namespace.
#include "types/registry/type_store.hpp"

#include "types/names/storage_key.hpp"
#include "types/registry/type_traits.hpp"
#include "types/type/data_record_access.hpp"
#include "utils/error.hpp"

namespace trust {

const TypeDescriptor* TypeStore::descriptorOf(TypeId id) const noexcept {
    const uint32_t idx = getRegistryIndex(id);
    if (idx == 0) {
        return nullptr;
    }
    const std::size_t builtins = builtinCount();
    if (idx <= builtins) {
        return &m_builtin->descriptors[idx - 1];
    }
    const std::size_t u = static_cast<std::size_t>(idx) - 1 - builtins;
    return (u < m_descriptors.size()) ? &m_descriptors[u] : nullptr;
}

TypeDescriptor* TypeStore::writableDescriptor(TypeId id) noexcept {
    const uint32_t idx = getRegistryIndex(id);
    const std::size_t builtins = builtinCount();
    if (idx == 0 || idx <= builtins) {
        return nullptr; // встроенный — иммутабелен
    }
    const std::size_t u = static_cast<std::size_t>(idx) - 1 - builtins;
    return (u < m_descriptors.size()) ? &m_descriptors[u] : nullptr;
}

uint32_t TypeStore::allocateTypeIndex() const {
    const std::size_t next = builtinCount() + m_descriptors.size() + 1;
    EXPECT(next <= kMaxTypeIndex && "TypeStore: registry_index overflow (see kTypeIndexBits)");
    return static_cast<uint32_t>(next);
}

TypeId TypeStore::push(TypeKind kind, TypeDescriptor desc) {
    const TypeId id = makeTypeId(kind, allocateTypeIndex());
    m_descriptors.push_back(std::move(desc));
    return id;
}

TypeId TypeStore::push(TypeKind kind, TypeDescriptor desc, const StorageKey& key) {
    const TypeId id = makeTypeId(kind, allocateTypeIndex());
    m_descriptors.push_back(std::move(desc));
    applyTypeStorageProjection(m_descriptors.back(), key);
    return id;
}

const std::optional<TypeData>& TypeStore::getTypeData(TypeId id) const noexcept {
    static const std::optional<TypeData> kEmpty;
    if (const TypeDescriptor* desc = descriptorOf(id)) {
        return desc->data;
    }
    return kEmpty;
}

bool TypeStore::updateRecordFieldType(TypeId id, DeclId fieldDeclId, QualType type) noexcept {
    TypeDescriptor* desc = writableDescriptor(desugaredTypeId(id));
    if (desc == nullptr || !desc->data.has_value()) {
        return false;
    }
    auto* record = std::get_if<RecordTypeData>(&*desc->data);
    if (record == nullptr) {
        return false;
    }
    for (TupleElementData& field : RecordTypeAccess::fieldsOf(*record)) {
        if (field.declId == fieldDeclId) {
            field.type = type;
            return true;
        }
    }
    return false;
}

bool TypeStore::isTypeDataKind(TypeId id, TypeDataKind kind) const noexcept {
    INVARIANT_TERMINATE("type.dataKind.known", isValidTypeDataKind(kind));
    const auto& data = getTypeData(id);
    // O(1): значение TypeDataKind — индекс альтернативы в std::variant TypeData
    // (инвариант закреплён static_assert в types/registry/type_traits.hpp).
    return data && data->index() == static_cast<std::size_t>(kind);
}

bool TypeStore::isCompleteType(TypeId id) const noexcept {
    return getTypeData(id).has_value();
}

bool TypeStore::isForwardDecl(TypeId id) const noexcept {
    return !getTypeData(id).has_value();
}

TypeId TypeStore::semanticTypeId(TypeId id) const noexcept {
    const TypeId s = getUnqualifiedType(id);
    // Встроенные типы и встроенные алиасы — representation: идентичность == реализация
    // (Integer -> Int64, String -> std::string, ...). Пользовательские алиасы номинальны.
    return isBuiltinType(s) ? desugaredTypeId(s) : s;
}

TypeId TypeStore::desugaredTypeId(TypeId id) const noexcept {
    // Структурная идентичность: снимаем ВСЕ поведенческие флаги (kQualifierMask) через единый
    // слой (getUnqualifiedType) — они не часть ключа интернирования.
    id = getUnqualifiedType(id);
    const TypeDescriptor* desc = descriptorOf(id);
    if (desc != nullptr && desc->baseType != INVALID_TYPE_ID) {
        // Инвариант registerType: алиас всегда имеет заполненный canonicalType (корень baseType-цепочки).
        INVARIANT_TERMINATE("type.alias.canonical_missing", desc->canonicalType != INVALID_TYPE_ID);
        // Низкоуровневый const (`const Alias`) переносится на КАНОНИЧЕСКИЙ тип: иначе десугаринг
        // алиаса терял бы identity `const T` (аргумент шаблона `std::pair<const T, U>`).
        return isLowConstValueType(id) ? withLowConst(desc->canonicalType) : desc->canonicalType;
    }
    return id; // non-alias: preserve the exact kind (fast-path RefType bits included)
}

TypeId TypeStore::identityOf(TypeId id, TypeIdentityScope scope) const {
    switch (scope) {
    case TypeIdentityScope::kStructural:
        return getUnqualifiedType(id);
    case TypeIdentityScope::kSemantic:
        return semanticTypeId(id);
    case TypeIdentityScope::kCanonical:
        return desugaredTypeId(id);
    }
    FAULT("identityOf: unknown TypeIdentityScope value {}", static_cast<int>(scope));
}

TypeId TypeStore::getBaseType(TypeId id) const noexcept {
    if (const TypeDescriptor* desc = descriptorOf(id)) {
        return desc->baseType;
    }
    return INVALID_TYPE_ID;
}

TypeId TypeStore::baseIdentityOf(TypeId id) const noexcept {
    const TypeId structural = getUnqualifiedType(id);
    // Составной RefTypeData-узел — своя identity (его pointee — отдельный ребёнок), биты не снимаем.
    if (getTypeDataAs<RefTypeData>(structural) == nullptr && typeRefOf(structural).has_value()) {
        // Низкоуровневый const pointee — часть identity САМОГО узла ссылки; в базовую identity
        // не переносится (иначе бит «утёк» бы на не-ссылочный тип).
        const TypeKind kind = clearPointeeConstFlag(withRefType(getTypeKind(structural), std::nullopt));
        return QualType::fromTypeId(structural).withKind(kind).getTypeId();
    }
    return structural;
}

TypeId TypeStore::getPointeeType(TypeId id) const noexcept {
    const TypeId structural = getUnqualifiedType(id);
    // Структурный ссылочный узел: pointee — ребёнок узла.
    if (const auto* rd = getTypeDataAs<RefTypeData>(structural)) {
        return rd->pointeeType;
    }
    // Fast-path бит ссылки: pointee — identity без ref-битов; прочее (не ссылка) — сам тип.
    return baseIdentityOf(structural);
}

const std::vector<TypeId>* TypeStore::declaredRecordParams(TypeId id) const noexcept {
    const auto it = m_declaredRecords.find(id);
    return it == m_declaredRecords.end() ? nullptr : &it->second;
}

bool TypeStore::hasDeclaredRecord(TypeId id) const noexcept {
    return m_declaredRecords.find(id) != m_declaredRecords.end();
}

void TypeStore::setDeclaredRecord(TypeId id, std::vector<TypeId> templateParams) {
    // insert-or-assign: declareRecord создаёт пустой маркер, setRecordTemplateParams заменяет параметры.
    m_declaredRecords[id] = std::move(templateParams);
}

std::optional<std::vector<TypeId>> TypeStore::takeDeclaredRecord(TypeId id) {
    auto it = m_declaredRecords.find(id);
    if (it == m_declaredRecords.end()) {
        return std::nullopt;
    }
    std::vector<TypeId> params = std::move(it->second);
    m_declaredRecords.erase(it);
    return params;
}

void TypeStore::setNativeTemplateParams(TypeId id, std::vector<TypeId> params, std::vector<TypeId> defaults) {
    // Overlay объявленных параметров native-шаблона (ядро builtin иммутабельно; для пользовательского
    // шаблона — тоже overlay, чтобы не расширять NativeTemplateTypeData). Ключ — канонический TypeId.
    const TypeId key = desugaredTypeId(id);
    m_nativeTemplateParams[key] = std::move(params);
    m_nativeTemplateDefaults[key] = std::move(defaults);
}

const std::vector<TypeId>& TypeStore::nativeTemplateParamsOf(TypeId id) const noexcept {
    static const std::vector<TypeId> kEmpty;
    const auto it = m_nativeTemplateParams.find(desugaredTypeId(id));
    return it == m_nativeTemplateParams.end() ? kEmpty : it->second;
}

const std::vector<TypeId>& TypeStore::nativeTemplateDefaultsOf(TypeId id) const noexcept {
    static const std::vector<TypeId> kEmpty;
    const auto it = m_nativeTemplateDefaults.find(desugaredTypeId(id));
    return it == m_nativeTemplateDefaults.end() ? kEmpty : it->second;
}

std::deque<TypeDescriptor> TypeStore::takeDescriptors() {
    std::deque<TypeDescriptor> out = std::move(m_descriptors);
    m_descriptors.clear();
    return out;
}

TemplateSpecializationKind TypeStore::recordSpecializationKind(TypeId id) const noexcept {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? desc->specializationKind : TemplateSpecializationKind::kNone;
}

void TypeStore::resetToBuiltin(const BuiltinTypeCore& core) {
    m_builtin = &core;
    m_descriptors.clear();
    m_declaredRecords.clear();
    m_builtinMemberTypes.clear();
    m_staticViewTypes.clear();
    m_nativeTemplateParams.clear();
    m_nativeTemplateDefaults.clear();
}

bool TypeStore::isStaticViewType(TypeId id) const noexcept {
    return id != INVALID_TYPE_ID && m_staticViewTypes.contains(desugaredTypeId(id));
}

void TypeStore::markStaticViewType(TypeId id) {
    EXPECT(id != INVALID_TYPE_ID && "markStaticViewType: invalid type id");
    m_staticViewTypes.insert(desugaredTypeId(id));
}

void TypeStore::addBuiltinMemberType(TypeId owner, std::string name, TypeId declaredType) {
    // Член-тип ВСТРОЕННОГО типа: дескриптор ядра иммутабелен, поэтому хранилище — per-instance overlay
    // (симметрично overlay методов builtin). ЕДИНСТВЕННЫЙ писатель overlay.
    const TypeId canonical = desugaredTypeId(owner);
    EXPECT(isBuiltinType(canonical) && "addBuiltinMemberType: owner must be a built-in type");
    EXPECT(!name.empty() && "addBuiltinMemberType: empty member type name");
    EXPECT(declaredType != INVALID_TYPE_ID && "addBuiltinMemberType: declared member type is unresolved");
    m_builtinMemberTypes[canonical][std::move(name)] = declaredType;
}

} // namespace trust
