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
    // Data=1 в Group::kRanges - конкретный структурный диапазон (абстрактный `:Range` - Data=0).
    TypeKind rangeKind = makeTypeKind(Group::kRanges, 1);
    TemplateTypeData data{m_read.getType(type_category::Range), {elementType}};
    // Заголовок диапазона принадлежит реализации абстрактного `:Range` (range.src); include
    // подтягивается fallback'ом preprocIncludesOf, структурный узел своих include не несёт.
    return getOrCreateStructuralType("", rangeKind, {TypeKeyChild{elementType}}, std::move(data));
}

TypeId StructuralInterner::substituteElementParam(TypeId elem, TypeId templateFuncType) {
    const TypeId tmplParam = m_read.getType(type_category::TemplateParam);
    const std::vector<std::pair<TypeId, TypeId>> mapping{{tmplParam, elem}};
    return trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, templateFuncType);
}

TypeId StructuralInterner::instantiateRangeMethod(TypeId objType, TypeId templateFuncType) {
    // Элементный тип: конкретный Range<Elem> → Elem; абстрактный :Range → Any (нет Elem).
    TypeId elem = m_read.store().rangeElementType(objType);
    if (elem == INVALID_TYPE_ID) {
        // Абстрактный :Range → элементный тип не выведен (внутренний sentinel Auto).
        elem = m_read.getType(type_generic::Auto);
    }
    return substituteElementParam(elem, templateFuncType);
}

TypeId StructuralInterner::getOrCreateStringType(TypeId elementType, std::string_view name, bool processPool) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateStringType: element type must not carry type-state flags");
    const TypeId strId = m_read.getType(type::Str);
    EXPECT(strId != INVALID_TYPE_ID && "getOrCreateStringType: abstract builtin :Str must be registered");
    // Владелец факта «семейство» канонизирует элемент САМ: identity (Str, Elem) не должна зависеть от
    // того, пришёл ли элемент алиасом (синтаксический резолв десургает, но подстановка типов — нет).
    const TypeId canonicalElement = getUnqualifiedType(m_read.store().desugaredTypeId(elementType));
    const Group elementGroup = typeGroupOf(canonicalElement);
    TypeKind kind = makeTypeKind(Group::kStrings, 0);
    if (elementGroup == Group::kChars) {
        kind = makeBuiltinTypeKind(Group::kStrings, m_read.store().stringFamilyCodeOf(canonicalElement), TypeClass::kNonTrivial);
    } else if (elementGroup != Group::kTemplateParam) {
        FAULT("getOrCreateStringType: element must be a character family or a template parameter, got '{}'", m_read.printer().typeNameOf(canonicalElement));
    }
    TemplateTypeData data{strId, {canonicalElement}};
    return getOrCreateStructuralType(name, kind, {TypeKeyChild{canonicalElement}}, std::move(data), processPool);
}

TypeId StructuralInterner::instantiateStringMethod(TypeId objType, TypeId templateFuncType) {
    TypeId elem = m_read.store().stringElementType(objType);
    if (elem == INVALID_TYPE_ID) {
        elem = m_read.getType(type_generic::Auto);
    }
    const TypeId elemParam = getOrCreateTemplateParamType("Elem", m_read.getType(type::Str), /*depth=*/0, /*index=*/0);
    const std::vector<std::pair<TypeId, TypeId>> mapping{{elemParam, elem}};
    return trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, templateFuncType);
}

TypeId StructuralInterner::getOrCreateArrayType(TypeId elementType, std::vector<uint64_t> dimensions) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateArrayType: element type must not carry type-state flags");
    // Размерности - часть identity, но НЕ TypeId: они попадают в типизированный
    // ArrayShapeTag (structuralKeyTag), а не в имя записи TypeKeyChild.
    // Data=1 в Group::kContainers - конкретный структурный массив (абстрактный `:Array` - Data=0).
    TypeKind arrayKind = makeTypeKind(Group::kContainers, 1);
    ArrayTypeData data{elementType, dimensions, false, SequenceContainerKind::kArray};
    TypeId id = getOrCreateStructuralType("", arrayKind, {TypeKeyChild{elementType}}, std::move(data));
    // Инклуды контейнера (std::vector/std::array) не зависят от элемента; добавляются при
    // кодогенерации по константности TypeId (resolveCppTypeId), поэтому здесь заголовки не задаём.
    return id;
}

TypeId StructuralInterner::getOrCreateVectorType(TypeId elementType) {
    EXPECT(isUnqualifiedType(elementType) && "getOrCreateVectorType: element type must not carry type-state flags");
    // Тот же Group::kContainers/Data=1; вид различает ArrayShapeTag (R1: один владелец вида — данные типа).
    TypeKind vectorKind = makeTypeKind(Group::kContainers, 1);
    ArrayTypeData data{elementType, {}, false, SequenceContainerKind::kVector};
    return getOrCreateStructuralType("", vectorKind, {TypeKeyChild{elementType}}, std::move(data));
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
    return substituteElementParam(elem, templateFuncType);
}

TypeId StructuralInterner::getOrCreateNativeTemplateType(TypeId templateOf, std::vector<TypeId> args) {
    EXPECT(templateOf != INVALID_TYPE_ID && "getOrCreateNativeTemplateType: abstract native template id is required");
    EXPECT(m_read.store().isNativeTemplateType(m_read.store().desugaredTypeId(templateOf)) &&
           "getOrCreateNativeTemplateType: templateOf must be an abstract native template");
    for (const TypeId c : args) {
        EXPECT(isUnqualifiedType(c) && "getOrCreateNativeTemplateType: template arg must not carry type-state flags");
    }
    // Конкретная инстанциация: Data=1, children = типовые аргументы. Идентичность — ЯЗЫКОВОЙ ключ
    // (абстрактный шаблон + аргументы), НЕ C++-имя (R37, NativeTemplateTag{templateOf}).
    TypeKind kind = makeTypeKind(Group::kNativeTemplate, 1);
    std::vector<TypeKeyChild> children;
    children.reserve(args.size());
    for (const TypeId arg : args) {
        children.push_back(TypeKeyChild{arg});
    }
    NativeTemplateTypeData data{templateOf, std::move(args)};
    return getOrCreateStructuralType("", kind, std::move(children), std::move(data));
}

TypeId StructuralInterner::instantiateArrayMethod(TypeId objType, TypeId templateFuncType) {
    // Элементный тип: конкретный Array<Elem> → Elem; абстрактный :Array → Any (нет Elem).
    TypeId elem = m_read.store().arrayElementType(objType);
    if (elem == INVALID_TYPE_ID) {
        elem = m_read.getType(type_generic::Auto);
    }
    // Единая подстановка типового параметра T→Elem (как instantiateRangeMethod).
    return substituteElementParam(elem, templateFuncType);
}

TypeId StructuralInterner::instantiateNativeTemplateMethod(TypeId objType, TypeId templateFuncType) {
    const TypeId canonical = m_read.store().desugaredTypeId(objType);
    if (!m_read.store().isNativeTemplateType(canonical)) {
        return templateFuncType;
    }
    const std::vector<TypeId>& args = m_read.store().nativeTemplateArgs(canonical);
    // Собственные (named) типовые параметры шаблона в сигнатуре метода/оператора: подстановка по
    // ИНДЕКСУ (`::-`-шаблоны; K→args[0], V→args[1]). Признак named-параметра — заданный `owner`.
    std::vector<TypeId> params;
    collectTemplateParams(m_read, templateFuncType, params);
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
        return trust::substituteTemplateParams(TypeWriteContext{m_read, *this}, bindings, templateFuncType);
    }
    // Абстрактный единичный `TemplateParam` — встроенные контейнеры (Vector/Array/Str/Range/Tensor),
    // чьи `.src`-сигнатуры используют sentinel `TemplateParam`: вид ↔ единственный аргумент.
    if (args.size() != 1) {
        return INVALID_TYPE_ID;
    }
    const TypeId tmplParam = m_read.getType(type_category::TemplateParam);
    TemplateBindings bindings{{tmplParam, false, {args.front()}}};
    return trust::substituteTemplateParams(TypeWriteContext{m_read, *this}, bindings, templateFuncType);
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
    for (const TypeSetBranchData& branch : branches) {
        EXPECT(branch.root != INVALID_TYPE_ID && "getOrCreateTypeSetType: branch start must be resolved to a type");
        EXPECT(isUnqualifiedType(branch.root) && "getOrCreateTypeSetType: branch start must not carry type-state flags");
        if (isStructuralRelation(branch.relation)) {
            // Структурная ветка: образец — запись-КЛАСС (методы как требования) ЛИБО литеральный
            // образец-ТРЕБОВАНИЕ (`RequirementTypeData`, поля/методы в identity).
            const TypeId root = m_read.store().desugaredTypeId(branch.root);
            const bool isRequirement = m_read.store().getTypeDataAs<RequirementTypeData>(root) != nullptr;
            EXPECT((isRequirement || m_read.store().isRecordType(root)) &&
                   "getOrCreateTypeSetType: structural bound pattern must be a record type or a member requirement");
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

TypeId StructuralInterner::getOrCreateRecordTemplateInstance(TypeId templateId, std::vector<TypeId> args) {
    const TypeId tmpl = m_read.store().desugaredTypeId(templateId);
    const std::vector<TypeId> params = m_read.store().templateParamsOf(tmpl);
    EXPECT(!params.empty() && "getOrCreateRecordTemplateInstance: not a record template");
    EXPECT(params.size() == args.size() && "getOrCreateRecordTemplateInstance: template arity mismatch");
    for (const TypeId a : args) {
        EXPECT(isUnqualifiedType(a) && "getOrCreateRecordTemplateInstance: template arg must not carry type-state flags");
    }
    // R26: защита от циклов и лимит глубины. Инстанциация регистрируется в таблице ПОСЛЕ
    // подстановки типов её полей, поэтому самоссылочное поле по значению запрашивает тот же ключ
    // до регистрации — это цикл. Диагностика цикла выдаётся один раз на ключ (R9); повторные
    // запросы того же ключа другими проходами возвращают INVALID без дубля диагностики.
    const std::pair<TypeId, std::vector<TypeId>> instanceKey{tmpl, args};
    if (m_failedInstantiationCycles.contains(instanceKey)) {
        return INVALID_TYPE_ID;
    }
    for (const InstanceFrame& frame : m_instanceStack) {
        if (frame.templateId == tmpl && frame.args == args) {
            m_failedInstantiationCycles.insert(instanceKey);
            diag::reportWithOptions(m_diag, m_opts, diag::DiagId::ParseError, {},
                                    "recursive instantiation of template '{}': its field type is the template's own instantiation",
                                    m_read.printer().typeNameOf(tmpl));
            return INVALID_TYPE_ID;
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
    // Идентичность инстанциации: kind (группа шаблона, Data=1) + children = {templateId} + args.
    // templateId в детях обязателен: иначе Box<Int32> и Pair<Int32> совпали бы по (kind, children).
    std::vector<TypeKeyChild> children;
    children.reserve(args.size() + 1);
    children.push_back(TypeKeyChild{tmpl});
    for (const TypeId arg : args) {
        children.push_back(TypeKeyChild{arg});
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
        // объявления поля (DeclId) — проекция того же объявления шаблона (R14).
        const TypeId substituted = trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, f.type.getTypeId());
        if (substituted == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID; // диагностику выдал вложенный запрос инстанциации (R9/R16)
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
            return INVALID_TYPE_ID; // диагностику выдал вложенный запрос инстанциации (R9/R16)
        }
        bases.push_back(BaseClass{baseType, b.access});
    }

    RecordTypeData data{std::move(fields), {}, tmpl, std::move(args)};
    TypeKind kind = makeTypeKind(typeGroupOf(tmpl), 1);
    const TypeId id = getOrCreateStructuralType("", kind, std::move(children), std::move(data));
    TypeDescriptor* desc = m_store.writableDescriptor(id);
    if (desc == nullptr) {
        return id; // инстанциация - пользовательский структурный тип; сюда попасть не должны
    }
    // desc НЕ держим через вызовы реестра - заполняем локальными копиями (реестр уже не мутируем).
    desc->name = tmplName; // имя для диагностик (в TypeNameIndex не регистрируется)
    desc->baseClasses = std::move(bases);
    // Каноническая record-специализация (templateId, args): неявная инстанциация
    // (TemplateSpecializationKind); явная специализация будет выставляться здесь на этапе S5.
    desc->specializationKind = TemplateSpecializationKind::kImplicitInstantiation;
    // Методы/алиасы специализации НЕ копируются энергично (C++-модель неявной инстанциации):
    // они материализуются по требованию при первом доступе и мемоизируются в `desc->methods`
    // (`StructuralInterner::materializeRecordInstanceMembers`, хук в MethodTable::findMethodInfo).
    return id;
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
    if (!desc->methods.empty()) {
        return id; // memo: члены уже материализованы (повторный доступ не дублирует)
    }
    std::vector<std::pair<TypeId, TypeId>> mapping;
    const TypeId instanceOfTemplate = RecordTypeAccess::templateOf(*rdata);
    const std::vector<TypeId> params = m_read.store().templateParamsOf(instanceOfTemplate);
    const std::vector<TypeId>& args = RecordTypeAccess::templateArgsOf(*rdata);
    mapping.reserve(std::min(params.size(), args.size()));
    for (std::size_t i = 0; i < params.size() && i < args.size(); ++i) {
        mapping.emplace_back(params[i], args[i]);
    }
    // Методы - те же объявления шаблона: подставляется только identity сигнатуры; параметры/defaults
    // и идентичность объявления (DeclId, ключ целевого C++-суффикса) копируются как есть - сам
    // целевой суффикс хранится у владельца (`target`/DeclCppFacts) и резолвится по DeclId.
    std::map<MethodKey, MethodInfo> methods;
    for (const auto& [key, info] : tdesc->methods) {
        std::vector<CallableSignature> substituted;
        substituted.reserve(info.overloads.size());
        for (const CallableSignature& entry : info.overloads) {
            CallableSignature copy = entry;
            copy.signature = trust::substituteTypeParams(TypeWriteContext{m_read, *this}, mapping, entry.signature);
            substituted.push_back(std::move(copy));
        }
        methods[key] = MethodInfo{std::move(substituted), info.isNative};
    }
    desc->methods = std::move(methods);
    desc->methodAliases = tdesc->methodAliases;
    return id;
}

} // namespace trust
