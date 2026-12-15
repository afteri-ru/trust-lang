// Зона интернирования: ССЫЛОЧНЫЕ виды — getOrCreateRefType и applyRefType (TypeId/QualType).
#include "types/registry/structural_interner.hpp"

#include "types/registry/type_store.hpp"
#include "types/subst/template_subst.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "utils/error.hpp"

#include <vector>

namespace trust {

TypeId StructuralInterner::getOrCreateRefType(RefType kind, TypeId pointee, TypeId deleter, TypeId accessPolicy, TypeId impl, bool pointeeConst) {
    // Составной ссылочный узел: отдельная группа kReftype (Data=1, RefType=вид), дети - pointee
    // (+ deleter для unique: D входит в тип; + accessPolicy: политика входит в тип;
    // + impl: класс реализации механизма доступа входит в тип).
    // Интернируется структурно по TypeKey{kind, children} - ссылка на уже ссылочный тип
    // (shared<ptr<Int32>>) получает свой узел, а не перезаписывает бит; unique<T,D1> != unique<T,D2>.
    EXPECT(isUnqualifiedType(pointee) && "getOrCreateRefType: pointee id must not carry type-state flags");
    EXPECT(isUnqualifiedType(deleter) && "getOrCreateRefType: deleter id must not carry type-state flags");
    EXPECT(isUnqualifiedType(accessPolicy) && "getOrCreateRefType: access policy id must not carry type-state flags");
    EXPECT(isUnqualifiedType(impl) && "getOrCreateRefType: impl id must not carry type-state flags");
    TypeKind refType = makeTypeKind(Group::kReftype, 1, TypeClass::kTrivial, kind);
    if (pointeeConst) {
        // Низкоуровневый const pointee (`const T*`): часть identity (bit 26 TypeKind), не qualifier.
        refType = setPointeeConstFlag(refType);
    }
    RefTypeData data{pointee, deleter, accessPolicy, impl};
    std::vector<TypeKeyChild> children{TypeKeyChild{pointee}};
    if (deleter != INVALID_TYPE_ID) {
        children.push_back(TypeKeyChild{deleter});
    }
    if (accessPolicy != INVALID_TYPE_ID) {
        children.push_back(TypeKeyChild{accessPolicy});
    }
    if (impl != INVALID_TYPE_ID) {
        children.push_back(TypeKeyChild{impl});
    }
    return getOrCreateStructuralType("", refType, std::move(children), std::move(data));
}
TypeId StructuralInterner::getOrCreateMemberPointerType(TypeId classType, TypeId memberType) {
    // Указатель на член (`T C::*`): данные — MemberPointerTypeData; вид — RefType::kMptr.
    // Единственный конструктор MemberPointerTypeData (R1): без него кодеки/renderer падали (ICE).
    EXPECT(isUnqualifiedType(classType) && "getOrCreateMemberPointerType: classType must not carry type-state flags");
    EXPECT(isUnqualifiedType(memberType) && "getOrCreateMemberPointerType: memberType must not carry type-state flags");
    EXPECT(classType.isValid() && "getOrCreateMemberPointerType: classType is invalid");
    EXPECT(memberType.isValid() && "getOrCreateMemberPointerType: memberType is invalid");
    TypeKind kind = makeTypeKind(Group::kReftype, 1, TypeClass::kTrivial, RefType::kMptr);
    MemberPointerTypeData data{classType, memberType};
    std::vector<TypeKeyChild> children{TypeKeyChild{classType}, TypeKeyChild{memberType}};
    return getOrCreateStructuralType("", kind, std::move(children), std::move(data));
}

TypeId StructuralInterner::applyRefType(TypeId base, RefType kind, bool pointeeConst) {
    // TypeId-перегрузка работает ТОЛЬКО с identity: state-квалификаторы переносит QualType-версия.
    EXPECT(isUnqualifiedType(base) && "applyRefType: base type id must not carry type-state flags");
    EXPECT(base.isValid() && "applyRefType: base type id is invalid");
    // Fast-path бит допустим ТОЛЬКО когда base - не алиас: иначе канонизация (getDesugaredTypeId)
    // разворачивает baseType и теряет вид ссылки, а C++-имя pointee обязано остаться «как написано»
    // (`shared<MyInt>` → trust::Shared<c_MyInt>, а не канонический int32_t). Алиас (baseType != INVALID)
    // и вложенность - составной узел RefTypeData с pointee = base как написан.
    const bool alreadyRef = typeRefOf(base) != RefType::kValue;
    const bool isAlias = m_read.store().getBaseType(base) != INVALID_TYPE_ID;
    // Pointee `Void` (`@[reftype("ptr")@] Void` → `void*`): fast-path бит не несёт структурного
    // pointee, из-за чего рендер `void*` (ветка RefTypeData в `cpp_type_renderer`) не срабатывает
    // (TL-0105). `Void` не алиас, поэтому безопасно перевести в СОСТРУКТУРНЫЙ узел RefTypeData
    // с pointee=`Void` — вид ссылки сохраняется и C++-имя `void*` рендерится.
    const bool voidPointee = typeGroupOf(base) == Group::kVoid;
    if (!alreadyRef && !isAlias && !voidPointee) {
        // withRefType работает с TypeKind (uint32), поэтому пересобираем identity-TypeId через
        // единый QualType::withKind (state здесь нулевой: вход structural).
        const TypeKind refKind = pointeeConst ? setPointeeConstFlag(withRefType(getTypeKind(base), kind)) : withRefType(getTypeKind(base), kind);
        return QualType::fromTypeId(base).withKind(refKind).getTypeId();
    }
    // Структурный узел: child обязан быть без поведенческих флагов (инвариант интернирования).
    return getOrCreateRefType(kind, base, INVALID_TYPE_ID, INVALID_TYPE_ID, INVALID_TYPE_ID, pointeeConst);
}
QualType StructuralInterner::applyRefType(QualType base, RefType kind, bool pointeeConst) {
    EXPECT(base.isValid() && "applyRefType: base type is invalid");
    // Квалификаторы исходного типа (const/inferred) переносятся на результат.
    return base.withIdentity(applyRefType(base.getTypeId(), kind, pointeeConst));
}
TypeId StructuralInterner::applyRefType(TypeId base, RefType kind, TypeId deleter, TypeId accessPolicy, TypeId impl, bool pointeeConst) {
    // С deleter/policy/impl тип ВСЕГДА структурный узел: TypeKind (uint32) не хранит TypeId D/Policy/Impl,
    // а для unique D и для sync Policy/Impl входят в тип. Без них - обычный путь (fast-path/вложенность).
    if (deleter == INVALID_TYPE_ID && accessPolicy == INVALID_TYPE_ID && impl == INVALID_TYPE_ID) {
        return applyRefType(base, kind, pointeeConst);
    }
    EXPECT(isUnqualifiedType(base) && "applyRefType: base type id must not carry type-state flags");
    EXPECT(base.isValid() && "applyRefType: base type id is invalid");
    return getOrCreateRefType(kind, base, deleter, accessPolicy, impl, pointeeConst);
}
QualType StructuralInterner::applyRefType(QualType base, RefType kind, TypeId deleter, TypeId accessPolicy, TypeId impl, bool pointeeConst) {
    EXPECT(base.isValid() && "applyRefType: base type is invalid");
    return base.withIdentity(applyRefType(base.getTypeId(), kind, deleter, accessPolicy, impl, pointeeConst));
}

} // namespace trust
