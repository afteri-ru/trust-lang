// Анализ объявления пользовательского Record-типа (Struct/Class): резолв баз, регистрация полей,
// методов и типа. POD-инварианты Struct и ограничения C++-представления проверяются в точке
// объявления ([write-point-check]), а не откладываются до сборки C++.
#include "semantic/core/type_materialization.hpp"
#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/type_attr_check.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/exported_signature_check.hpp"
#include "semantic/decl/pod_predicate.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/core/name_resolution.hpp"
#include "symbols/decl_binders.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/operator_check.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/ref/thread_check.hpp"
#include "diag/diag.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/token.hpp"
#include "ast/binary_op.hpp"
#include "ast/token_base.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/call/method_signatures.hpp"
#include "types/type_id.hpp"
#include "types/call.hpp"
#include "types/type/reference_contract.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"
#include <map>
#include <set>
#include <functional>
#include <algorithm>
#include <string>
#include <tuple>
#include <vector>
#include <cstdio>

namespace trust {

namespace {

// Атрибуты полиморфизма @[virtual@]/@[override@]/@[final@]: маркер виртуального метода (тела
// может и не быть — чисто виртуальный слот абстрактного класса), переопределение виртуального
// метода базы и запрет переопределения. `@[override@]` обязан переопределять ВИРТУАЛЬНЫЙ метод
// базы с той же формой и совпадающей сигнатурой; `@[final@]` требует виртуальности (явной или
// по переопределению) и запрещает переопределение в наследниках. Любая ошибка — явная
// диагностика (AGENTS п.5: без тихого игнора).
struct OverrideInfo {
    bool overridesVirtual = false;
    TypeId finalBaseOwner = INVALID_TYPE_ID;
};

// `findMethodInfo` сам обходит базы (с защитой от циклов) и возвращает тип-владелец объявления,
// поэтому достаточно обойти ПРЯМЫЕ базы — ручной рекурсивный обход дублировал бы поиск.
OverrideInfo collectOverrideInfo(const TypeReadModel& read, const std::vector<BaseClass>& bases, const MethodKey& key, TypeId ft) {
    OverrideInfo info;
    const FunctionIdentity ident = read.identity();
    for (const BaseClass& b : bases) {
        const auto m = read.methods().findMethodInfo(b.type, key);
        if (!m.has_value()) {
            continue;
        }
        for (const CallableOverload& e : m->entries) {
            if (ident.compare(e.signature, {}, ft, {}, IdentityScope::kOverload) != SignatureRelation::kEquivalent) {
                continue;
            }
            if (e.isVirtual) {
                info.overridesVirtual = true;
            }
            if (e.isFinal && info.finalBaseOwner == INVALID_TYPE_ID) {
                info.finalBaseOwner = m->owner != INVALID_TYPE_ID ? m->owner : read.store().desugaredTypeId(b.type);
            }
        }
    }
    return info;
}

void validatePolymorphismAttrs(AnalysisContext& actx, const std::vector<BaseClass>& bases, bool isStruct, const FuncDecl& f) {
    const AttrPool& attrs = actx.ctx().attrs();
    const bool virt = f.has_attr(attrs, attr::Virtual);
    const bool over = f.has_attr(attrs, attr::Override);
    const bool fin = f.has_attr(attrs, attr::Final);
    if (isStruct) {
        if (virt || over || fin) {
            const std::string_view which = over ? attr::Override : (fin ? attr::Final : attr::Virtual);
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeIs, f.range(), which);
        }
        return;
    }
    if (!virt && !over && !fin && bases.empty()) {
        return;
    }
    const TypeId ft = actx.types().buildFuncType(f);
    if (ft == INVALID_TYPE_ID) {
        return; // сигнатура уже диагностирована
    }
    const MethodKey key = methodKeyFromSpelling(f.text());
    const auto& read = actx.ctx().readTypes();
    const OverrideInfo info = collectOverrideInfo(read, bases, key, ft);
    if (over && !info.overridesVirtual) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethod, f.range(), f.text());
    }
    if (info.finalBaseOwner != INVALID_TYPE_ID) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodIsFinal, f.range(), f.text(), f.text(),
                                      read.printer().typeNameOf(info.finalBaseOwner));
    }
    if (fin && !virt && !over && !info.overridesVirtual) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFinalMethod, f.range(), f.text());
    }
}

// Прямой повтор базы в списке (`:A, :A`): C++ отвергает один и тот же класс как прямую базу
// дважды — НЕЗАВИСИМО от `@[virtual@]` (`struct D : virtual A, virtual A {}` тоже ошибка:
// «base class 'A' specified more than once as a direct base class»). Возвращает true, если повтор найден.
bool reportDuplicateDirectBases(AnalysisContext& actx, const std::vector<BaseClass>& bases, const RecordDecl& rec) {
    const auto& read = actx.ctx().readTypes();
    std::map<TypeId, int> seen;
    bool found = false;
    for (const BaseClass& b : bases) {
        const TypeId bt = read.store().desugaredTypeId(b.type);
        if (++seen[bt] == 2) { // ровно на втором вхождении — один отчёт на тип
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateDirectBase, rec.range(), read.printer().typeNameOf(bt));
            found = true;
        }
    }
    return found;
}

// Ромбовидное наследование: база, достигаемая более одного раза по НЕ-виртуальным путям, даёт
// дубликат под-объекта (в C++ — неоднозначность). Виртуальная база (`@[virtual@]`) учитывается
// ОДИН раз на весь обход (под-объект общий на всю иерархию). Диагностика — для каждой базы
// с multiplicity > 1. Цикл (диагностируется отдельно) не должен зациклить обход — глубина ограничена.
void reportRepeatedBases(AnalysisContext& actx, const std::vector<BaseClass>& bases, const RecordDecl& rec, std::string_view recName) {
    const auto& read = actx.ctx().readTypes();
    std::map<TypeId, int> counts;
    std::set<TypeId> virtualSeen;
    std::function<void(TypeId, int)> visit = [&](TypeId t, int depth) {
        constexpr int kMaxDepth = 512;
        if (depth > kMaxDepth) {
            return; // защита от цикла наследования (цикл диагностируется отдельно)
        }
        counts[t] += 1;
        for (const BaseClass& b : read.store().basesOf(t)) {
            const TypeId bt = read.store().desugaredTypeId(b.type);
            if (b.isVirtual && !virtualSeen.insert(bt).second) {
                continue; // виртуальный под-объект уже учтён
            }
            visit(bt, depth + 1);
        }
    };
    for (const BaseClass& b : bases) {
        const TypeId bt = read.store().desugaredTypeId(b.type);
        if (b.isVirtual && !virtualSeen.insert(bt).second) {
            continue;
        }
        visit(bt, 0);
    }
    for (const auto& [t, c] : counts) {
        if (c > 1) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRepeatedBaseClass, rec.range(), read.printer().typeNameOf(t), recName);
        }
    }
}

} // namespace

/// Отношение условия тела шаблона по оператору проверки типа (`~`/`~~`/`<~`/`<~~`); строгая полевая
/// форма (`~~~`) границей не является ([type-param.bound-single-clause]) — как условие тела не регистрируется.
inline BoundRelation boundRelationOfTypeCheckOp(BinaryOp op) {
    switch (op) {
    case BinaryOp::TypeInherits:
        return BoundRelation::kNominal;
    case BinaryOp::TypeFields:
        return BoundRelation::kFields;
    case BinaryOp::TypeIface:
        return BoundRelation::kIfaceLoose;
    case BinaryOp::TypeIfaceStrict:
        return BoundRelation::kIfaceStrict;
    default:
        FAULT("body condition: '{}' is not a bound-relation operator", static_cast<int>(op));
    }
}

namespace {

/// Ведущий базовый инициализатор конструктора — оператор-выражение `:Base(args);` (prefix type-call).
bool isBaseInitStatement(const AstNodePtr& node) {
    if (!node || node->kind() != ParserToken::Kind::DictLiteral) {
        return false;
    }
    const auto& dl = static_cast<const DictLiteralNode&>(*node);
    return dl.prefix && dl.m_type != nullptr;
}

/// Короткое имя базы из оператора `:Base(args)` (без сигла и квалификации).
std::string baseInitName(const AstNodePtr& node) {
    const auto& dl = static_cast<const DictLiteralNode&>(*node);
    if (!dl.m_type) {
        return {};
    }
    return std::string(utils::shortNameOf(utils::stripTypeSigil(requiredText(*dl.m_type))));
}

} // namespace

void DeclAnalyzer::analyzeRecordDecl(Binary& binary_node) {
    auto* right = binary_node.m_right.get();
    EXPECT(right && right->kind() == ParserToken::Kind::StructDecl && "analyzeRecordDecl: RHS must be RecordDecl");
    auto& rec = static_cast<RecordDecl&>(*right);
    const MapperRange decl_range = binary_node.range();
    // Экспортируемость вычисляется ДО входа в класс-скоуп (внутри он уже не top-level).
    const bool exported = semantic::isExportedTopLevel(m_actx);
    const std::string rec_name = std::string(rec.text());
    if (rec_name.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRecordType, decl_range);
        return;
    }
    if (semantic::isGlobalTypeNameInScope(m_actx, rec_name) && utils::shortNameOf(utils::stripTypeSigil(rec_name)) == type_category::Function) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameFunction, decl_range);
        return;
    }

    TypeSystem& reg = m_actx.registry();
    // Record-тип не несёт нативного протокола: метка на имени (`: @[coroutine@] Name ::= ...`) не реализуема.
    semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&rec, &binary_node, binary_node.m_left.get()}, "record type '" + rec_name + "'");
    if (!semantic::checkTypeNameConflictsWithNamespace(m_actx, rec_name, decl_range)) {
        return;
    }
    // Роли scope-пути объявления фиксируются ДО входа в класс-скоуп (иначе путь включал бы сам record).
    const std::vector<TypeScopeRole> declarationRoles = m_actx.namespaces().namespaceRoles();
    // Storage-ключ имени типа вычисляется ДО входа в класс-скоуп: private-контекст `__::`
    // относится к объявлению, а не к вложенному scope тела record.
    const auto rec_storage_keys = m_actx.types().typeStorageKeys(binary_node, rec_name);
    const StorageKey rec_storage_key = rec_storage_keys.front();
    // Binder-контекст класса: методы record-шаблона используют типовые параметры КЛАССА.
    const TemplateBinders classBinders = bindersOf(rec.m_templateParams);

    // Класс-скоуп открывается ДО резолва баз: типовые параметры шаблона (`<T>`) должны быть
    // видны и в базах (`:Base<:T>`), и в членах. Закрывается после регистрации/методов.
    m_core.enterScope(rec);

    // Типовые параметры класса регистрируются в класс-скоупе отдельными идентификаторами
    // (Group::kTemplateParam), чтобы поля/методы `: T` резолвились, а при инстанциации
    // подставлялись конкретным аргументом.
    const bool isTemplate = rec.m_templateParams.has_value();
    // Pack-параметры пользовательских record/class-шаблонов не поддержаны: поля/методы
    // с пакетом не инстанцируются. Явная ошибка (до регистрации параметров в скоупе).
    if (isTemplate) {
        for (const auto& p : *rec.m_templateParams) {
            if (p && p->is<TemplateParam>() && p->as<TemplateParam>()->isTypePack) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeParameterPacksIn, p->range());
                m_core.exitScope();
                return;
            }
        }
    }
    // Группа (Struct/Class) — по маркерам баз: маркеры распознаются по тексту имени
    // (резолв не требуется). Struct (POD) не может наследовать — ни класс-маркер, ни базовый тип.
    Group group = Group::kClassDefs;
    {
        bool structMarker = false;
        bool classMarker = false;
        bool hasNonMarkerBase = false;
        for (const auto& b : rec.m_baseTypes) {
            if (!b.type) {
                continue;
            }
            std::string base_name{utils::stripTypeSigil(requiredText(*b.type))};
            if (base_name == type_category::Struct) {
                structMarker = true;
            } else if (base_name == type_category::Class) {
                classMarker = true;
            } else {
                hasNonMarkerBase = true;
            }
        }
        if (structMarker && (classMarker || hasNonMarkerBase)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructIsPod, decl_range, rec_name);
            m_core.exitScope();
            return;
        }
        group = structMarker ? Group::kStructs : Group::kClassDefs;
    }
    if (rec.has_attr(m_actx.ctx().attrs(), attr::EnableSharedFromThis) && (group == Group::kStructs || !rec.hasBody())) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEnableSharedFromThisStruct, decl_range);
        m_core.exitScope();
        return;
    }

    // Record-тип регистрируется неполным до разбора тела (owner-scoping, C++-модель
    // TemplateTypeParmDecl). Имя record-типа видно в собственном теле (self-ссылка
    // `:Node ::= :Class{ next : shared<Node> }`) и служит точкой доопределения для forward'ов.
    // Тип неполон (complete=false) до defineRecord ниже.
    const bool hasTrust = !binary_node.m_trust.empty();
    // Явная ПОЛНАЯ специализация шаблона (`:Box<:Int32> ::= …`): номинальный тип, чья идентичность
    // совпадает с инстанциацией `(первичный шаблон, аргументы-паттерны)`; имя НЕ регистрируется
    // (номинал выражается шаблоном+аргументами). Перекрытие/порядок (частичная) — вне этой ветки.
    const bool isSpecialization = rec.isSpecialization();
    TypeId rec_id = INVALID_TYPE_ID;
    if (isSpecialization) {
        const std::optional<TypeId> primaryOpt = m_actx.types().lookupTypeName(rec_name);
        if (!primaryOpt.has_value() || !reg.read().store().isRecordTemplate(*primaryOpt)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSpecializationNoPrimary, decl_range, rec_name);
            m_core.exitScope();
            return;
        }
        const TypeId primary = *primaryOpt;
        const std::size_t expected = reg.read().store().templateParamsOf(primary).size();
        std::vector<TypeId> patternArgs;
        patternArgs.reserve(rec.specializationArgs()->size());
        bool argsOk = true;
        for (const auto& p : *rec.specializationArgs()) {
            if (!p) {
                argsOk = false;
                continue;
            }
            const std::optional<TypeId> a = m_actx.types().resolveTypeRef(*p);
            if (!a.has_value() || *a == INVALID_TYPE_ID) {
                argsOk = false;
                patternArgs.push_back(INVALID_TYPE_ID);
                continue;
            }
            patternArgs.push_back(getUnqualifiedType(*a));
        }
        if (!argsOk || patternArgs.size() != expected) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateExpects, decl_range, rec_name, expected, patternArgs.size());
            m_core.exitScope();
            return;
        }
        rec_id = reg.interner().getOrCreateRecordSpecialization(primary, std::move(patternArgs));
    } else {
        rec_id = reg.registrar().declareRecord(rec_name, group, isTemplate, decl_range, hasTrust, rec_storage_key);
        if (rec_id != INVALID_TYPE_ID && binary_node.visibility == AstNodeBase::Visibility::Protected) {
            reg.registrar().markProtected(rec_id);
        }
        if (rec_id == INVALID_TYPE_ID) {
            m_core.exitScope();
            return; // дубликат/конфликт имени - диагностику сформировал реестр
        }
        m_actx.types().aliasTypeKeys(rec_id, rec_storage_keys, decl_range);
    }
    // Идентичность типа на УЗЛЕ-объявлении (RecordDecl) — для проверки доступа к членам из
    // контекста тела класса (`NamespaceScope::currentTypeBodyId`).
    materializeResolvedTypeId(rec, rec_id);
    if (rec_id != INVALID_TYPE_ID) {
        // Якорь объявления доступен уже в теле типа: конструктор по injected-class-name резолвится
        // внутри собственных методов до завершения регистрации имени (completeForwardTypeName).
        reg.registrar().setTypeDeclaration(rec_id, declarationIdOf(rec));
        reg.registrar().setScopeRoles(rec_id, declarationRoles);
    }
    // `@[final@]` на типе — семантический факт (наследование запрещено); читается проверкой баз.
    if (rec.has_attr(m_actx.ctx().attrs(), attr::Final)) {
        reg.registrar().markFinal(rec_id);
    }

    // Типовые параметры объявляются в класс-скоупе (одно имя в РАЗНЫХ шаблонах не конфликтует),
    // чтобы поля/методы `: T` резолвились, а при инстанциации подставлялись аргументами по позиции.
    std::vector<TypeId> templateParams;
    if (isTemplate) {
        templateParams.reserve(rec.m_templateParams->size());
        std::size_t idx = 0;
        for (const auto& p : *rec.m_templateParams) {
            const std::size_t paramIndex = idx++;
            if (!p) {
                continue;
            }
            // VALUE-параметр (`<N:Int32>`) — НЕ граница: значение своего типа (NTTP, как у функций).
            // Ограничение `T:Bound` у record/class-шаблонов — ГРАНИЦА (входит в identity параметра),
            // интернируется ЕДИНЫМ путём `templateParamTypeId`; проверяется при инстанциации.
            std::optional<TypeId> valueType;
            if (p->is<TemplateParam>() && p->as<TemplateParam>()->m_type) {
                valueType = semantic::valueTemplateParamType(m_actx.types(), *p->as<TemplateParam>());
                if (valueType.has_value()) {
                    // Признак value-параметра для кодогена (шапка `int32_t N`, без `requires`) —
                    // тот же флаг, что у функций (semantic/decl/func_signature_check).
                    p->as<TemplateParam>()->isValueTemplateParam = true;
                }
            }
            // В список параметров шаблона параметр входит маркером (участвует в арности/идентичности
            // инстансации: `Box<5>` ≠ `Box<6>`); в скоупе тела — символ ЗНАЧЕНИЯ для value-параметра.
            // Параметр с границей (`<T:Integer>`) отличается по identity — тот же путь, что у функций.
            const bool genericParam = p->is<TemplateParam>() && !valueType.has_value();
            const TypeId pt = genericParam
                                  ? semantic::templateParamTypeId(m_actx.types(), m_actx.registry(), *p->as<TemplateParam>(), /*owner=*/rec_id, /*depth=*/0,
                                                                  /*index=*/paramIndex)
                                  : reg.interner().getOrCreateTemplateParamType(requiredText(*p), /*owner=*/rec_id, /*depth=*/0, /*index=*/paramIndex);
            templateParams.push_back(pt);
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            ps.type = QualType::fromTypeId(valueType.value_or(pt));
            ps.decl = p.get();
            ps.storage = Storage::Local;
            m_actx.symbols().declare(ps);
        }
        reg.registrar().setRecordTemplateParams(rec_id, std::move(templateParams));
    }

    // Базовые типы: `:Class` (корень) и/или пользовательские Class-типы (наследование). Абстрактные маркеры
    //    (:Struct/:Class/:Any) в baseClasses НЕ попадают (в C++ не эмитятся). Шаблонные базы
    //    (`:Base<:T>`) резолвятся через resolveTypeRef (инстанциация с типовым параметром в аргументе).
    std::vector<BaseClass> bases;
    for (const auto& b : rec.m_baseTypes) {
        if (!b.type) {
            continue;
        }
        std::string base_name{utils::stripTypeSigil(requiredText(*b.type))};
        if (base_name == type_category::Struct || base_name == type_category::Class) {
            continue; // маркер - уже обработан в пре-скане определения группы
        }
        const TypeId tid = semantic::resolveBaseTypeRef(m_actx, *b.type, base_name);
        if (tid == INVALID_TYPE_ID) {
            m_core.exitScope();
            return;
        }
        // Единая матрица применимости: база — носитель BaseClass (допускает `@[virtual@]`,
        // прочие атрибуты на базе — ошибка, не тихий игнор).
        semantic::checkAttrApplicability(m_actx.ctx(), {b.type.get()}, semantic::AttrCarrier::BaseClass);
        // База — пользовательский целочисленный record-класс ИЛИ нативный класс/шаблон-класс
        // (последнее позволяет расширять нативный базовый класс, напр. абстрактную задачу потока),
        // ЛИБО явно объявленный класс-исключение (`:std::exception`, Group kExceptions).
        // Последнее — ЯВНОЕ объявление иерархии из статической типизации: класс-ошибка
        // указывает своего родителя, компилятор не выводит родство сам (зеркало C++-базы
        // `struct MyErr : std::runtime_error`). Тогда `throw MyErr` бросается КАК ЕСТЬ и типизированный
        // `catch(e:MyErr)`/`catch(e:std::exception)` срабатывает.
        const bool recordBase = reg.read().store().isRecordType(tid);
        const bool nativeBase = reg.read().store().isNativeClassType(tid) || reg.read().store().isNativeTemplateType(tid);
        const bool exceptionBase = reg.read().groupOf(tid) == Group::kExceptions;
        if (!recordBase && !nativeBase && !exceptionBase) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBase, b.type->range(), base_name);
            m_core.exitScope();
            return;
        }
        if (recordBase && !reg.read().store().isClassType(tid)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructIs, b.type->range(), base_name);
            m_core.exitScope();
            return;
        }
        if (reg.read().store().isFinalType(tid)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseIsFinal, b.type->range(), base_name);
            m_core.exitScope();
            return;
        }
        bases.push_back(BaseClass{tid, b.access, b.isVirtual});
    }

    // Прямой повтор базы (`:A, :A`) — недопустим в C++ независимо от `@[virtual@]`.
    // Если найден — ромб-проверка не запускается (класс уже недействителен), чтобы не дублировать диагностику.
    if (!reportDuplicateDirectBases(m_actx, bases, rec)) {
        reportRepeatedBases(m_actx, bases, rec, rec_name);
    }

    // Определение record-типа: forward (`:Name ::= :Base ...;` → C++ incomplete `struct c_Name;`,
    // членов нет); engaged - полное определение. `members` - единый доступ к членам (пустой для forward).
    std::vector<AstNodePtr> noMembers;
    std::vector<AstNodePtr>& members = rec.body() ? *rec.body() : noMembers;

    // Атрибуты полиморфизма @[virtual@]/@[override@]/@[final@] на самом типе отвергает единая
    // матрица применимости (носитель Type); на членах-методах их проверяет validatePolymorphismAttrs.
    for (const auto& member : members) {
        if (member && member->kind() == ParserToken::Kind::FuncDecl) {
            validatePolymorphismAttrs(m_actx, bases, group == Group::kStructs, static_cast<const FuncDecl&>(*member));
        }
    }

    // Вложенные объявления ТИПОВ в теле класса (`:Type ::= (...):Enum;` / `:Type ::= :Base{...};`):
    // ведущее `:` — маркер ВЛОЖЕННОГО типа (отличает от полей/методов; в имя не входит). Тип
    // регистрируется в области владельца: короткое имя `Type` внутри тела и `Class::Type` снаружи.
    for (auto& member : members) {
        if (!member || member->kind() != ParserToken::Kind::TypeDecl) {
            continue;
        }
        m_core.analyzeNode(member);
        // Внешняя адресация `Class::Type` / `Class::Type.MEMBER`: символ вложенного типа объявляется
        // в КОРНЕ под квалифицированным именем — символы класс-скоупа не переживают выход из тела
        // (как статический член, `declareGlobal`).
        Binary* def = member->as<Binary>();
        AstNodeBase* left = (def != nullptr) ? def->m_left.get() : nullptr;
        const auto* ident = (left != nullptr) ? left->as<IdentName>() : nullptr;
        if (ident == nullptr || ident->resolvedTypeId == INVALID_TYPE_ID) {
            continue;
        }
        Symbol qualified;
        qualified.name = stableSymbolName(m_actx.types().qualifiedTypeName(requiredText(*left)));
        qualified.type = QualType::fromTypeId(ident->resolvedTypeId);
        qualified.decl = member.get();
        m_actx.symbols().declareGlobal(qualified);
    }

    // Значения по умолчанию полей.
    // Struct (POD): default ЗАПРЕЩЁН (NSDMI делает тип нетривиальным) - допустимо только
    //      `:= _` (без значения) → `T c_field;`; `:= ...` для поля недопустим (поля не
    //      предобъявляются).
    //    Class: значение НЕ проверяется - `:= <value>` (default) и `:= _` (без значения) допустимы.
    const bool isStruct = (group == Group::kStructs);
    std::vector<TupleElementData> fields;
    for (auto& member : members) {
        if (!member || member->kind() != ParserToken::Kind::VarDecl) {
            continue;
        }
        auto& vd = static_cast<VarDecl&>(*member);
        // Статический член `@::name` (маркер содержит '::'): не поле формы, а статический член типа.
        // `analyzeNode` раскрывает `@::` → `ns::Type::name`, материализует тип/символ. Тип берём из
        // символа (как у полей), но в `fields` НЕ кладём (иначе ICE emitCppClass).
        if (utils::isStaticName(vd.text())) {
            m_core.analyzeNode(member);
            const Symbol* s = m_actx.symbols().lookupCurrent(vd.text());
            const QualType memberType = (s != nullptr) ? s->type : QualType{};
            if (!memberType.isValid()) {
                continue; // диагностика выдана анализатором переменной
            }
            // `@[comptime@]`-СТАТИЧЕСКИЙ член: компиляционная константа → C++ `static constexpr`
            // (значение inline в теле типа; отдельного out-of-class определения нет). Обязан иметь
            // значение. Условие на типовой параметр регистрируется как факт объявления шаблона ([type-param.bound-single-clause]):
            // тело анализируется ОДИН раз, поэтому проверка пересчитывается при инстанцировании.
            if (vd.has_attr(m_actx.ctx().attrs(), attr::Comptime)) {
                if (vd.initKind() != VarInitKind::Initialized || !vd.m_initializer) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstantField, vd.range(), vd.text());
                    continue;
                }
                if (const auto* tc = vd.m_initializer->is<Binary>() ? vd.m_initializer->as<Binary>() : nullptr;
                    tc != nullptr && isTypeCheckOp(tc->m_op) && tc->m_right) {
                    const TypeId candRaw = tc->lhsType.getTypeId();
                    const TypeId candD = (candRaw == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.read().store().desugaredTypeId(candRaw);
                    const auto* tp = (candD == INVALID_TYPE_ID) ? nullptr : reg.read().store().getTypeDataAs<TemplateParamTypeData>(candD);
                    if (tp != nullptr && tp->owner == rec_id) {
                        if (auto pat = m_actx.types().resolveTypeRef(*tc->m_right)) {
                            reg.addTemplateCondition(rec_id, TemplateCondition{boundRelationOfTypeCheckOp(tc->m_op), candD, *pat});
                        }
                    }
                }
            }
            // `@[export@]` статического данного (P2-3): публикуем C++-символ владельца под выбранным
            // именем. Допустимы ТОЛЬКО value-типы (ссылка утекла бы за время жизни объекта) и
            // immutable (const) данные — иначе дефект адресуемости/мутабельности ABI.
            if (vd.has_attr(m_actx.ctx().attrs(), attr::Export)) {
                // Допустимы value-типы и ВЛАДЕЮЩИЕ ссылки (shared/unique — живут по RAII, их
                // static-хранение безопасно). НЕвладеющие ссылки (ptr/ref/rref/mptr/weak) утекали
                // бы за время жизни объекта — запрет остаётся (P2-3).
                const std::optional<RefType> exportRefKind = typeRefOf(memberType.getTypeId());
                const bool owningRef = !exportRefKind.has_value() || referenceContractOf(*exportRefKind).has(kCapStrongOwner);
                if (!owningRef) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticExportRef, vd.range(), vd.text());
                    continue;
                }
                if (!memberType.isConst()) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticExportMut, vd.range(), vd.text());
                    continue;
                }
            }
            // Адресация `Type::name` (канон): символ статического члена обязан быть виден по
            // квалифицированному имени вне тела типа — как у нативного класса (`declareGlobal`).
            if (s != nullptr) {
                m_actx.symbols().declareGlobal(*s);
            }
            vd.inferredType = memberType; // кодоген: тип `static`-объявления/определения
            vd.m_nativeOwner = rec_id;    // owner-projection `<Cpp>::<member>`
            MethodKey skey = methodKeyFromSpelling(std::string(vd.text()));
            skey.isStatic = true;
            if (!m_actx.ctx().readTypes().methods().hasOwnMemberName(rec_id, skey)) {
                const TypeId memberFn = m_actx.registry().interner().getOrCreateFunctionType(memberType.getTypeId(), {});
                m_actx.registry().methods().addMethod(rec_id, skey, memberFn, vd.declId(), {}, {}, {}, Visibility::Public);
            }
            continue;
        }
        if (vd.bindsNativeCpp()) {
            // `@[export@]` на поле отвергает ЕДИНАЯ матрица (носитель Field): поле-натив-импорт не доходит
            // до var_decl_analyzer (analyzeNode пропускается), поэтому вызываем матрицу здесь.
            // Собственное правило — нативный ИМПОРТ (`:= %cpp`) на поле: C++-декларация члена приходит из
            // заголовка владельца, отдельного символа у поля нет. Экспорт уже отвергнут матрицей — не дублируем.
            const bool exportOnField = vd.has_attr(m_actx.ctx().attrs(), attr::Export);
            semantic::checkAttrApplicability(m_actx.ctx(), {&vd}, semantic::AttrCarrier::Field);
            if (!exportOnField) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIsNot, vd.range(), vd.text());
            }
            continue;
        }
        if (vd.initKind() == VarInitKind::Forward) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticField, vd.range(), vd.text(), vd.text());
            continue;
        }
        const bool noDefault = vd.initKind() != VarInitKind::Initialized;
        if (isStruct && !noDefault) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructFieldMust, vd.range(), vd.text(), vd.text());
            continue;
        }
        m_core.analyzeNode(member);
        const Symbol* s = m_actx.symbols().lookupCurrent(vd.text());
        const QualType fstate = (s != nullptr) ? s->type : QualType{};
        const TypeId ft = fstate.getTypeId();
        if (ft == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFieldOf, vd.range(), vd.text(), rec_name);
            continue;
        }
        // Зависимое представление (`@[dependent@]`) не может быть полем: поле переживает владельца.
        const AstNodeAttr* fieldTypeAttr = vd.m_type ? vd.m_type->as_attr() : nullptr;
        if (hasDependentAnnotation(vd, fieldTypeAttr, m_actx.ctx().attrs())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDependent, vd.range(), vd.text(), rec_name);
            continue;
        }
        // Нативные сырые виды (`ptr`/`ref`/`rref`) как поле trust-класса запрещены:
        // сырая ссылка может пережить владельца (fail-closed; безопасные замены — в диагностике).
        const std::optional<RefType> ftRef = typeRefOf(ft);
        if (ftRef.has_value() && isViewRefKind(*ftRef)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeReferenceField, vd.range(), vd.text(), rec_name);
            continue;
        }
        // Константность ОБЪЯВЛЕННОГО поля сохраняется в QualType (TupleElementData::type) и
        // доезжает до типизации доступа/кодогенерации. Ограничения C++-представления:
        //   * Struct (POD) с const-членом не является тривиально конструируемым -> запрет;
        //   * const-поле Class обязано иметь инициализатор (NSDMI), иначе C++ не соберётся;
        //   * const-массив-поле не имеет формы NSDMI в текущем кодогене -> запрет.
        if (fstate.isConst()) {
            if (isStruct) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStruct, vd.range(), vd.text());
                continue;
            }
            if (noDefault) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstantField, vd.range(), vd.text());
                continue;
            }
            if (reg.read().store().isArrayType(ft)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstant, vd.range(), vd.text());
                continue;
            }
        }
        // Struct — строго POD: поле с ЗАВЕДОМО не-POD типом (класс, ссылка, строка, Any, массив)
        // отвергается семантикой в точке объявления ([write-point-check]) вместо ошибки C++ static_assert. Предикат
        // частичный ([fact.delegated]): неизвестные/нативные типы остаются вердикту целевого static_assert.
        if (isStruct && semantic::isDefinitelyNonPodFieldType(ft, reg.read())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructField, vd.range(), vd.text());
            continue;
        }
        // Ведущая '.' у экземплярного члена (`.a`) — СИНТАКСИЧЕСКИЙ маркер, не часть имени:
        // хранимое/C++-имя поля — bare (срез единым `stripMemberDotSigil`). Иначе имя манглируется
        // (`u_2e61`), а доступ `x.a` не находит поле (TL-0114).
        fields.push_back(TupleElementData{std::string(utils::stripMemberDotSigil(vd.text())), fstate, vd.visibility, vd.declId()});
    }

    // `member = value` в теле класса — ПРИСВАИВАНИЕ существующему члену, а не объявление (концепция
    // языка: `:=` объявляет, `=` присваивает). Конвертер кладёт такой член узлом AssignOp; циклы
    // объявлений выше его не обрабатывают, и без диагностики член МОЛЧА терялся ([diag.fail-closed]: fallback запрещён).
    // Присваивание/override существующего (наследованного поля / статического члена) пока не
    // реализовано — явная ошибка с подсказкой на `:=`.
    for (const auto& member : members) {
        if (!member || member->kind() != ParserToken::Kind::AssignOp) {
            continue;
        }
        const auto* assign = member->as<Binary>();
        const AstNodeBase* target = (assign != nullptr) ? assign->m_left.get() : nullptr;
        const std::string name = (target != nullptr) ? std::string(requiredText(*target)) : std::string();
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMemberEquals, member->range(), name);
    }

    // Default-конструируемость (факт `types` для семантической диагностики наследников):
    // у не-шаблонного trust-класса — конструктор с 0 обязательных параметров, либо конструкторов
    // нет и все базы default-конструируемы. Нативные/шаблонные без вердикта (Unknown → C++).
    if (!isTemplate && !isSpecialization && rec.hasBody() && rec_id != INVALID_TYPE_ID) {
        bool hasCtor = false;
        bool hasZeroArgCtor = false;
        for (const auto& member : members) {
            if (!member || !member->is<FuncDecl>()) {
                continue;
            }
            const auto& ctor = *member->as<FuncDecl>();
            if (methodKeyFromSpelling(ctor.text()).name != rec_name) {
                continue;
            }
            hasCtor = true;
            if (callableParamInfo(ctor).requiredCount() == 0) {
                hasZeroArgCtor = true;
            }
        }
        DefaultConstructibility dc = DefaultConstructibility::Constructible;
        if (hasCtor) {
            dc = hasZeroArgCtor ? DefaultConstructibility::Constructible : DefaultConstructibility::NotConstructible;
        } else {
            bool anyNot = false;
            bool anyUnknown = false;
            for (const BaseClass& base : bases) {
                const DefaultConstructibility bdc = reg.read().store().defaultConstructibilityOf(base.type);
                if (bdc == DefaultConstructibility::NotConstructible) {
                    anyNot = true;
                    break;
                }
                if (bdc == DefaultConstructibility::Unknown) {
                    anyUnknown = true;
                }
            }
            dc = anyNot ? DefaultConstructibility::NotConstructible : (anyUnknown ? DefaultConstructibility::Unknown : DefaultConstructibility::Constructible);
        }
        reg.registrar().setDefaultConstructibility(rec_id, dc);
        // Базы, инициализируемые ведущими `:Base(args);` каждого конструктора (сканирование до
        // анализа тел: имя базы резолвится по типу). Проверка — на КАЖДЫЙ конструктор.
        std::vector<std::vector<std::string>> ctorBaseInits;
        for (const auto& member : members) {
            if (!member || !member->is<FuncDecl>()) {
                continue;
            }
            const auto& ctor = *member->as<FuncDecl>();
            if (methodKeyFromSpelling(ctor.text()).name != rec_name) {
                continue;
            }
            const auto* body = ctor.body();
            if (body == nullptr) {
                continue;
            }
            std::vector<std::string> names;
            for (const auto& stmt : *body) {
                if (!isBaseInitStatement(stmt)) {
                    break;
                }
                names.push_back(baseInitName(stmt));
            }
            ctorBaseInits.push_back(std::move(names));
        }
        const auto ctorInitializesBase = [](const std::vector<std::string>& names, const std::string& shortBase) {
            return std::find(names.begin(), names.end(), shortBase) != names.end();
        };
        // Заранее (до C++): база без default-конструктора обязана быть инициализирована
        // ведущим `:Base(args);` КАЖДОГО конструктора — иначе явная диагностика с рецептом.
        for (const BaseClass& base : bases) {
            if (reg.read().store().defaultConstructibilityOf(base.type) == DefaultConstructibility::NotConstructible) {
                const std::string baseName = reg.printer().typeNameOf(base.type);
                const std::string shortBase = std::string(utils::shortNameOf(baseName));
                const bool allConstructorsInit =
                    !ctorBaseInits.empty() && std::all_of(ctorBaseInits.begin(), ctorBaseInits.end(),
                                                          [&](const std::vector<std::string>& names) { return ctorInitializesBase(names, shortBase); });
                if (!allConstructorsInit) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseNoDefaultConstructor, decl_range, baseName, rec_name);
                }
            }
        }
    }

    // Список баз сохраняем для валидации базовых инициализаторов конструктора (bases уходит в defineRecord).
    const std::vector<TypeId> rec_bases = [&]() {
        std::vector<TypeId> out;
        out.reserve(bases.size());
        for (const BaseClass& b : bases) {
            out.push_back(b.type);
        }
        return out;
    }();

    // Форма типа: forward (`struct c_Name;`) доопределяется телом; специализация — форма на уже
    // созданном (интернированном по `(шаблон, аргументы)`) типе, имя при этом не регистрируется.
    if (rec.hasBody()) {
        // `@[dependent@]` на пользовательском record/классе — тот же контракт по TypeId.
        if (rec.has_attr(m_actx.ctx().attrs(), attr::Dependent) && rec_id != INVALID_TYPE_ID) {
            m_actx.registry().annotations().markDependentType(m_actx.ctx().readTypes().store().desugaredTypeId(rec_id));
        }
        // `@[container@]` — только на шаблоне: элементы читаются из типовых аргументов инстанса.
        if (rec.has_attr(m_actx.ctx().attrs(), attr::Container)) {
            if (isTemplate && rec_id != INVALID_TYPE_ID) {
                m_actx.registry().annotations().markContainerType(m_actx.ctx().readTypes().store().desugaredTypeId(rec_id));
            } else {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, decl_range, rec_name);
            }
        }
        // `@[ref_contract]` — только на импортируемом шаблоне/классе (`::-`), не на record.
        if (rec.has_attr(m_actx.ctx().attrs(), attr::RefContract)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractRestricted, decl_range, rec_name);
        }
        if (isSpecialization) {
            reg.registrar().defineRecordInstance(rec_id, std::move(fields), std::move(bases));
        } else if (reg.registrar().defineRecord(rec_name, group, std::move(fields), std::move(bases), decl_range, hasTrust, rec_storage_key) ==
                   INVALID_TYPE_ID) {
            m_core.exitScope();
            return; // дубликат/расхождение - диагностику сформировал реестр
        }
    }

    if (exported && !isSpecialization) {
        semantic::checkDeclarationExportVisibility(m_actx, rec_id, decl_range, "record type '" + rec_name + "'");
    }

    // Системное имя текущего объекта `$0` (лексер: токен ARGUMENT) в телах методов. Тип - сам
    // record-тип; кодоген эмитит приёмник метода (`(*this)`). Вне метода `$0` недопустим.
    {
        Symbol selfSym;
        selfSym.name = stableSymbolName("$0");
        selfSym.type = QualType::fromTypeId(rec_id);
        selfSym.storage = Storage::Local;
        m_actx.symbols().declare(selfSym);
    }

    // Методы и операторы record-типа. Операторы (системные dunder-имена): перегрузка — набор
    // сигнатур; дубль определяется по эффективной сигнатуре (dunder-имя + типы параметров) до addMethod.
    //
    // ФАЗА 1 — регистрация сигнатур членов в MethodTable ДО анализа тел: самовызов метода
    // (`self.m()` из тела `m`) резолвится так же, как у свободной функции (её символ регистрируется
    // до тела). Типы сигнатуры материализуются здесь же (неразрешённая аннотация — обычная
    // диагностика, не ICE). Единственный владелец регистрации ([fact.owner]): фаза тел её НЕ повторяет.
    for (auto& member : members) {
        if (!member) {
            continue;
        }
        if (member->kind() != ParserToken::Kind::FuncDecl) {
            if (member->kind() == ParserToken::Kind::VarDecl) {
                auto& vd = static_cast<VarDecl&>(*member);
                const std::string raw{requiredText(*member)};
                if (vd.has_attr(m_actx.ctx().attrs(), attr::Container)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, member->range(), raw);
                }
                if (vd.has_attr(m_actx.ctx().attrs(), attr::Releases)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReleasesNotMethod, member->range(), raw);
                }
            }
            continue;
        }
        auto& f = static_cast<FuncDecl&>(*member);
        if (f.bindsNativeCpp()) {
            semantic::applyMethodAnalyticAttrs(m_actx, f, f.text());
            continue; // нативная привязка члена — не запись MethodTable
        }
        // Набор-тип в подписи (`id(x:(:Int8 + :Float64))`) разворачивается в скрытый типовой
        // параметр ДО построения сигнатуры — иначе identity метода не совпадёт с вызовом
        // (единый вычислитель; фаза 2 повторно вызовет desugar — на развёрнутом виде это no-op).
        if (!semantic::desugarTypeSetSignature(m_actx, f)) {
            continue; // диагностика уже выдана; сигнатура не строится
        }
        semantic::materializeMemberSignatureTypes(m_actx, f);
        MethodKey methodKey = methodKeyFromSpelling(f.text());
        // '^' в имени нормализуется AST в attr::Const (spelling уже без '^') — читаем атрибут.
        methodKey.isConst = f.has_attr(m_actx.ctx().attrs(), attr::Const);
        const std::string bare = methodKey.name;
        // Конструктор (член с именем КЛАССА) и деструктор (`~Имя`): не обычные вызываемые члены —
        // в таблицу методов не попадают; C++-ctor/dtor эмитит кодоген по имени владельца. Их
        // валидация — в фазе 2 (узловые проверки). Вызываемая запись конструктора (`Callable` по
        // `DeclId`) регистрируется сразу — иначе метаданные параметров (names/defaults) не были бы
        // доступны разрешению вызова до анализа тела конструктора в фазе 2 ([fact.owner]/[call.single-entity-and-axes]).
        if (bare == rec_name || bare == "~" + rec_name) {
            if (bare == rec_name) {
                const TypeId ctorSig = m_actx.types().buildFuncType(f);
                if (ctorSig != INVALID_TYPE_ID) {
                    CallableOverload record = semantic::callableRecordOfFuncDecl(m_actx.ctx().attrs(), f, ctorSig);
                    const DeclId ctorDecl = record.decl;
                    if (!m_actx.registry().callables().contains(ctorDecl)) {
                        m_actx.registry().callables().add(std::move(record));
                    }
                    // Индекс конструкторов владельца ([fact.delegated]): bound-резолвер читает набор по TypeId.
                    m_actx.registry().methods().addConstructor(rec_id, ctorDecl);
                }
            }
            continue;
        }
        // Логическая конверсия `Bool(): Bool` (member, без параметров) — разрешает `!x`/`!!x`
        // для пользовательского типа. Регистрируется как обычный метод (dunder-имя).
        if (bare == op::boolConversionFunctionName()) {
            if (semantic::validateBoolConversionDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                const AttrPool& boolAttrs = m_actx.ctx().attrs();
                const bool boolVirtual = semantic::methodDeclaresVirtual(boolAttrs, f);
                if (semantic::registerMethodSignature(m_actx, rec_id, methodKey, f, classBinders, "method", bare, boolVirtual)) {
                    semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
                }
            }
            continue;
        }
        if (op::isSystemName(bare) && !op::isOperatorFunctionName(bare) && bare != op::printDataFunctionName()) {
            continue; // системное имя зарезервировано — диагностирует analyzeFuncDecl (фаза 2)
        }
        const AttrPool& polyAttrs = m_actx.ctx().attrs();
        const bool methodIsVirtual = semantic::methodDeclaresVirtual(polyAttrs, f);
        if (f.m_isOperator) {
            // Оператор-МЕТОД: валидация формы + запись в MethodTable — общей точкой (как у нативного
            // класса). В таблицу символов не попадает (см. analyzeFuncDecl): значением не адресуем.
            if (semantic::registerMemberOperator(m_actx, rec_id, methodKey, f, classBinders, methodIsVirtual)) {
                semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
            }
            continue;
        }
        // Обычный метод: сигнатура строится НАПРЯМУЮ из объявления. `lookup().type` здесь
        // непригоден: у ПЕРЕГРУЖЕННОГО имени `Symbol::type` - лишь представитель набора (первая
        // сигнатура), а нужна сигнатура ИМЕННО этого объявления.
        if (semantic::registerMethodSignature(m_actx, rec_id, methodKey, f, classBinders, "method", bare, methodIsVirtual)) {
            semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
        }
    }

    // Контракт хешируемости (`hash^(): UInt64`) — факт объявления типа для кодогена
    // (автоспециализация импортированного `std::hash<T>`): фиксируется семантикой один раз.
    if (const auto hashRef = m_actx.ctx().readTypes().methods().findMethodInfo(rec_id, "hash");
        hashRef.has_value() && hashRef->key.isConst && !hashRef->entries.empty()) {
        const TypeReadModel& hashRead = m_actx.ctx().readTypes();
        const TypeId hashSig = hashRef->entries.front().signature;
        const auto* hashFn = hashSig != INVALID_TYPE_ID ? hashRead.store().getTypeDataAs<FunctionTypeData>(hashRead.store().desugaredTypeId(hashSig)) : nullptr;
        if (hashFn != nullptr && hashFn->paramTypes.empty() && hashRead.store().nameOf(hashRead.store().desugaredTypeId(hashFn->returnType)) == type::UInt64) {
            m_actx.registry().annotations().markHasHashContract(rec_id);
        }
    }

    // ФАЗА 2 — анализ тел членов и УЗЛОВЫЕ проверки (символы/поток/нативный экспорт/ctor-dtor).
    // Сигнатуры уже в MethodTable (фаза 1) — здесь не регистрируются повторно.
    for (auto& member : members) {
        if (!member || member->kind() != ParserToken::Kind::FuncDecl) {
            continue;
        }
        m_core.analyzeNode(member);
        auto& f = static_cast<FuncDecl&>(*member);
        if (methodKeyFromSpelling(f.text()).name == rec_name && f.body() != nullptr) {
            std::vector<AstNodePtr>& bodyStmts = *f.body();
            std::size_t consumed = 0;
            while (consumed < bodyStmts.size() && isBaseInitStatement(bodyStmts[consumed])) {
                AstNodePtr stmt = bodyStmts[consumed];
                auto& dl = static_cast<DictLiteralNode&>(*stmt);
                const TypeId baseType = m_actx.types().resolveTypeRef(*dl.m_type).value_or(INVALID_TYPE_ID);
                bool isDirectBase = false;
                for (const TypeId baseId : rec_bases) {
                    if (m_actx.registry().read().store().desugaredTypeId(baseId) == m_actx.registry().read().store().desugaredTypeId(baseType)) {
                        isDirectBase = true;
                        break;
                    }
                }
                if (!isDirectBase) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseInitializer, stmt->range(), baseInitName(stmt));
                } else {
                    dl.resultState = QualType::fromTypeId(baseType);
                    f.m_baseInits.push_back(std::move(stmt));
                }
                ++consumed;
            }
            if (consumed > 0) {
                bodyStmts.erase(bodyStmts.begin(), bodyStmts.begin() + static_cast<std::ptrdiff_t>(consumed));
            }
        }
        // Статический метод (`@::name` → `C::name`): символ обязан быть виден по квалифицированному
        // имени вне тела типа — адресация `Type::name` (как у нативного класса).
        if (utils::isStaticName(f.text())) {
            if (const Symbol* ms = m_actx.symbols().lookupCurrent(f.text()); ms != nullptr) {
                m_actx.symbols().declareGlobal(*ms);
            }
        }
        checkThreadMemberApplicability(m_actx, f);
        if (f.bindsNativeCpp()) {
            // `@[export@]` на методе отвергает единая матрица (носитель Method, вызов выше) — не
            // дублируем. Нативный импорт (`:= %cpp`) на методе — собственное правило.
            const bool exportOnMethod = f.has_attr(m_actx.ctx().attrs(), attr::Export);
            if (!exportOnMethod) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIsNotApplicable, f.range(), f.text());
            }
            continue;
        }
        const std::string bare = methodKeyFromSpelling(f.text()).name;
        if (bare == rec_name || bare == "~" + rec_name) {
            if (bare == rec_name && f.m_type) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstructor, f.range(), bare);
            }
            if (bare == "~" + rec_name && f.m_params && !f.m_params->empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDestructor, f.range(), rec_name);
            }
            if (f.has_attr(m_actx.ctx().attrs(), attr::Const)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeConst, f.range());
            }
        }
    }

    m_core.exitScope();

    // Регистрация имени record-типа в текущем скоупе: тот же TypeId — завершение forward'а,
    // имя, занятое ДРУГИМ символом, — дубликат (единая точка `completeForwardTypeName`).
    // Специализация имени НЕ регистрирует — её тип материализован на самом объявлении
    // (`RecordDecl::resolvedTypeId`, единственный владелец факта для кодогена).
    if (isSpecialization) {
        return;
    }
    semantic::completeForwardTypeName(m_actx, m_core, rec_name, rec_id, &binary_node, decl_range, rec_storage_key);
}

} // namespace trust
