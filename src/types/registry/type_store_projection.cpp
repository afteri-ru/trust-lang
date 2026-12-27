// Зона хранения: ПРОЕКЦИИ дескриптора — source range, record-поля/базы, namespace/module,
// routing-предикаты и identity-сравнение. Читают дескрипторы, состояния не меняют.
#include "types/registry/type_store.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/type/data_record_access.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include "types/type_system.hpp" // TypeIdentityScope (единственное определение отношения)
#include "types/names/type_names.hpp"

#include <algorithm>

namespace trust {

MapperRange TypeStore::getTypeSourceRange(TypeId id) const {
    if (const TypeDescriptor* desc = descriptorOf(id)) {
        return desc->sourceRange;
    }
    return {};
}

DeclId TypeStore::typeDeclarationId(TypeId id) const noexcept {
    if (const TypeDescriptor* desc = descriptorOf(id)) {
        return desc->typeDeclaration;
    }
    return DeclId{};
}

std::string_view TypeStore::nameOf(TypeId id) const noexcept {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? std::string_view(desc->name) : std::string_view{};
}

const std::map<MethodKey, MethodInfo>* TypeStore::methodsOf(TypeId id) const noexcept {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? &desc->methods : nullptr;
}

const std::map<std::string, MethodKey>* TypeStore::methodAliasesOf(TypeId id) const noexcept {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? &desc->methodAliases : nullptr;
}

TypeId TypeStore::declaredMemberTypeOf(TypeId owner, std::string_view name) const noexcept {
    const TypeId canonical = desugaredTypeId(owner);
    if (const TypeDescriptor* desc = descriptorOf(canonical)) {
        const auto it = desc->memberTypes.find(std::string(name));
        if (it != desc->memberTypes.end()) {
            return it->second;
        }
    }
    // Член-типы ВСТРОЕННЫХ типов живут в overlay (дескриптор ядра иммутабелен) — читаются тем же
    // аксессором, что и член-типы пользовательских типов (единый путь, [fact.owner]/[fact.single-derivation]).
    const auto overlayLookup = [this, name](TypeId ownerId) -> TypeId {
        const auto overlay = m_builtinMemberTypes.find(ownerId);
        if (overlay == m_builtinMemberTypes.end()) {
            return INVALID_TYPE_ID;
        }
        const auto it = overlay->second.find(std::string(name));
        return it != overlay->second.end() ? it->second : INVALID_TYPE_ID;
    };
    if (const TypeId found = overlayLookup(canonical); found != INVALID_TYPE_ID) {
        return found;
    }
    // Встроенный шаблон-инстанс: член-типы объявлены на ЕДИНОМ владельце членов (абстрактный builtin
    // структурного контейнера ЛИБО маркер generic native-шаблона, напр. `Optional.value_type`).
    const TypeId memberOwner = memberOwnerBuiltinOf(*this, canonical);
    if (memberOwner != INVALID_TYPE_ID && memberOwner != canonical) {
        return overlayLookup(memberOwner);
    }
    return INVALID_TYPE_ID;
}

std::vector<std::string> TypeStore::memberTypeNamesOf(TypeId owner) const {
    std::vector<std::string> names;
    const TypeId canonical = desugaredTypeId(owner);
    const auto pushUnique = [&names](const std::string& name) {
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    };
    if (const TypeDescriptor* desc = descriptorOf(canonical)) {
        names.reserve(desc->memberTypes.size());
        for (const auto& [name, type] : desc->memberTypes) {
            names.push_back(name);
        }
    }
    if (const auto overlay = m_builtinMemberTypes.find(canonical); overlay != m_builtinMemberTypes.end()) {
        for (const auto& [name, type] : overlay->second) {
            pushUnique(name);
        }
    }
    // Встроенный шаблон-инстанс: имена член-типов — с ЕДИНОГО владельца членов (см. declaredMemberTypeOf).
    const TypeId memberOwner = memberOwnerBuiltinOf(*this, canonical);
    if (memberOwner != INVALID_TYPE_ID && memberOwner != canonical) {
        if (const auto overlay = m_builtinMemberTypes.find(memberOwner); overlay != m_builtinMemberTypes.end()) {
            for (const auto& [name, type] : overlay->second) {
                pushUnique(name);
            }
        }
    }
    return names;
}

TypeId TypeStore::baseTypeOf(TypeId id) const noexcept {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? desc->baseType : INVALID_TYPE_ID;
}

const std::vector<TupleElementData>* TypeStore::fieldsOf(TypeId id) const noexcept {
    const RecordTypeData* data = getTypeDataAs<RecordTypeData>(desugaredTypeId(id));
    return data != nullptr ? &RecordTypeAccess::fieldsOf(*data) : nullptr;
}

std::optional<TypeStore::RecordInstanceView> TypeStore::instanceOf(TypeId id) const noexcept {
    const RecordTypeData* data = getTypeDataAs<RecordTypeData>(desugaredTypeId(id));
    if (data == nullptr || RecordTypeAccess::templateOf(*data) == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    return RecordInstanceView{RecordTypeAccess::templateOf(*data), RecordTypeAccess::templateArgsOf(*data)};
}

const std::vector<BaseClass>& TypeStore::basesOf(TypeId id) const noexcept {
    static const std::vector<BaseClass> kEmpty;
    if (const TypeDescriptor* desc = descriptorOf(desugaredTypeId(id))) {
        return desc->baseClasses;
    }
    return kEmpty;
}

QualType TypeStore::findField(TypeId type, std::string_view name) const noexcept {
    const auto found = findFieldAccess(type, name);
    return found ? found->type : QualType{};
}

std::optional<TypeStore::FieldAccessInfo> TypeStore::findFieldAccess(TypeId type, std::string_view name) const noexcept {
    const TypeId canonical = desugaredTypeId(type);
    if (const std::vector<TupleElementData>* fields = fieldsOf(canonical)) {
        for (const auto& f : *fields) {
            if (f.name == name) {
                return FieldAccessInfo{canonical, f.type, f.access, f.declId};
            }
        }
    }
    // Наследование: поле может быть унаследовано от базового класса (обход с защитой от циклов).
    for (const BaseClass& base : basesOf(canonical)) {
        const TypeId bc = desugaredTypeId(base.type);
        if (bc == canonical) {
            continue;
        }
        if (auto found = findFieldAccess(bc, name)) {
            return found;
        }
    }
    return std::nullopt;
}
DefaultConstructibility TypeStore::defaultConstructibilityOf(TypeId id) const noexcept {
    if (id == INVALID_TYPE_ID) {
        return DefaultConstructibility::Unknown;
    }
    const TypeDescriptor* desc = descriptorOf(desugaredTypeId(id));
    return desc != nullptr ? desc->defaultConstructibility : DefaultConstructibility::Unknown;
}

bool TypeStore::isFinalType(TypeId id) const noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeDescriptor* desc = descriptorOf(desugaredTypeId(id));
    return desc != nullptr && desc->isFinal;
}

std::string_view TypeStore::namespacePath(TypeId id) const {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? std::string_view(desc->namespacePath) : std::string_view{};
}

const std::vector<TypeScopeRole>& TypeStore::scopeRoles(TypeId id) const {
    static const std::vector<TypeScopeRole> kEmpty;
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? desc->scopeRoles : kEmpty;
}

ModuleIndex TypeStore::moduleOf(TypeId id) const {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr ? desc->module : ModuleIndex::invalid();
}

bool TypeStore::isFilePrivate(TypeId id) const {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr && desc->filePrivate;
}

bool TypeStore::isProtected(TypeId id) const {
    const TypeDescriptor* desc = descriptorOf(id);
    return desc != nullptr && desc->protectedVisibility;
}

bool TypeStore::isUserDefinedType(TypeId id) const noexcept {
    // Пользовательский тип = зарегистрирован позже машинных (registry_index > builtinCount).
    // INVALID (index==0) пользовательским не считается.
    const uint32_t idx = getRegistryIndex(id);
    const uint32_t builtins = static_cast<uint32_t>(builtinCount());
    return idx != 0 && idx > builtins;
}

bool TypeStore::isBuiltinType(TypeId id) const noexcept {
    // Предварительное объявление: слот встроенного ядра. Реализация может отсутствовать.
    const uint32_t idx = getRegistryIndex(id);
    return idx != 0 && idx <= static_cast<uint32_t>(builtinCount());
}

bool TypeStore::typesEqual(TypeId a, TypeId b) const {
    if (a == b) {
        return true;
    }
    const TypeKind ka = getTypeKind(a);
    const TypeKind kb = getTypeKind(b);
    // Fast-path (признак наличия атрибутов, kHasAttrsFlag): если ни у одного типа флага нет,
    // они различны и сравнивать их достаточно по TypeId — без обращения к реестру.
    if (!hasAttrsFlag(ka) && !hasAttrsFlag(kb)) {
        return false;
    }
    // Тип несёт атрибуты (или оба): полное сравнение через реестр. Каноника берётся из ЕДИНОЙ
    // точки отношений identity (identityOf), а не через прямой вызов desugaredTypeId.
    if (identityOf(a, TypeIdentityScope::kCanonical) != identityOf(b, TypeIdentityScope::kCanonical)) {
        return false;
    }
    const TypeDescriptor* da = descriptorOf(a);
    const TypeDescriptor* db = descriptorOf(b);
    if (!da || !db) {
        return false;
    }
    if (ka != kb) {
        return false;
    }
    return da->attrs == db->attrs;
}

QualType TypeStore::getPointeeType(QualType state) const noexcept {
    const TypeId refId = state.getTypeId();
    // Квалификаторы ЦЕЛИ: inferred-вход сохраняется; константность цели решает ЕДИНЫЙ предикат
    // isConstView (top-level const умного вида — константность ПРИВЯЗКИ, не цели; REFType.md §15.3).
    QualType pointee = QualType::fromTypeId(getPointeeType(refId));
    if (state.isInferred()) {
        pointee = pointee.withInferred();
    }
    if (isConstView(state)) {
        pointee = pointee.withConst();
    }
    return pointee;
}

std::optional<QualType> TypeStore::pointeeOf(QualType state) const noexcept {
    if (!state.isValid()) {
        return std::nullopt;
    }
    const std::optional<RefType> kind = typeRefOf(state.getTypeId());
    if (!kind.has_value() || *kind == RefType::kMptr) {
        return std::nullopt; // не ссылка / указатель на член — pointee-цели нет
    }
    return getPointeeType(state);
}

} // namespace trust
