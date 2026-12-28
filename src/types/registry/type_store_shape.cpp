// Зона хранения: СТРУКТУРНЫЕ ВИДЫ типа (Range/Array/Tensor/native/template/pack/access/deleter).
// Единственное место, читающее дескрипторы видов; состояния не меняет.
#include "types/registry/type_store.hpp"

#include "types/access_policy.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/type/data_record_access.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

TypeId TypeStore::builtinIdByName(std::string_view name) const noexcept {
    if (m_builtin == nullptr) {
        return INVALID_TYPE_ID;
    }
    const auto it = m_builtin->name_to_id.find(exportedKeyOf(name));
    return it != m_builtin->name_to_id.end() ? it->second : INVALID_TYPE_ID;
}

bool TypeStore::isStringType(TypeId id) const noexcept {
    // Строка — ИНСТАНС нативного шаблона `std::basic_string<Elem, Traits, Alloc>` (Group::kStrings); абстрактный маркер `std::basic_string`
    // самим строковым типом не является (templateOf==INVALID). Единый путь нативных шаблонов.
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr || td->templateOf == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId str = builtinIdByName(type::BasicString);
    return str != INVALID_TYPE_ID && desugaredTypeId(td->templateOf) == desugaredTypeId(str);
}

TypeId TypeStore::stringElementType(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr || td->templateOf == INVALID_TYPE_ID || td->args.empty()) {
        return INVALID_TYPE_ID;
    }
    const TypeId str = builtinIdByName(type::BasicString);
    if (str == INVALID_TYPE_ID || desugaredTypeId(td->templateOf) != desugaredTypeId(str)) {
        return INVALID_TYPE_ID;
    }
    return td->args.front();
}

std::uint8_t TypeStore::stringFamilyOf(TypeId id) const noexcept {
    return isStringType(id) ? typeDataOf(desugaredTypeId(id)) : 0;
}

std::uint8_t TypeStore::stringFamilyCodeOf(TypeId charType) const noexcept {
    const TypeId canonical = desugaredTypeId(charType);
    EXPECT(typeGroupOf(canonical) == Group::kChars && "stringFamilyCodeOf: element must be a character family");
    return typeDataOf(canonical);
}

bool TypeStore::isRangeType(TypeId id) const noexcept {
    // `Range<Elem>` — ИНСТАНС абстрактного native-шаблона `:Range` (единый template-путь, как `:Vector`).
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr || td->templateOf == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId range = builtinIdByName(type_category::Range);
    return range != INVALID_TYPE_ID && desugaredTypeId(td->templateOf) == desugaredTypeId(range);
}

TypeId TypeStore::rangeElementType(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    return (td != nullptr && !td->args.empty()) ? td->args.front() : INVALID_TYPE_ID;
}

bool TypeStore::isVectorType(TypeId id) const noexcept {
    // Динамический контейнер — ИНСТАНС абстрактного native-шаблона `:Vector` (единый template-путь).
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr || td->templateOf == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId vector = builtinIdByName(type::Vector);
    return vector != INVALID_TYPE_ID && desugaredTypeId(td->templateOf) == desugaredTypeId(vector);
}

bool TypeStore::isArrayType(TypeId id) const noexcept {
    // «Последовательный контейнер»: инстанс `:Array` или `:Vector` (вид различает isVectorType).
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr || td->templateOf == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId owner = desugaredTypeId(td->templateOf);
    const TypeId array = builtinIdByName(type::Array);
    const TypeId vector = builtinIdByName(type::Vector);
    return (array != INVALID_TYPE_ID && owner == desugaredTypeId(array)) || (vector != INVALID_TYPE_ID && owner == desugaredTypeId(vector));
}

TypeId TypeStore::arrayElementType(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    return (td != nullptr && !td->args.empty()) ? td->args.front() : INVALID_TYPE_ID;
}

std::vector<uint64_t> TypeStore::arrayDimensions(TypeId id) const noexcept {
    // Размерности фиксированного `:Array` — value-узлы аргументов после элемента (args[1..]).
    std::vector<uint64_t> dims;
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    if (td == nullptr) {
        return dims;
    }
    for (std::size_t i = 1; i < td->args.size(); ++i) {
        const auto* v = getTypeDataAs<TemplateValueTypeData>(desugaredTypeId(td->args[i]));
        if (v == nullptr) {
            continue;
        }
        uint64_t dim = 0;
        const std::string_view lit = v->literal;
        if (!lit.empty() && std::all_of(lit.begin(), lit.end(), [](unsigned char c) { return c >= '0' && c <= '9'; })) {
            dim = static_cast<uint64_t>(std::strtoull(std::string(lit).c_str(), nullptr, 10));
        }
        dims.push_back(dim);
    }
    return dims;
}

bool TypeStore::isTensorType(TypeId id) const noexcept {
    return getTypeDataAs<TensorTypeData>(desugaredTypeId(id)) != nullptr;
}

bool TypeStore::isSparseTensorType(TypeId id) const noexcept {
    const TypeId canonical = desugaredTypeId(id);
    return getTypeDataAs<TensorTypeData>(canonical) != nullptr && typeGroupOf(canonical) == Group::kTensors && typeDataOf(canonical) == 2;
}

TypeId TypeStore::abstractTensorOf(TypeId id) const noexcept {
    const TypeId canonical = desugaredTypeId(id);
    if (canonical == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    if (getTypeDataAs<TensorTypeData>(canonical) != nullptr) {
        return builtinIdByName(isSparseTensorType(canonical) ? type::SparseTensor : type::Tensor);
    }
    if (canonical == builtinIdByName(type::Tensor) || canonical == builtinIdByName(type::SparseTensor)) {
        return canonical;
    }
    return INVALID_TYPE_ID;
}

bool TypeStore::isTensorLike(TypeId id) const noexcept {
    return abstractTensorOf(id) != INVALID_TYPE_ID;
}

TypeId TypeStore::tensorElementType(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<TensorTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->elementType : INVALID_TYPE_ID;
}

const std::vector<uint64_t>& TypeStore::tensorDimensions(TypeId id) const noexcept {
    static const std::vector<uint64_t> kEmpty;
    const auto* td = getTypeDataAs<TensorTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->shape : kEmpty;
}

bool TypeStore::isNativeTemplateType(TypeId id) const noexcept {
    // Предикат независим от Group: «нативный шаблон» — это форма данных (абстрактный маркер либо
    // инстанциация `NativeTemplateTypeData`), а не категория значения. Группа выражает категорию
    // значения (kStrings/kContainers/…); шаблонность — ортогональный бит `kTemplateFlag`.
    return getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id)) != nullptr;
}

const std::vector<TypeId>& TypeStore::nativeTemplateArgs(TypeId id) const noexcept {
    static const std::vector<TypeId> kEmpty;
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->args : kEmpty;
}

TypeId TypeStore::nativeTemplateOwner(TypeId id) const noexcept {
    const TypeId canonical = desugaredTypeId(id);
    const auto* td = getTypeDataAs<NativeTemplateTypeData>(canonical);
    return (td != nullptr && td->templateOf != INVALID_TYPE_ID) ? desugaredTypeId(td->templateOf) : canonical;
}

bool TypeStore::isTemplateValueType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kTemplateValue;
}

std::string_view TypeStore::templateValueLiteral(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<TemplateValueTypeData>(desugaredTypeId(id));
    return td != nullptr ? std::string_view(td->literal) : std::string_view{};
}

bool TypeStore::isNativeClassType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kNativeClass;
}

TypeId TypeStore::cppFactsKeyOf(TypeId id) const noexcept {
    // Снять qualifier-биты и FAST-PATH биты вида ссылки/pointee-const: C++-имя базового типа
    // принадлежит самому типу (`shared<Int32>` как бит на Int32 → факты Int32). Структурный
    // ref-узел своих фактов не несёт — его имя строит рендерер.
    TypeId base = baseIdentityOf(id);
    // Встроенный алиас прозрачен (String→std::string): факты живут на каноническом типе.
    // Пользовательский алиас номинален: факты берутся по самому алиасу.
    base = isBuiltinType(base) ? desugaredTypeId(base) : base;
    // Инстанс нативного шаблона (`std::basic_string<Elem,Traits,Alloc>`, `std::allocator<Elem>`, `Optional<T>`, …) целевых
    // фактов не несёт: владелец факта (C++-имя/include) — абстрактный шаблон-маркер (`templateOf`).
    if (const auto* nt = getTypeDataAs<NativeTemplateTypeData>(base); nt != nullptr && nt->templateOf != INVALID_TYPE_ID) {
        return desugaredTypeId(nt->templateOf);
    }
    return base;
}

bool TypeStore::isRecordType(TypeId id) const noexcept {
    const Group group = typeGroupOf(desugaredTypeId(id));
    return group == Group::kStructs || group == Group::kClassDefs;
}

bool TypeStore::isRecordTemplate(TypeId id) const noexcept {
    const auto* rd = getTypeDataAs<RecordTypeData>(desugaredTypeId(id));
    if (rd != nullptr) {
        return !RecordTypeAccess::templateParamsOf(*rd).empty();
    }
    // Объявленный, но не определённый шаблон: параметры живут в declaredRecords.
    const std::vector<TypeId>* declared = declaredRecordParams(id);
    return declared != nullptr && !declared->empty();
}

const std::vector<TypeId>& TypeStore::templateParamsOf(TypeId id) const noexcept {
    static const std::vector<TypeId> kEmpty;
    if (const auto* rd = getTypeDataAs<RecordTypeData>(desugaredTypeId(id))) {
        return RecordTypeAccess::templateParamsOf(*rd);
    }
    if (const std::vector<TypeId>* declared = declaredRecordParams(id)) {
        return *declared;
    }
    return kEmpty;
}

bool TypeStore::isStructType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kStructs;
}

bool TypeStore::isClassType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kClassDefs;
}

bool TypeStore::isTemplateParamType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kTemplateParam;
}

std::string_view TypeStore::templateParamName(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<TemplateParamTypeData>(desugaredTypeId(id));
    return td != nullptr ? std::string_view(td->name) : std::string_view{};
}

bool TypeStore::isClosureType(TypeId id) const noexcept {
    return getTypeDataAs<ClosureTypeData>(desugaredTypeId(id)) != nullptr;
}

TypeId TypeStore::closureSignatureOf(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<ClosureTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->signature : INVALID_TYPE_ID;
}

uint64_t TypeStore::closureNominalOf(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<ClosureTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->nominal : 0;
}

DeclId TypeStore::closureDeclarationIdOf(TypeId id) const noexcept {
    const uint64_t raw = closureNominalOf(id);
    if (raw == 0) {
        return DeclId{};
    }
    return DeclId::fromParts(static_cast<std::uint32_t>(raw >> 32), static_cast<std::uint32_t>(raw & 0xFFFFFFFFu));
}

bool TypeStore::isPackExpansionType(TypeId id) const noexcept {
    return typeGroupOf(desugaredTypeId(id)) == Group::kPackExpansion;
}

TypeId TypeStore::packExpansionPattern(TypeId id) const noexcept {
    const auto* td = getTypeDataAs<PackExpansionTypeData>(desugaredTypeId(id));
    return td != nullptr ? td->pattern : INVALID_TYPE_ID;
}

bool TypeStore::isAccessPolicyType(TypeId id) const noexcept {
    // ЕДИНЫЙ владелец набора политик — capability-таблица (`types/access_policy.cpp`).
    return isAccessPolicyTypeOf(*this, id);
}

bool TypeStore::isAccessPolicyTypeFor(RefType kind, TypeId id) const noexcept {
    return refModifierApplicable(kind, RefModifierAxis::kAccessPolicy) && isAccessPolicyType(id);
}

bool TypeStore::isDeleterPolicyType(TypeId id) const noexcept {
    // Встроенный deleter-тип ресурса: группа kDeleterPolicy, Data>=1 (напр. trust::FreeDeleter).
    const TypeKind kind = getTypeKind(desugaredTypeId(id));
    return typeGroupOf(kind) == Group::kDeleterPolicy && typeDataOf(kind) >= 1;
}

} // namespace trust
