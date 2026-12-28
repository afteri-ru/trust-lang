// Зона интернирования: КОНТЕЙНЕРЫ и ШАБЛОНЫ — Range/Array/Tensor, native-шаблон, pack,
// record-инстанциация и подстановка элементного параметра.
#include "types/registry/structural_interner.hpp"

#include "diag/base_diags.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/report.hpp"
#include "types/names/storage_key.hpp"
#include "types/names/type_names.hpp"
#include "types/call/template_unify.hpp"
#include "types/registry/type_name_index.hpp"
#include "types/registry/type_store.hpp"
#include "types/subst/template_subst.hpp"
#include "types/type/data_payload.hpp"
#include "types/type/data_record_access.hpp"
#include "types/typekind.hpp"
#include "types/type_subtype.hpp"
#include "types/type_read.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

TypeId StructuralInterner::getOrCreateRangeType(TypeId elementType) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateRangeType: element type must not carry type-state flags");
    // ЕДИНЫЙ template-путь: `Range<Elem>` — инстанс абстрактного native-шаблона `:Range` (как `Vector`).
    const TypeId rangeTpl = m_read.store().builtinIdByName(type_category::Range);
    EXPECT(rangeTpl != INVALID_TYPE_ID && "getOrCreateRangeType: the :Range builtin marker must be registered");
    return getOrCreateNativeTemplateType(rangeTpl, {elementType});
}

TypeId StructuralInterner::substituteElementParam(TypeId elem, TypeId templateFuncType) {
    const TypeId tmplParam = m_read.getType(type_category::TemplateParam);
    const std::vector<std::pair<TypeId, TypeId>> mapping{{tmplParam, elem}};
    return trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, templateFuncType);
}

TypeId StructuralInterner::getOrCreateArrayType(TypeId elementType, std::vector<uint64_t> dimensions) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateArrayType: element type must not carry type-state flags");
    // ЕДИНЫЙ template-путь: инстанс абстрактного маркера `:Array` (элемент + value-узел(ы) размерности).
    // Размерность входит в identity через узел-значение (`TemplateValueTypeData`), не через спец-тег.
    const TypeId arrayTpl = m_read.store().builtinIdByName(type::Array);
    EXPECT(arrayTpl != INVALID_TYPE_ID && "getOrCreateArrayType: the :Array builtin marker must be registered");
    std::vector<TypeId> args{elementType};
    for (const uint64_t dim : dimensions) {
        args.push_back(getOrCreateTemplateValueType(std::to_string(dim)));
    }
    return getOrCreateNativeTemplateType(arrayTpl, std::move(args));
}

TypeId StructuralInterner::getOrCreateVectorType(TypeId elementType) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateVectorType: element type must not carry type-state flags");
    // ЕДИНЫЙ template-путь: инстанс абстрактного маркера `:Vector` (единственный типовой аргумент).
    const TypeId vectorTpl = m_read.store().builtinIdByName(type::Vector);
    EXPECT(vectorTpl != INVALID_TYPE_ID && "getOrCreateVectorType: the :Vector builtin marker must be registered");
    return getOrCreateNativeTemplateType(vectorTpl, {elementType});
}

TypeId StructuralInterner::getOrCreateTensorType(TypeId elementType, std::vector<uint64_t> shape, bool sparse) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateTensorType: element type must not carry type-state flags");
    // Форма - часть identity, но НЕ TypeId: попадает в типизированный TensorShapeTag
    // (structuralKeyTag), а не в имя записи TypeKeyChild.
    // Data=1 - dense, Data=2 - sparse (конкретные структурные тензоры; абстрактные :Tensor/:SparseTensor - Data=0).
    const TypeKind tensorKind = makeTypeKind(Group::kTensors, sparse ? 2 : 1);
    TensorTypeData data{elementType, shape};
    // Заголовок доставляется stdlib.trust (include/stdlib/tensor.hpp) - запись on-use.
    return getOrCreateStructuralType("", tensorKind, {TypeKeyChild{elementType}}, std::move(data));
}

TypeId StructuralInterner::instantiateTensorMethod(TypeId objType, TypeId templateFuncType) {
    TypeId elem = m_read.store().tensorElementType(objType);
    if (elem == INVALID_TYPE_ID) {
        elem = m_read.getType(type_generic::Auto);
    }
    // `:Tensor`/`:SparseTensor` объявлены в `.src` как нативные шаблоны с именованным `Elem`
    // (единый template-путь, [naming.generic-vs-concrete]): подстановка — по именованному параметру владельца, без
    // абстрактного sentinel `TemplateParam`.
    return substituteNativeTemplateArgs(m_read.store().desugaredTypeId(objType), {elem}, templateFuncType);
}

TypeId StructuralInterner::getOrCreateTemplateValueType(std::string_view literal) {
    EXPECT(!literal.empty() && "getOrCreateTemplateValueType: a template value argument must have a canonical literal");
    // Data=1 — конкретный узел-значение (Data=0 зарезервирован за группой). Идентичность — тег-литерал.
    const TypeKind kind = makeTypeKind(Group::kTemplateValue, 1);
    return getOrCreateStructuralType("", kind, {}, TemplateValueTypeData{std::string(literal)});
}

TypeId StructuralInterner::getOrCreateNativeTemplateType(TypeId templateOf, std::vector<TypeId> args, std::string_view name, bool processPool) {
    EXPECT(templateOf != INVALID_TYPE_ID && "getOrCreateNativeTemplateType: abstract native template id is required");
    EXPECT(m_read.store().isNativeTemplateType(m_read.store().desugaredTypeId(templateOf)) &&
           "getOrCreateNativeTemplateType: templateOf must be an abstract native template");
    const TypeId canonicalTpl = m_read.store().desugaredTypeId(templateOf);
    // Репрезентация ИНСТАНСА — производная от ОБЪЯВЛЕННОГО kind маркера (внутренний факт реализации,
    // единая точка): группа инстанса = группа маркера; `Data` и канонизация ЭЛЕМЕНТА — по объявленному
    // контракту кодирования группы (`isCharStringFamilyGroup`: Data = код семейства, элемент
    // канонизируется; иначе Data = 1, алиас элемента номинален — [identity.two-domains]).
    const Group markerGroup = typeGroupOf(canonicalTpl);
    const bool familyInstance = isCharStringFamilyGroup(markerGroup);
    for (const TypeId c : args) {
        EXPECT(isUnqualifiedType(c) && "getOrCreateNativeTemplateType: template arg must not carry type-state flags");
    }
    if (familyInstance && !args.empty()) {
        args[0] = getUnqualifiedType(m_read.store().desugaredTypeId(args.front()));
    }
    // Хвостовые ОПУЩЕННЫЕ типовые аргументы заполняются ОБЪЯВЛЕННЫМИ дефолтами (`.src`-декларация,
    // напр. `<Elem, Alloc = allocator<Elem>>` в `string.src`): ЕДИНАЯ точка заполнения ([fact.owner]/[fact.single-derivation]);
    // дефолт — тип-паттерн, зависящий от более ранних параметров, поэтому подставляем выбранные.
    {
        const std::vector<TypeId>& params = m_read.store().nativeTemplateParamsOf(canonicalTpl);
        const std::vector<TypeId>& defaults = m_read.store().nativeTemplateDefaultsOf(canonicalTpl);
        if (args.size() < params.size() && args.size() < defaults.size()) {
            std::vector<std::pair<TypeId, TypeId>> mapping;
            mapping.reserve(args.size());
            for (std::size_t i = 0; i < args.size(); ++i) {
                mapping.emplace_back(params[i], args[i]);
            }
            while (args.size() < params.size()) {
                const std::size_t i = args.size();
                if (defaults[i] == INVALID_TYPE_ID) {
                    break;
                }
                const TypeId filled = trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, defaults[i]);
                args.push_back(filled);
                mapping.emplace_back(params[i], filled);
            }
        }
    }
    // Kind инстанса: семейная группа кодирует `Data` = код семейства (identity семейства, как
    // `kStringTypeKind` — builtin+NonTrivial); прочие — конкретный инстанс в СВОЕЙ группе (Data=1).
    // Элемент семейного инстанса — символьное семейство либо незамещённый типовой параметр
    // (generic-контекст); неверный пользовательский элемент отсекает ОБЩИЙ `boundViolationReason`
    // (граница `:Chars`) в резолвере, а не эта функция.
    TypeKind instanceKind;
    if (familyInstance) {
        const Group elementGroup = args.empty() ? Group::kVoid : typeGroupOf(args.front());
        EXPECT((elementGroup == Group::kChars || elementGroup == Group::kTemplateParam) &&
               "getOrCreateNativeTemplateType: string element must be a character family or a template parameter");
        const uint8_t elementFamilyCode = elementGroup == Group::kChars ? m_read.store().stringFamilyCodeOf(args.front()) : 0;
        instanceKind = makeBuiltinTypeKind(markerGroup, elementFamilyCode, TypeClass::kNonTrivial);
    } else {
        instanceKind = makeTypeKind(markerGroup, 1);
    }
    const TypeKind kind = setTemplateFlag(instanceKind);
    std::vector<TypeKeyChild> children;
    children.reserve(args.size());
    for (const TypeId arg : args) {
        children.push_back(TypeKeyChild{arg});
    }
    NativeTemplateTypeData data{templateOf, std::move(args)};
    const TypeId instance = getOrCreateStructuralType(name, kind, std::move(children), std::move(data), processPool);
    if (instance != INVALID_TYPE_ID && m_read.store().isStaticViewType(canonicalTpl)) {
        m_store.markStaticViewType(instance);
    }
    return instance;
}

TypeId StructuralInterner::instantiateArrayMethod(TypeId objType, TypeId templateFuncType) {
    // Элементный тип: конкретный Array<Elem> → Elem; абстрактный :Array → Any (нет Elem).
    TypeId elem = m_read.store().arrayElementType(objType);
    if (elem == INVALID_TYPE_ID) {
        elem = m_read.getType(type_generic::Auto);
    }
    // Единая подстановка типового параметра T→Elem (общий путь native-шаблона).
    return substituteElementParam(elem, templateFuncType);
}

TypeId StructuralInterner::substituteNativeTemplateArgs(TypeId canonical, const std::vector<TypeId>& args, TypeId target) {
    // Собственные (named) типовые параметры шаблона в сигнатуре метода/оператора/член-типа:
    // подстановка по ИНДЕКСУ (`::-`-шаблоны; K→args[0], V→args[1]). Признак named-параметра — заданный `owner`.
    std::vector<TypeId> params;
    collectTemplateParams(m_read, target, params);
    // Тип НЕ зависит от типовых аргументов (напр. `size()`/`:size_type ::- :UInt64`): подстановка не нужна.
    // Иначе при ≥2 типовых аргументах такой тип ошибочно отвергался бы веткой «абстрактный sentinel» ниже.
    if (params.empty()) {
        return target;
    }
    // Абстрактный МАРКЕР обобщённого шаблона (`:Vector`/`:Array`/…, args пусты, [naming.generic-vs-concrete]): типовые
    // аргументы не выведены — подставляем ВСЕ типовые параметры sentinel'ом `Auto` (методы
    // обобщённого типа резолвятся без специализации; элемент неизвестен). Иначе инстанциация
    // метода на голом маркере возвращала бы INVALID («cannot be instantiated»).
    if (args.empty()) {
        const TypeId unknown = m_read.getType(type_generic::Auto);
        TemplateBindings bindings;
        bindings.reserve(params.size());
        for (const TypeId p : params) {
            bindings.push_back(TemplateBinding{p, false, {unknown}});
        }
        return trust::substituteTemplateParams(TypeWriteContext{m_read, *this}, bindings, target);
    }
    bool anyNamed = false;
    for (const TypeId p : params) {
        const auto* pd = m_read.store().getTypeDataAs<TemplateParamTypeData>(p);
        if (pd != nullptr && pd->owner != INVALID_TYPE_ID) {
            anyNamed = true;
            break;
        }
    }
    if (anyNamed) {
        TemplateBindings bindings;
        bindings.reserve(params.size());
        for (const TypeId p : params) {
            const auto* pd = m_read.store().getTypeDataAs<TemplateParamTypeData>(p);
            if (pd == nullptr || pd->index >= args.size()) {
                return INVALID_TYPE_ID; // нет соответствующего аргумента — инстанциация невозможна
            }
            bindings.push_back(TemplateBinding{p, false, {args[pd->index]}});
        }
        return trust::substituteTemplateParams(TypeWriteContext{m_read, *this}, bindings, target);
    }
    // Абстрактный единичный `TemplateParam` — встроенные контейнеры (Vector/Array/строка/Range/Tensor),
    // чьи `.src`-сигнатуры используют sentinel `TemplateParam`: вид ↔ единственный аргумент.
    if (args.size() != 1) {
        return INVALID_TYPE_ID;
    }
    const TypeId tmplParam = m_read.getType(type_category::TemplateParam);
    TemplateBindings bindings{{tmplParam, false, {args.front()}}};
    return trust::substituteTemplateParams(TypeWriteContext{m_read, *this}, bindings, target);
}

TypeId StructuralInterner::instantiateNativeTemplateMethod(TypeId objType, TypeId templateFuncType) {
    const TypeId canonical = m_read.store().desugaredTypeId(objType);
    if (!m_read.store().isNativeTemplateType(canonical)) {
        return templateFuncType;
    }
    const TypeId instantiated = substituteNativeTemplateArgs(canonical, m_read.store().nativeTemplateArgs(canonical), templateFuncType);
    // Низкоуровневый const типового аргумента (`std::span<const T>`) в VALUE-позициях сигнатуры
    // затухает (C++ decay): возврат/параметр-значение — `T`, не `const T`. Const остаётся в
    // identity самого инстанса (`std::span<const T>` ≠ `std::span<T>`).
    const auto* fd = m_read.store().getTypeDataAs<FunctionTypeData>(instantiated);
    if (fd == nullptr) {
        return instantiated;
    }
    const TypeId returnType = isLowConstValueType(fd->returnType) ? withoutLowConst(fd->returnType) : fd->returnType;
    std::vector<TypeId> paramTypes = fd->paramTypes;
    bool changed = returnType != fd->returnType;
    for (TypeId& p : paramTypes) {
        if (isLowConstValueType(p)) {
            p = withoutLowConst(p);
            changed = true;
        }
    }
    if (!changed) {
        return instantiated;
    }
    return getOrCreateFunctionType(returnType, std::move(paramTypes), fd->variadicType, isTrustedType(instantiated), fd->paramPackType, fd->paramPackPosition);
}

TypeId StructuralInterner::instantiateNativeTemplateMemberType(TypeId objType, TypeId declaredType) {
    if (declaredType == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const TypeId canonical = m_read.store().desugaredTypeId(objType);
    if (!m_read.store().isNativeTemplateType(canonical)) {
        // Не native-шаблон (record/класс/значение): объявленный член-тип уже конкретен — подстановки
        // не требует. Встроенные контейнеры (Array/Vector/строка/Range) — native-шаблоны (ветка ниже).
        return declaredType;
    }
    const TypeId instantiated = substituteNativeTemplateArgs(canonical, m_read.store().nativeTemplateArgs(canonical), declaredType);
    // Член-тип — позиция ЗНАЧЕНИЯ (как `std::span<const T>::value_type = T`, `remove_cv_t`):
    // низкоуровневый const типового аргумента затухает.
    return isLowConstValueType(instantiated) ? withoutLowConst(instantiated) : instantiated;
}

TypeId StructuralInterner::getOrCreateTemplateParamType(std::string_view name, TypeId owner, uint32_t depth, uint32_t index, TypeId bound) {
    // Структурная идентичность параметра: якорный child - встроенный TemplateParam (имя в
    // записи TypeKeyChild::name для generic-параметров, интернируемых по имени) + owner/позиция
    // в StructuralTag::TemplateParamTag.
    // `owner` различает одинаковые имена у РАЗНЫХ шаблонов (A<T> != B<T>); depth/index - C++-модель
    // TemplateTypeParmDecl. Data=1 отличает идентификатор от абстрактного :TemplateParam (Data=0).
    // `bound` (ограничение `T:Bound`) входит в тег идентичности, поэтому `<T:Integer>` != `<T>`.
    EXPECT((bound == INVALID_TYPE_ID || isUnqualifiedType(bound)) && "getOrCreateTemplateParamType: bound must not carry type-state flags");
    TypeKind kind = makeTypeKind(Group::kTemplateParam, 1);
    TemplateParamTypeData data{std::string(name), owner, depth, index, bound};
    return getOrCreateStructuralType("", kind, {TypeKeyChild{m_read.getType(type_category::TemplateParam), std::string(name)}}, std::move(data));
}

TypeId StructuralInterner::getOrCreatePackExpansionType(TypeId pattern) {
    if (pattern == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    // Отдельная группа Group::kPackExpansion (Group::kEllipsis занят runtime-вариадиками).
    const TypeKind kind = makeTypeKind(Group::kPackExpansion, 1);
    const TypeId structuralPattern = getUnqualifiedType(pattern);
    return getOrCreateStructuralType("", kind, {TypeKeyChild{structuralPattern}}, PackExpansionTypeData{structuralPattern});
}

TypeId StructuralInterner::getOrCreateTypeSetType(std::string_view name, const std::vector<TypeSetBranchData>& branches) {
    EXPECT(!branches.empty() && "getOrCreateTypeSetType: a type set must have at least one branch");
    // Образец СТРУКТУРНОЙ проверки (root ветки ИЛИ конъюнкт группы) обязан быть записью-КЛАССОМ
    // (методы как требования), литеральным требованием (`RequirementTypeData`) либо системным
    // интерфейсом-core. ЕДИНЫЙ предикат для root и конъюнктов ([fact.owner]).
    const auto structuralPatternOk = [&](TypeId type) {
        const TypeId canon = m_read.store().desugaredTypeId(type);
        if (m_read.store().getTypeDataAs<RequirementTypeData>(canon) != nullptr) {
            return true;
        }
        const TypeId icmpMarker = m_read.store().builtinIdByName(type_category::IComparable);
        const TypeId ieqMarker = m_read.store().builtinIdByName(type_category::IEquatable);
        if (icmpMarker != INVALID_TYPE_ID && canon == m_read.store().desugaredTypeId(icmpMarker)) {
            return true;
        }
        if (ieqMarker != INVALID_TYPE_ID && canon == m_read.store().desugaredTypeId(ieqMarker)) {
            return true;
        }
        return m_read.store().isRecordType(canon);
    };
    for (const TypeSetBranchData& branch : branches) {
        EXPECT(branch.root != INVALID_TYPE_ID && "getOrCreateTypeSetType: branch start must be resolved to a type");
        EXPECT(isUnqualifiedType(branch.root) && "getOrCreateTypeSetType: branch start must not carry type-state flags");
        if (isStructuralRelation(branch.relation)) {
            EXPECT(structuralPatternOk(branch.root) && "getOrCreateTypeSetType: structural bound pattern must be a record type or a member requirement");
        }
        // Конъюнкты группы `op (X, Y, …)` — те же требования, что и root (та же `relation`).
        for (const TypeId conjunct : branch.conjuncts) {
            EXPECT(conjunct != INVALID_TYPE_ID && "getOrCreateTypeSetType: conjunct must be resolved to a type");
            EXPECT(isUnqualifiedType(conjunct) && "getOrCreateTypeSetType: conjunct must not carry type-state flags");
            if (isStructuralRelation(branch.relation)) {
                EXPECT(structuralPatternOk(conjunct) && "getOrCreateTypeSetType: structural conjunct must be a record type or a member requirement");
            }
        }
        for (const TypeId excluded : branch.excluded) {
            EXPECT(excluded != INVALID_TYPE_ID && "getOrCreateTypeSetType: excluded type must be resolved");
            EXPECT(isUnqualifiedType(excluded) && "getOrCreateTypeSetType: excluded type must not carry type-state flags");
            // Исключение — СТРОГО уже головного типа ветки (равный тип исключил бы всю ветку).
            EXPECT(excluded != branch.root && "getOrCreateTypeSetType: a branch head cannot be excluded from itself");
            if (branch.relation == BoundRelation::kNominal) {
                EXPECT(isSubtypeOf(m_read, excluded, branch.root) && "getOrCreateTypeSetType: an exclusion must be narrower than its branch head");
            }
            // Структурная ветка сужается исключением по ПОДТИПУ кандидата, а не по образцу:
            // «структурно подходит, но не :Excluded» — поэтому «уже образца» не требуется.
        }
    }
    // НОМИНАЛЬНЫЕ головные типы обязаны быть НЕСРАВНИМЫ (из разных цепочек): только тогда конкретный тип
    // попадает не более чем в одну цепочку набора — выбор при развороте/диспетчеризации однозначен.
    // Структурная ветка цепочки не образует, поэтому в проверке не участвует.
    for (std::size_t i = 0; i < branches.size(); ++i) {
        for (std::size_t j = i + 1; j < branches.size(); ++j) {
            const bool bothNominal = branches[i].relation == BoundRelation::kNominal && branches[j].relation == BoundRelation::kNominal;
            EXPECT(!(bothNominal && branches[i].root == branches[j].root) && "getOrCreateTypeSetType: duplicate branch head");
            EXPECT(!(bothNominal && isSubtypeOf(m_read, branches[i].root, branches[j].root)) &&
                   "getOrCreateTypeSetType: branch heads must be incomparable (from different type chains)");
            EXPECT(!(bothNominal && isSubtypeOf(m_read, branches[j].root, branches[i].root)) &&
                   "getOrCreateTypeSetType: branch heads must be incomparable (from different type chains)");
        }
    }
    // Идентичность набора задаётся СОСТАВОМ, а не порядком записи: ветки упорядочиваются по
    // каноническому identity-коду головного типа и ОТНОШЕНИЮ, исключения внутри ветки — по коду
    // (дубли схлопываются). Поэтому `:Int8 + :Int16` и `:Int16 + :Int8` — ОДИН тип.
    const auto codeOf = [&](TypeId type) { return m_read.identity().canonicalCode(type); };
    std::vector<TypeSetBranchData> canonical = branches;
    for (TypeSetBranchData& branch : canonical) {
        std::sort(branch.excluded.begin(), branch.excluded.end(), [&](TypeId a, TypeId b) { return codeOf(a) < codeOf(b); });
        branch.excluded.erase(std::unique(branch.excluded.begin(), branch.excluded.end()), branch.excluded.end());
        // Группа-КОНЪЮНКЦИЯ: члены коммутативны (AND) → порядок записи в identity НЕ входит
        // (`(:A,:B)` == `(:B,:A)`); root выбирается канонически (минимальный identity-код), остальные —
        // конъюнкты. Дубли схлопываются. (Одиночная ветка без conjuncts сохраняет root как записан.)
        if (!branch.conjuncts.empty()) {
            std::vector<TypeId> group;
            group.reserve(1 + branch.conjuncts.size());
            group.push_back(branch.root);
            group.insert(group.end(), branch.conjuncts.begin(), branch.conjuncts.end());
            std::sort(group.begin(), group.end(), [&](TypeId a, TypeId b) { return codeOf(a) < codeOf(b); });
            group.erase(std::unique(group.begin(), group.end()), group.end());
            branch.root = group.front();
            branch.conjuncts.assign(group.begin() + 1, group.end());
        }
    }
    std::sort(canonical.begin(), canonical.end(), [&](const TypeSetBranchData& a, const TypeSetBranchData& b) {
        // Ключ сортировки — (код головного типа, отношение): коды материализуются в строку,
        // иначе view на временную строку висел бы после выражения.
        const std::string codeA{codeOf(a.root)};
        const std::string codeB{codeOf(b.root)};
        if (codeA != codeB) {
            return codeA < codeB;
        }
        return static_cast<uint8_t>(a.relation) < static_cast<uint8_t>(b.relation);
    });
    std::vector<TypeKeyChild> children;
    for (const TypeSetBranchData& branch : canonical) {
        children.push_back(TypeKeyChild{branch.root});
        // Конъюнкты (группа `op (X, Y, …)`) — ПОСЛЕ root и ДО исключений; их число закодировано
        // в `TypeSetShapeTag::branchConjunctCounts` (иначе `root+conj+excl` неразличимы).
        for (const TypeId conjunct : branch.conjuncts) {
            children.push_back(TypeKeyChild{conjunct});
        }
        for (const TypeId excluded : branch.excluded) {
            children.push_back(TypeKeyChild{excluded});
        }
    }
    // Своя группа (Group::kTypeSets), Data=1 - конкретный набор (Data=0 зарезервирован за группой).
    const TypeKind kind = makeTypeKind(Group::kTypeSets, 1);
    return getOrCreateStructuralType(name, kind, std::move(children), TypeSetTypeData{std::move(canonical)});
}

TypeId StructuralInterner::getOrCreateRequirementType(std::vector<MemberRequirementTag> members) {
    EXPECT(!members.empty() && "getOrCreateRequirementType: a requirement must declare at least one member");
    for (const MemberRequirementTag& member : members) {
        EXPECT(!member.name.empty() && "getOrCreateRequirementType: a member requirement must have a name");
        if (member.kind == MemberRequirementKind::kMethod) {
            // Метод обязан нести сигнатуру: требование «метод с именем» без формы не имеет смысла.
            EXPECT(member.type != INVALID_TYPE_ID && "getOrCreateRequirementType: a method requirement must carry a signature");
            EXPECT(m_read.store().getTypeDataAs<FunctionTypeData>(m_read.store().desugaredTypeId(member.type)) != nullptr &&
                   "getOrCreateRequirementType: a method requirement signature must be a function type");
        }
        if (member.type != INVALID_TYPE_ID) {
            EXPECT(isUnqualifiedType(member.type) && "getOrCreateRequirementType: member type must not carry type-state flags");
        }
    }
    // Один вид+имя+флаги (cv/static) — одно требование (дубль был бы неоднозначен: какое из описаний проверять).
    for (std::size_t i = 0; i < members.size(); ++i) {
        for (std::size_t j = i + 1; j < members.size(); ++j) {
            EXPECT(!(members[i].kind == members[j].kind && members[i].name == members[j].name && members[i].isConst == members[j].isConst &&
                     members[i].isStatic == members[j].isStatic) &&
                   "getOrCreateRequirementType: duplicate member requirement");
        }
    }
    // Канонический порядок (вид, имя, код типа): порядок записи образца в identity не входит.
    const auto codeOf = [&](const MemberRequirementTag& m) {
        return m.type == INVALID_TYPE_ID ? std::string{} : std::string{m_read.identity().canonicalCode(m.type)};
    };
    std::sort(members.begin(), members.end(), [&](const MemberRequirementTag& a, const MemberRequirementTag& b) {
        if (a.kind != b.kind) {
            return static_cast<uint8_t>(a.kind) < static_cast<uint8_t>(b.kind);
        }
        if (a.name != b.name) {
            return a.name < b.name;
        }
        if (a.isConst != b.isConst) {
            return a.isConst < b.isConst;
        }
        if (a.isStatic != b.isStatic) {
            return a.isStatic < b.isStatic;
        }
        return codeOf(a) < codeOf(b);
    });
    // Нет типовых детей: требования содержат TypeId в теге идентичности (не подставляются).
    const TypeKind kind = makeTypeKind(Group::kRequirements, 1);
    return getOrCreateStructuralType("", kind, {}, RequirementTypeData{RequirementShapeTag{std::move(members)}});
}

TypeId StructuralInterner::getOrCreateRecordSpecialization(TypeId templateId, std::vector<TypeId> args) {
    const TypeId tmpl = m_read.store().desugaredTypeId(templateId);
    for (TypeId& a : args) {
        a = getUnqualifiedType(a);
    }
    std::vector<TypeKeyChild> children;
    children.reserve(args.size() + 1);
    children.push_back(TypeKeyChild{tmpl});
    for (const TypeId arg : args) {
        children.push_back(TypeKeyChild{arg});
    }
    // Идентичность совпадает с неявной инстанциацией `(template, args)`: интернирование даёт ОДИН
    // TypeId на обе формы ([fact.owner] — специализация не второй владелец факта, а его явное определение).
    const TypeKind kind = makeTypeKind(typeGroupOf(tmpl), 1);
    const TypeId id = getOrCreateStructuralType("", kind, std::move(children), RecordTypeData{{}, {}, tmpl, args});
    if (TypeDescriptor* desc = m_store.writableDescriptor(id); desc != nullptr) {
        desc->specializationKind = TemplateSpecializationKind::kExplicitSpecialization;
    }
    return id;
}

TypeId StructuralInterner::getOrCreateRecordTemplateInstance(TypeId templateId, std::vector<TypeId> args) {
    const TypeId tmpl = m_read.store().desugaredTypeId(templateId);
    const std::vector<TypeId> params = m_read.store().templateParamsOf(tmpl);
    EXPECT(!params.empty() && "getOrCreateRecordTemplateInstance: not a record template");
    EXPECT(params.size() == args.size() && "getOrCreateRecordTemplateInstance: template arity mismatch");
    for (const TypeId a : args) {
        EXPECT(isUnqualifiedType(a) && "getOrCreateRecordTemplateInstance: template arg must not carry type-state flags");
    }
    // [instantiation.first-class]: защита от циклов и лимит глубины. Инстанциация регистрируется в таблице ДО
    // подстановки полей (placeholder): невладеющие/ссылочные поля (`weak`/`ptr`/`ref`/`shared`)
    // легально ссылаются на собственную инстанциацию и должны резолвиться в тот же TypeId;
    // цикл ПО ЗНАЧЕНИЮ (поле с identity самой инстанциации) диагностируется ниже явно.
    const std::pair<TypeId, std::vector<TypeId>> instanceKey{tmpl, args};
    if (m_failedInstantiationCycles.contains(instanceKey)) {
        return INVALID_TYPE_ID;
    }
    // Идентичность инстанциации: kind (группа шаблона, Data=1) + children = {templateId} + args.
    // templateId в детях обязателен: иначе Box<Int32> и Pair<Int32> совпали бы по (kind, children).
    std::vector<TypeKeyChild> children;
    children.reserve(args.size() + 1);
    children.push_back(TypeKeyChild{tmpl});
    for (const TypeId arg : args) {
        children.push_back(TypeKeyChild{arg});
    }
    // Повторный вход в ту же инстанциацию по стеку (ссылочное поле) — возвращаем уже
    // зарегистрированный placeholder (тот же TypeId), не запуская подстановку заново.
    for (const InstanceFrame& frame : m_instanceStack) {
        if (frame.templateId == tmpl && frame.args == args) {
            return getOrCreateStructuralType("", makeTypeKind(typeGroupOf(tmpl), 1), children, RecordTypeData{{}, {}, tmpl, args});
        }
    }
    if (m_instanceStack.size() >= kMaxRecordInstanceDepth) {
        diag::reportWithOptions(m_diag, m_opts, diag::DiagId::ParseError, {}, "template instantiation depth limit ({}) exceeded for '{}'",
                                kMaxRecordInstanceDepth, m_read.printer().typeNameOf(tmpl));
        return INVALID_TYPE_ID;
    }
    const InstanceScope instanceScope{m_instanceStack, InstanceFrame{tmpl, args}};
    std::vector<std::pair<TypeId, TypeId>> mapping;
    mapping.reserve(args.size());
    for (size_t i = 0; i < args.size(); ++i) {
        mapping.emplace_back(params[i], args[i]);
    }

    // Placeholder-инстанциация: регистрируется до подстановки полей, чтобы рекурсивные
    // ссылки на неё (weak/shared/ptr/ref) попадали в тот же TypeId ([instantiation.first-class]/[fact.owner]).
    TypeKind instanceKind = makeTypeKind(typeGroupOf(tmpl), 1);
    const TypeId placeholderId = getOrCreateStructuralType("", instanceKind, children, RecordTypeData{{}, {}, tmpl, args});
    if (placeholderId == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    {
        TypeDescriptor* pdesc = m_store.writableDescriptor(placeholderId);
        if (pdesc == nullptr) {
            return placeholderId;
        }
        if (pdesc->specializationKind == TemplateSpecializationKind::kExplicitSpecialization ||
            pdesc->specializationKind == TemplateSpecializationKind::kImplicitInstantiation) {
            return placeholderId; // уже объявленная специализация/готовая инстанциация ([fact.owner])
        }
    }

    std::vector<TupleElementData> fields;
    // Копия полей ДО подстановки: substituteTypeParams добавляет дескрипторы в TypeStore.
    // Дескрипторы живут в std::deque (адреса стабильны), копия сохраняет независимость от
    // изменения набора полей во время рекурсии.
    // У объявленного (ещё не определённого) шаблона формы нет - поля пусты.
    const RecordTypeData* trd = m_read.store().getTypeDataAs<RecordTypeData>(tmpl);
    const std::vector<TupleElementData> rawFields = trd != nullptr ? RecordTypeAccess::fieldsOf(*trd) : std::vector<TupleElementData>{};
    fields.reserve(rawFields.size());
    for (const auto& f : rawFields) {
        // Тип поля - QualType: подставляем identity, квалификаторы (const) сохраняем. Доступ и ключ
        // объявления поля (DeclId) — проекция того же объявления шаблона ([fact.no-ordinal-coupling]).
        const TypeId substituted = trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, f.type.getTypeId());
        if (substituted == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID; // диагностику выдал вложенный запрос инстанциации ([diag.fail-closed]/[representation.single-entry])
        }
        // Цикл ПО ЗНАЧЕНИЮ (поле — сама инстанциация без ссылочной обёртки) невыразим в C++;
        // ссылочные виды (weak/ptr/ref/shared) допустимы (циклы shared проверяет ref_cycle).
        if (!typeRefOf(f.type.getTypeId()).has_value() && getUnqualifiedType(substituted) == placeholderId) {
            m_failedInstantiationCycles.insert(instanceKey);
            diag::reportWithOptions(m_diag, m_opts, diag::DiagId::ParseError, {},
                                    "recursive instantiation of template '{}': its field type is the template's own instantiation",
                                    m_read.printer().typeNameOf(tmpl));
            return INVALID_TYPE_ID;
        }
        fields.push_back(TupleElementData{f.name, f.type.withIdentity(substituted), f.access, f.declId});
    }
    // Базы/методы/имя шаблона - копируем ДО создания инстанциации: `substituteTypeParams` ниже
    // добавляет дескрипторы в TypeStore (deque — адреса стабильны); копии фиксируют исходное
    // объявление шаблона.
    std::vector<BaseClass> tmplBases = m_read.store().basesOf(tmpl); // копия исходного набора
    std::string tmplName;
    if (const TypeDescriptor* tdesc = m_read.store().descriptorOf(tmpl)) {
        tmplName = tdesc->name;
    }
    std::vector<BaseClass> bases;
    bases.reserve(tmplBases.size());
    for (const BaseClass& b : tmplBases) {
        const TypeId baseType = trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, b.type);
        if (baseType == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID; // диагностику выдал вложенный запрос инстанциации ([diag.fail-closed]/[representation.single-entry])
        }
        if (getUnqualifiedType(baseType) == placeholderId) {
            m_failedInstantiationCycles.insert(instanceKey);
            diag::reportWithOptions(m_diag, m_opts, diag::DiagId::ParseError, {}, "recursive instantiation of template '{}': it inherits its own instantiation",
                                    m_read.printer().typeNameOf(tmpl));
            return INVALID_TYPE_ID;
        }
        bases.push_back(BaseClass{baseType, b.access});
    }

    TypeDescriptor* desc = m_store.writableDescriptor(placeholderId);
    if (desc == nullptr) {
        return placeholderId; // инстанциация - пользовательский структурный тип; сюда попасть не должны
    }
    // desc НЕ держим через вызовы реестра - заполняем локальными копиями (реестр уже не мутируем).
    desc->data = TypeData{RecordTypeData{std::move(fields), {}, tmpl, std::move(args)}};
    desc->name = tmplName; // имя для диагностик (в TypeNameIndex не регистрируется)
    desc->baseClasses = std::move(bases);
    // Этот путь всегда создаёт НЕЯВНУЮ инстанциацию record-шаблона (templateId, args).
    desc->specializationKind = TemplateSpecializationKind::kImplicitInstantiation;
    // Методы/алиасы специализации НЕ копируются энергично (C++-модель неявной инстанциации):
    // они материализуются по требованию при первом доступе и мемоизируются в `desc->methods`
    // (`StructuralInterner::materializeRecordInstanceMembers`, хук в MethodTable::findMethodInfo).
    return placeholderId;
}

TypeId StructuralInterner::materializeRecordInstanceMembers(TypeId id) {
    if (id == INVALID_TYPE_ID || !m_read.store().isRecordType(id)) {
        return id;
    }
    const RecordTypeData* rdata = m_read.store().getTypeDataAs<RecordTypeData>(m_read.store().desugaredTypeId(id));
    if (rdata == nullptr || RecordTypeAccess::templateOf(*rdata) == INVALID_TYPE_ID) {
        return id; // не record-специализация
    }
    const TypeDescriptor* tdesc = m_read.store().descriptorOf(RecordTypeAccess::templateOf(*rdata));
    if (tdesc == nullptr) {
        return id; // шаблон не найден
    }
    TypeDescriptor* desc = m_store.writableDescriptor(id);
    if (desc == nullptr) {
        return id;
    }
    if (desc->specializationKind == TemplateSpecializationKind::kExplicitSpecialization) {
        return id; // явная специализация владеет своим составом членов, шаблон не копируется
    }
    if (!desc->methods.empty()) {
        return id; // memo: члены уже материализованы (повторный доступ не дублирует)
    }
    // Методы специализации — ТЕ ЖЕ объявления шаблона: `MethodInfo` хранит только ИНДЕКСЫ
    // (`CallableId`) в едином реестре ([call.single-entity-and-axes]/D-C2); эффективная сигнатура для инстанса получается
    // подстановкой при проекции `MethodRef` (`substituteRecordInstanceSignature`), а не копией
    // записей в дескриптор.
    desc->methods = tdesc->methods;
    desc->methodAliases = tdesc->methodAliases;
    return id;
}

TypeId StructuralInterner::substituteRecordInstanceSignature(TypeId instanceType, TypeId declaredSignature) {
    if (instanceType == INVALID_TYPE_ID || declaredSignature == INVALID_TYPE_ID) {
        return declaredSignature;
    }
    const RecordTypeData* rdata = m_read.store().getTypeDataAs<RecordTypeData>(m_read.store().desugaredTypeId(instanceType));
    if (rdata == nullptr || RecordTypeAccess::templateOf(*rdata) == INVALID_TYPE_ID) {
        return declaredSignature; // не record-специализация: сигнатура уже эффективна/шаблонная
    }
    const TypeId instanceOfTemplate = RecordTypeAccess::templateOf(*rdata);
    const std::vector<TypeId> params = m_read.store().templateParamsOf(instanceOfTemplate);
    const std::vector<TypeId>& args = RecordTypeAccess::templateArgsOf(*rdata);
    std::vector<std::pair<TypeId, TypeId>> mapping;
    mapping.reserve(std::min(params.size(), args.size()));
    for (std::size_t i = 0; i < params.size() && i < args.size(); ++i) {
        mapping.emplace_back(params[i], args[i]);
    }
    if (mapping.empty()) {
        return declaredSignature;
    }
    return trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, declaredSignature);
}

} // namespace trust
