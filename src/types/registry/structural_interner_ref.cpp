// Зона интернирования: ССЫЛОЧНЫЕ виды — getOrCreateRefType и applyRefType (TypeId/QualType).
#include "types/registry/structural_interner.hpp"

#include "types/registry/type_store.hpp"
#include "types/subst/template_subst.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "utils/error.hpp"

#include <vector>

namespace trust {

TypeId StructuralInterner::getOrCreateRefType(RefType kind, TypeId pointee, TypeId deleter, TypeId accessPolicy, TypeId impl, bool pointeeConst) {
    return getOrCreateRefType(kind, RefTypeData{pointee, deleter, accessPolicy, impl}, pointeeConst);
}
TypeId StructuralInterner::getOrCreateRefType(RefType kind, const RefTypeData& data, bool pointeeConst) {
    // Низкоуровневый const значения pointee (`const T`) в ссылке нормализуется в pointee-const
    // БИТ ссылки (`const T*`): узел ссылки не несёт identity-const на самом pointee.
    RefTypeData pointeeData = data;
    bool isPointeeConst = pointeeConst;
    if (isLowConstValueType(pointeeData.pointeeType)) {
        pointeeData.pointeeType = withoutLowConst(pointeeData.pointeeType);
        isPointeeConst = true;
    }
    // Составной ссылочный узел: отдельная группа kReftype (Data=1, RefType=вид), дети - pointee + оси-модификаторы
    // в каноническом порядке (`ref_modifiers.hpp`). Интернируется структурно по TypeKey{kind, children}.
    EXPECT(isUnqualifiedType(pointeeData.pointeeType) && "getOrCreateRefType: pointee id must not carry type-state flags");
    TypeKind refType = makeTypeKind(Group::kReftype, 1, TypeClass::kTrivial, kind);
    if (isPointeeConst) {
        // Низкоуровневый const pointee (`const T*`): часть identity (bit 26 TypeKind), не qualifier.
        refType = setPointeeConstFlag(refType);
    }
    std::vector<TypeKeyChild> children{TypeKeyChild{pointeeData.pointeeType}};
    forEachRefModifier(pointeeData, [&](RefModifierAxis, TypeId modifier) {
        EXPECT(isUnqualifiedType(modifier) && "getOrCreateRefType: modifier id must not carry type-state flags");
        children.push_back(TypeKeyChild{modifier});
    });
    return getOrCreateStructuralType("", refType, std::move(children), TypeData{pointeeData});
}
TypeId StructuralInterner::getOrCreateMemberPointerType(TypeId classType, TypeId memberType) {
    // Указатель на член (`T C::*`): данные — MemberPointerTypeData; вид — RefType::kMptr.
    // Единственный конструктор MemberPointerTypeData ([fact.owner]): без него кодеки/renderer падали (ICE).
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
    // Низкоуровневый const pointee (`const T`) в ссылке — тот же факт, что pointee-бит ссылки
    // (`const T*`): снимаем const-бит с pointee и ставим pointee-const на узле ссылки.
    if (isLowConstValueType(base)) {
        base = withoutLowConst(base);
        pointeeConst = true;
    }
    // Fast-path бит допустим ТОЛЬКО когда base - не алиас: иначе канонизация (getDesugaredTypeId)
    // разворачивает baseType и теряет вид ссылки, а C++-имя pointee обязано остаться «как написано»
    // (`shared<MyInt>` → std::shared_ptr<c_MyInt>, а не канонический int32_t). Алиас (baseType != INVALID)
    // и вложенность - составной узел RefTypeData с pointee = base как написан.
    const bool alreadyRef = typeRefOf(base).has_value();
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
    // С deleter/policy/impl тип ВСЕГДА структурный узел: TypeKind (uint32) не хранит TypeId
    // D/Policy/Impl, а они входят в тип. Без них - обычный путь (fast-path/вложенность).
    if (deleter == INVALID_TYPE_ID && accessPolicy == INVALID_TYPE_ID && impl == INVALID_TYPE_ID) {
        return applyRefType(base, kind, pointeeConst);
    }
    EXPECT(isUnqualifiedType(base) && "applyRefType: base type id must not carry type-state flags");
    EXPECT(base.isValid() && "applyRefType: base type id is invalid");
    if (isLowConstValueType(base)) {
        base = withoutLowConst(base);
        pointeeConst = true;
    }
    return getOrCreateRefType(kind, base, deleter, accessPolicy, impl, pointeeConst);
}
QualType StructuralInterner::applyRefType(QualType base, RefType kind, TypeId deleter, TypeId accessPolicy, TypeId impl, bool pointeeConst) {
    EXPECT(base.isValid() && "applyRefType: base type is invalid");
    return base.withIdentity(applyRefType(base.getTypeId(), kind, deleter, accessPolicy, impl, pointeeConst));
}

} // namespace trust
