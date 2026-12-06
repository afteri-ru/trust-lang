// Анализ объявления пользовательского Record-типа (Struct/Class): резолв баз, регистрация полей,
// методов и типа. POD-инварианты Struct и ограничения C++-представления проверяются в точке
// объявления (R13), а не откладываются до сборки C++.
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
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/ref/thread_check.hpp"
#include "diag/diag.hpp"
#include "ast/token.hpp"
#include "ast/token_base.hpp"
#include "attrs/attr_builtin.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/call.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace trust {

namespace {

// Атрибуты полиморфизма @[virtual]/@[override]: маркер виртуального метода (тела может и не быть —
// чисто виртуальный слот абстрактного класса) и переопределение метода базового класса. `@[override]`
// обязан переопределять ВИРТУАЛЬНЫЙ метод базы с той же формой и совпадающей сигнатурой — иначе явная
// ошибка (AGENTS п.5: без тихого игнора).
void validateOverrideAttrs(AnalysisContext& actx, const std::vector<BaseClass>& bases, bool isStruct, const FuncDecl& f) {
    const AttrPool& attrs = actx.ctx().attrs();
    const bool virt = f.has_attr(attrs, attr::Virtual);
    const bool over = f.has_attr(attrs, attr::Override);
    if (!virt && !over) {
        return;
    }
    if (isStruct) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeIs, f.range(),
                                 over ? attr::Override : attr::Virtual);
        return;
    }
    if (f.m_isOperator) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeIsNotSupported, f.range(), over ? attr::Override : attr::Virtual);
        return;
    }
    if (!over) {
        return; // @[virtual] — валидный маркер (в т.ч. чисто виртуальный слот без тела)
    }
    const TypeId ft = actx.types().buildFuncType(f);
    if (ft == INVALID_TYPE_ID) {
        return; // сигнатура уже диагностирована
    }
    const MethodKey key = methodKeyFromSpelling(f.text());
    const auto& read = actx.ctx().readTypes();
    const FunctionIdentity ident = read.identity();
    std::vector<TypeId> pending;
    for (const BaseClass& b : bases) {
        pending.push_back(b.type);
    }
    bool found = false;
    while (!pending.empty() && !found) {
        const TypeId base = read.store().desugaredTypeId(pending.back());
        pending.pop_back();
        if (const auto m = read.methods().findMethodInfo(base, key); m.has_value()) {
            for (const CallableSignature& e : m->entries) {
                if (e.isVirtual && ident.compare(e.signature, {}, ft, {}, IdentityScope::kOverload) == SignatureRelation::kEquivalent) {
                    found = true;
                    break;
                }
            }
        }
        for (const BaseClass& bb : read.store().basesOf(base)) {
            pending.push_back(bb.type);
        }
    }
    if (!found) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethod, f.range(), f.text());
    }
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
    if (utils::stripTypeSigil(rec_name) == type_category::Function) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameFunction, decl_range);
        return;
    }

    TypeSystem& reg = m_actx.registry();
    // Record-тип не несёт нативного протокола: метка на имени (`: @[coroutine] Name ::= ...`) не реализуема.
    semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&rec, &binary_node, binary_node.m_left.get()}, "record type '" + rec_name + "'");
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
            if (p && p->is<ArgNode>() && p->as<ArgNode>()->isTypePack) {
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

    // Record-тип регистрируется неполным до разбора тела (owner-scoping, C++-модель
    // TemplateTypeParmDecl). Имя record-типа видно в собственном теле (self-ссылка
    // `:Node ::= :Class{ next : shared<Node> }`) и служит точкой доопределения для forward'ов.
    // Тип неполон (complete=false) до defineRecord ниже.
    const bool hasTrust = !binary_node.m_trust.empty();
    const TypeId rec_id = reg.registrar().declareRecord(rec_name, group, isTemplate, decl_range, hasTrust, rec_storage_key);
    if (rec_id == INVALID_TYPE_ID) {
        m_core.exitScope();
        return; // дубликат/конфликт имени - диагностику сформировал реестр
    }
    m_actx.types().aliasTypeKeys(rec_id, rec_storage_keys);
    // Идентичность типа на УЗЛЕ-объявлении (RecordDecl) — для проверки доступа к членам из
    // контекста тела класса (`NamespaceScope::currentTypeBodyId`).
    rec.resolvedTypeId = rec_id;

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
            // Ограничение `T:Bound` у record/class-шаблонов пока не поддержано: явная ошибка
            // (молчаливое игнорирование недопустимо - граница меняла бы identity параметра).
            if (p->is<ArgNode>() && p->as<ArgNode>()->m_type) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBounds, p->range());
            }
            const TypeId pt = reg.interner().getOrCreateTemplateParamType(requiredText(*p), /*owner=*/rec_id, /*depth=*/0, /*index=*/paramIndex);
            templateParams.push_back(pt);
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            ps.type = QualType::fromTypeId(pt);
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
        // База — пользовательский целочисленный record-класс ИЛИ нативный класс/шаблон-класс
        // (последнее позволяет расширять нативный базовый класс, напр. абстрактную задачу потока).
        const bool recordBase = reg.read().store().isRecordType(tid);
        const bool nativeBase = reg.read().store().isNativeClassType(tid) || reg.read().store().isNativeTemplateType(tid);
        if (!recordBase && !nativeBase) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBase, b.type->range(), base_name);
            m_core.exitScope();
            return;
        }
        if (recordBase && !reg.read().store().isClassType(tid)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructIs, b.type->range(), base_name);
            m_core.exitScope();
            return;
        }
        bases.push_back(BaseClass{tid, b.access});
    }

    // Определение record-типа: forward (`:Name ::= :Base ...;` → C++ incomplete `struct c_Name;`,
    // членов нет); engaged - полное определение. `members` - единый доступ к членам (пустой для forward).
    std::vector<AstNodePtr> noMembers;
    std::vector<AstNodePtr>& members = rec.body() ? *rec.body() : noMembers;

    // Атрибуты полиморфизма @[virtual]/@[override] на самом типе отвергает единая матрица
    // применимости (носитель Type); на членах-методах их проверяет validateOverrideAttrs.
    for (const auto& member : members) {
        if (member && member->kind() == ParserToken::Kind::FuncDecl) {
            validateOverrideAttrs(m_actx, bases, group == Group::kStructs, static_cast<const FuncDecl&>(*member));
        }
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
        if (std::string(vd.text()).find("::") != std::string::npos) {
            m_core.analyzeNode(member);
            const Symbol* s = m_actx.symbols().lookupCurrent(vd.text());
            const QualType memberType = (s != nullptr) ? s->type : QualType{};
            if (!memberType.isValid()) {
                continue; // диагностика выдана анализатором переменной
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
                m_actx.registry().methods().addMethod(rec_id, skey, memberFn);
            }
            continue;
        }
        if (vd.bindsNativeCpp()) {
            // `@[export]` на поле отвергает ЕДИНАЯ матрица (носитель Field): поле-натив-импорт не доходит
            // до var_decl_analyzer (analyzeNode пропускается), поэтому вызываем матрицу здесь.
            // Собственное правило — нативный ИМПОРТ (`:= %cpp`) на поле: C++-декларация члена приходит из
            // заголовка владельца, отдельного символа у поля нет. Экспорт уже отвергнут матрицей — не дублируем.
            const bool exportOnField = vd.has_attr(m_actx.ctx().attrs(), attr::Export);
            semantic::checkAttrApplicability(m_actx.ctx(), {&vd}, semantic::AttrCarrier::Field);
            if (!exportOnField) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIsNot, vd.range(),
                                           vd.text());
            }
            continue;
        }
        if (vd.initKind() == VarInitKind::Forward) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticField, vd.range(), vd.text(),
                                       vd.text());
            continue;
        }
        const bool noDefault = vd.initKind() != VarInitKind::Initialized;
        if (isStruct && !noDefault) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructFieldMust, vd.range(),
                                       vd.text(), vd.text());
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
        // Зависимая ссылка (`&`) не может быть полем: поле переживает владельца -> эскейп.
        if (typeRefOf(ft) == RefType::kDependent) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDependent, vd.range()
                ,
                vd.text(), rec_name);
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
        // отвергается семантикой в точке объявления (R13) вместо ошибки C++ static_assert. Предикат
        // частичный (R4): неизвестные/нативные типы остаются вердикту целевого static_assert.
        if (isStruct && semantic::isDefinitelyNonPodFieldType(ft, reg.read())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStructField, vd.range(), vd.text());
            continue;
        }
        fields.push_back(TupleElementData{std::string(vd.text()), fstate, vd.visibility, vd.declId()});
    }

    // defineRecord: forward (`struct c_Name;`), доопределяемое более поздним телом. Обычный путь
    // без forward - declareRecord выше создал неполный тип, здесь он становится определённым.
    if (rec.hasBody()) {
        if (reg.registrar().defineRecord(rec_name, group, std::move(fields), std::move(bases), decl_range, hasTrust, rec_storage_key) == INVALID_TYPE_ID) {
            m_core.exitScope();
            return; // дубликат/расхождение - диагностику сформировал реестр
        }
    }

    if (exported) {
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
    for (auto& member : members) {
        if (!member || member->kind() != ParserToken::Kind::FuncDecl) {
            continue;
        }
        m_core.analyzeNode(member);
        auto& f = static_cast<FuncDecl&>(*member);
        // Статический метод (`@::name` → `C::name`): символ обязан быть виден по квалифицированному
        // имени вне тела типа — адресация `Type::name` (как у нативного класса).
        if (std::string(f.text()).find("::") != std::string::npos) {
            if (const Symbol* ms = m_actx.symbols().lookupCurrent(f.text()); ms != nullptr) {
                m_actx.symbols().declareGlobal(*ms);
            }
        }
        checkThreadMemberApplicability(m_actx, f);
        if (f.bindsNativeCpp()) {
            // `@[export]` на методе отвергает единая матрица (носитель Method, вызов выше) — не
            // дублируем. Нативный импорт (`:= %cpp`) на методе — собственное правило.
            const bool exportOnMethod = f.has_attr(m_actx.ctx().attrs(), attr::Export);
            if (!exportOnMethod) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIsNotApplicable, f.range(),
                                           f.text());
            }
            continue;
        }
        TypeId ft = INVALID_TYPE_ID;
        MethodKey methodKey = methodKeyFromSpelling(f.text());
        // '^' в имени нормализуется AST в attr::ReadOnly (spelling уже без '^') — читаем атрибут.
        methodKey.isConst = f.has_attr(m_actx.ctx().attrs(), attr::ReadOnly);
        const std::string bare = methodKey.name;
        // Конструктор (член с именем КЛАССА) и деструктор (`~Имя`): не обычные вызываемые члены —
        // в таблицу методов не попадают; C++-ctor/dtor эмитит кодоген по имени владельца.
        if (bare == rec_name || bare == "~" + rec_name) {
            if (bare == rec_name && f.m_type) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstructor, f.range(), bare);
            }
            if (bare == "~" + rec_name && f.m_params && !f.m_params->empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDestructor, f.range(), rec_name);
            }
            if (f.has_attr(m_actx.ctx().attrs(), attr::ReadOnly)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeReadonly, f.range());
            }
            continue;
        }
        // Логическая конверсия `_bool_(): Bool` (member, без параметров) — разрешает `!x`/`!!x`
        // для пользовательского типа. Регистрируется как обычный метод (dunder-имя).
        if (bare == op::boolConversionFunctionName()) {
            if (!semantic::validateBoolConversionDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                continue;
            }
            const AttrPool& boolAttrs = m_actx.ctx().attrs();
            const bool boolVirtual = f.has_attr(boolAttrs, attr::Virtual) || f.has_attr(boolAttrs, attr::Override);
            semantic::registerMethodSignature(m_actx, rec_id, methodKey, f, classBinders, "method", bare, boolVirtual);
            continue;
        }
        if (op::isSystemName(bare) && !op::isOperatorFunctionName(bare)) {
            continue; // диагностику уже выдал analyzeFuncDecl (системное имя зарезервировано)
        }
        const AttrPool& polyAttrs = m_actx.ctx().attrs();
        const bool methodIsVirtual = f.has_attr(polyAttrs, attr::Virtual) || f.has_attr(polyAttrs, attr::Override);
        if (f.m_isOperator) {
            // Оператор-МЕТОД: в таблицу символов не попадает (см. analyzeFuncDecl) - валидация и
            // регистрация здесь. Перегрузка - обычный НАБОР сигнатур; дубль определяется по
            // ЭФФЕКТИВНОЙ сигнатуре (prefix/postfix + типы параметров), а не по символу.
            if (!semantic::validateOperatorDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                continue;
            }
            semantic::registerMethodSignature(m_actx, rec_id, methodKey, f, classBinders, "operator", op::symbolOfFunction(f.text()), methodIsVirtual);
            continue;
        }
        // Обычный метод: сигнатура строится НАПРЯМУЮ из объявления. `lookup().type` здесь
        // непригоден: у ПЕРЕГРУЖЕННОГО имени `Symbol::type` - лишь представитель набора (первая
        // сигнатура), а нужна сигнатура ИМЕННО этого объявления.
        semantic::registerMethodSignature(m_actx, rec_id, methodKey, f, classBinders, "method", bare, methodIsVirtual);
    }

    m_core.exitScope();

    // Регистрация имени record-типа в текущем скоупе: тот же TypeId — завершение forward'а,
    // имя, занятое ДРУГИМ символом, — дубликат (единая точка `completeForwardTypeName`).
    semantic::completeForwardTypeName(m_actx, m_core, rec_name, rec_id, &binary_node, decl_range, rec_storage_key);
}

} // namespace trust
