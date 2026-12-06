#include "semantic/decl/type_declaration.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/operator_check.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/solver.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/ref/thread_check.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "location/module_name.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "target/target.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace trust {

namespace {

/// Тип поля нативного класса: аннотация обязательна, тип обязан резолвиться.
/// Диагностика выдаётся здесь; nullopt — объявление пропускается.
std::optional<TypeId> resolveClassFieldType(AnalysisContext& actx, VarDecl& vd, std::string_view bare) {
    if (!vd.m_type) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeField, vd.range(), bare);
        return std::nullopt;
    }
    const TypeId ftype = actx.types().resolveTypeRef(*vd.m_type).value_or(INVALID_TYPE_ID);
    if (ftype == INVALID_TYPE_ID) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownField, vd.m_type->range(), requiredText(*vd.m_type));
        return std::nullopt;
    }
    return ftype;
}

/// Binder-контекст метода: типовые параметры КЛАССА (позиции 0..N-1), затем собственные
/// типовые параметры метода (позиции N..). Порядок задаёт позиционную C++-идентичность.
TemplateBinders combinedBinders(const TemplateBinders& classBinders, const FuncDecl& f) {
    TemplateBinders out = classBinders;
    const TemplateBinders own = bindersOf(f);
    out.insert(out.end(), own.begin(), own.end());
    return out;
}

} // namespace

void DeclAnalyzer::analyzeClassDecl(ClassDecl& ncd, ModuleIndex ownerModule, bool importAlias) {
    MapperRange range = ncd.range();
    const std::string trustName{ncd.text()};
    const std::string cppName{m_actx.ctx().declCppFacts().cppNameOf(ncd.declId())};

    // `@[dependent]` на классе помечает ВСЕ его производные типы (см. dependent_flow). Метка
    // регистрируется в TypeSystem, чтобы borrow-анализ видел классы, пришедшие ИМПОРТОМ
    // (их AST не входит в корневой AST программы).
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Dependent)) {
        m_actx.registry().annotations().markDependentClass(trustName);
    }

    // Обобщённая форма `<T1,T2> Pair ::= <T1,T2> %std::pair { ... }` и явная регистрируются
    // одинаково (cppName `std::pair`); маппинг `Pair<A,B>`→`std::pair<A,B>` происходит при
    // инстанциации по типовым параметрам (m_templateArgs для обобщённой остаётся nullopt).
    if (trustName.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMustHave, range);
        return;
    }
    if (utils::stripTypeSigil(trustName) == type_category::Function) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameFunction, range);
        return;
    }
    if (cppName.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMust, range, trustName);
        return;
    }

    // Pack-параметры в native template class: разрешены ТОЛЬКО как пустой type-synonym
    // (`<T...> StdTuple ::= %std::tuple<T...> { };`). Члены, зависящие от пакета, не
    // инстанцируются (у инстанциации нет substitution методов) — явная ошибка.
    bool hasPackParam = false;
    if (ncd.m_templateParams) {
        for (const auto& p : *ncd.m_templateParams) {
            if (p && p->is<ArgNode>() && p->as<ArgNode>()->isTypePack) {
                hasPackParam = true;
            }
        }
    }
    if (hasPackParam && !ncd.m_body.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeParameterPacksInNative, range);
        return;
    }

    // preprocIncludes из `@[include("header")@]` (голое имя → угловой инклуд), подтягивается
    // on-use при использовании типа (как у нативного шаблона-типа). '@'-префикс (пакет
    // stdlib.trust) пробрасывается как есть - заголовок доступен через -Istdlib/include.
    // Объемлющие namespace-области с `@[include(...)@]` наследуются ВСЕ: единый факт области
    // читается через NamespaceScope (R1/R2), тип материализует его в CppTypeFacts.
    std::vector<std::string> preprocIncludes;
    {
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const std::string* header = firstAttrArg(attrs, ncd, attr::Include)) {
            preprocIncludes.push_back(includeDirective(*header));
        }
        for (std::string include : m_actx.namespaces().scopeIncludeDirectives()) {
            preprocIncludes.push_back(std::move(include));
        }
    }

    // Логические библиотеки из `@[link("name")]` — применяются ON-USE (recordUsedType);
    // `@[link(...)]` области наследуются так же, как include.
    std::vector<std::string> linkLibs;
    {
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const std::string* lib = firstAttrArg(attrs, ncd, attr::Link)) {
            linkLibs.push_back(*lib);
        }
        for (std::string lib : m_actx.namespaces().scopeLinkLibs()) {
            linkLibs.push_back(std::move(lib));
        }
    }

    validateClassBases(ncd, trustName);

    // Регистрация типа: нативный класс (kNativeClass) или нативный шаблон-класс (kNativeTemplate).
    const auto native_keys = m_actx.types().typeStorageKeys(trustName);
    TypeId cls = INVALID_TYPE_ID;
    // (B): C++-имя генерируемого класса-обёртки = trust-имя класса (namespace — как в коде).
    // Обёртка создаётся, когда C++-имя класса ОТЛИЧАЕТСЯ от RHS (`MyStr ::= %std::string`).
    // Совпадение (`CountDel ::= %CountDel`) — чистый алиас на существующий C++-класс (обёртки нет).
    // Шаблоны `std::vector`/`std::array` — ИСКЛЮЧЕНИЕ: они унифицируются с `:Array` (спец-случай
    // в type_resolver), поэтому остаются проекцией (класс-обёртка сломала бы Array-семантику).
    const bool arrayUnifiedTemplate = m_actx.ctx().target().isArrayUnifiedTemplate(cppName);
    // Владелец «обёртка/алиас»: сравнение с полным trust-именем (квалифицированным), а не с
    // коротким `ncd.text()`.
    const std::string qualifiedTrustName = m_actx.types().qualifiedTypeName(trustName);
    const bool wrapperize = !importAlias && qualifiedTrustName != cppName && !arrayUnifiedTemplate;
    const std::string ownCppName = wrapperize ? qualifiedTrustName : cppName;
    // ГЕНЕРИРУЕМЫЙ класс-обёртка публикуется заголовком СВОЕГО модуля (заголовок модуля = интерфейс):
    // on-use include типа — этот заголовок. `@[include]` при этом остаётся инклудом БАЗИСА и
    // собирается кодогеном при эмиссии самой обёртки (collectInclude на объявлении).
    if (wrapperize) {
        if (ModuleResolver* resolver = m_actx.ctx().moduleResolver(); resolver != nullptr && ownerModule.isValid()) {
            const std::string encoded = moduleEncodedName(resolver->moduleLogicalName(ownerModule));
            if (!encoded.empty()) {
                preprocIncludes.clear();
                preprocIncludes.push_back("#include \"" + moduleHeaderFileName(encoded) + "\"");
            }
        }
    }
    // Ограничение `T:Bound` у шаблонов-ТИПОВ пока не поддержано: явная ошибка (молчаливое
    // игнорирование недопустимо - граница меняла бы identity типового параметра).
    if (ncd.m_templateParams.has_value()) {
        for (const auto& p : *ncd.m_templateParams) {
            if (p && p->is<ArgNode>() && p->as<ArgNode>()->m_type) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBounds, p->range());
            }
        }
    }
    if (!ncd.m_templateParams.has_value()) {
        cls = m_actx.registry().registrar().registerNativeClass(trustName, range, native_keys.front());
    } else {
        cls = m_actx.registry().registrar().registerNativeTemplate(trustName, range, native_keys.front());
    }
    if (cls == INVALID_TYPE_ID) {
        return; // дубликат - диагностика сформирована реестром
    }
    // Целевые C++-факты типа (C++-имя/шаблон/include/libs) — в контракт цели (`target`), НЕ в
    // языковую модель (R1/R37). Ключ — канонический (`TypeStore::cppFactsKeyOf`).
    {
        CppTypeFacts facts;
        if (ncd.m_templateParams.has_value()) {
            facts.cppTemplate = ownCppName; // нативный шаблон: C++-имя шаблона (cppName пуст).
        } else {
            facts.cppName = ownCppName; // нативный класс: C++-имя класса.
        }
        facts.preprocIncludes = std::move(preprocIncludes);
        facts.libs = std::move(linkLibs);
        const TypeId factsKey = m_actx.ctx().readTypes().store().cppFactsKeyOf(m_actx.ctx().readTypes().store().desugaredTypeId(cls));
        m_actx.ctx().target().typeCppFacts().set(factsKey, std::move(facts));
    }
    m_actx.types().aliasTypeKeys(cls, native_keys);
    // Идентичность типа на УЗЛЕ-объявлении (ClassDecl) — для проверки доступа к членам из
    // контекста тела класса (`NamespaceScope::currentTypeBodyId`).
    ncd.resolvedTypeId = cls;

    // Frame-тип и его возможности (`@[coroutine(awaitable, yieldable)]`): протокол — ОДИН факт
    // (Sequence невозможен без frame-метки); неизвестный/повторный токен — ошибка, а не тихий игнор.
    const AttrPool& attrPool = m_actx.ctx().attrs();
    const TypeId asyncKey = m_actx.ctx().readTypes().store().desugaredTypeId(cls);
    if (const auto coroutineId = attrPool.lookup(attr::Coroutine); coroutineId.has_value() && ncd.has_attr(*coroutineId)) {
        bool awaitable = false;
        bool yieldable = false;
        if (const auto* capabilities = ncd.attr_args(*coroutineId); capabilities != nullptr) {
            for (const std::string& capability : *capabilities) {
                bool* slot = capability == attr::CoroutineAwaitable ? &awaitable : (capability == attr::CoroutineYieldable ? &yieldable : nullptr);
                if (slot == nullptr) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineUnknown, ncd.range(), capability, attr::CoroutineAwaitable,
                                                    attr::CoroutineYieldable);
                    continue;
                }
                if (*slot) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineDuplicate, ncd.range(), capability);
                    continue;
                }
                *slot = true;
            }
        }
        m_actx.registry().markCoroutineFrameType(asyncKey, yieldable ? FrameProtocol::Sequence : FrameProtocol::SingleValue);
        if (awaitable) {
            m_actx.registry().markAwaitableType(asyncKey);
        }
    }
    if (const auto awaitableId = attrPool.lookup(attr::Awaitable); awaitableId.has_value() && ncd.has_attr(*awaitableId)) {
        m_actx.registry().markAwaitableType(asyncKey);
    }

    // Биндинг trust-имени класса в скоупе; конфликт имени уже диагностирован.
    if (!semantic::bindTypeName(m_actx, m_core, trustName, cls, &ncd, range)) {
        return;
    }

    // Класс-скоуп: нужен для currentClass()/@_CLASS_/@:: (namespacePath включает имя класса)
    // и для регистрации статических членов. Типовые параметры шаблона объявляются в этом же скоупе.
    m_core.enterScope(ncd);
    if (ncd.m_templateParams) {
        // Типовые параметры native-шаблона РАЗЛИЧИМЫ по ИНДЕКСУ: иначе несколько параметров слились бы
        // в один абстрактный `TemplateParam` и инстанциация методов/операторов
        // (`instantiateNativeTemplateMethod`) подставила бы только первый аргумент.
        std::size_t paramIndex = 0;
        for (const auto& p : *ncd.m_templateParams) {
            if (!p) {
                ++paramIndex;
                continue;
            }
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            ps.type = QualType::fromTypeId(m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(*p), cls, /*depth=*/0, paramIndex));
            ps.decl = p.get();
            ps.storage = Storage::Local;
            m_actx.symbols().declare(ps);
            ++paramIndex;
        }
    }

    // Ключ члена: статический = ПОЛНОЕ имя `ns::Class::name` (содержит '::'); экземплярный = последний
    // сегмент после '::'. Flags (native/static/const) — ПОЛЯ MethodKey; `^` разбирается из spelling.
    const auto memberKey = [](const std::string& expanded) -> MethodKey {
        std::string seg(utils::shortNameOf(expanded));
        if (!seg.empty() && seg.front() == '.') {
            seg.erase(0, 1);
        }
        MethodKey key = methodKeyFromSpelling(seg);
        key.isStatic = false;
        return key;
    };

    // Binder-контекст класса: методы/статические члены native-шаблона используют типовые
    // параметры КЛАССА (позиционная C++-идентичность FunctionIdentity).
    const TemplateBinders classBinders = bindersOf(ncd.m_templateParams);

    // Регистрация членов-интерфейса (forward, тела нет). Классификация: имя содержит '::' после
    // раскрытия @:: → ns::Class::name — СТАТИЧЕСКИЙ член; иначе — экземплярный метод/поле.
    // Правильная регистрация экземплярного — ведущая '.'; без неё (например %field) — диагностика
    // -Wclass-member-dot (по умолчанию ignore). Ключи: экземплярный — "%<bare>", статический — "@<bare>"
    // (маркер статики '@', bareName срезает '@' → findMethodInfo(cls,"name") находит оба).
    // Символы объявленных операторов-методов: дубликат запрещён (addMethod делает FAULT).
    // Регистрация членов-интерфейса (forward, тела нет).

    for (const auto& member : ncd.m_body) {
        if (!member) {
            continue;
        }
        // Нативный класс-интерфейс: C++-сущность члена объявлена во внешнем заголовке,
        // поэтому новые стандартные/GNU-атрибуты на таком члене невыразимы.
        semantic::checkAttrApplicability(m_actx.ctx(), {member.get()}, semantic::AttrCarrier::NativeMember);
        if (member->is<FuncDecl>()) {
            checkThreadMemberApplicability(m_actx, *member->as<FuncDecl>());
        }
        // Раскрытие @:: в имени члена (VarDecl/FuncDecl - потомки IdentName): @::field → ns::Class::field.
        if (member->is<IdentName>()) {
            member->as<IdentName>()->expandQualified(m_actx.namespaces().namespacePath());
        }
        const std::string mname{requiredText(*member)};
        if (mname.empty()) {
            continue;
        }
        const bool isStatic = mname.find("::") != std::string::npos;
        const MethodKey memberKeyValue = memberKey(mname);
        const std::string bare = memberKeyValue.name;
        // Экспорт нативного имени — только для свободных функций/переменных: член класса
        // публикуется через проекцию владельца, отдельный C/C++-символ ему не задаётся.
        const Decl* memberDecl = member->is<FuncDecl>() ? static_cast<const Decl*>(member->as<FuncDecl>())
                                                        : (member->is<VarDecl>() ? static_cast<const Decl*>(member->as<VarDecl>()) : nullptr);
        if (memberDecl != nullptr && memberDecl->bindsNativeCpp()) {
            // `@[export]` на члене отвергает единая матрица (носитель NativeMember, вызов выше) — не
            // дублируем. Нативный импорт (`:= %cpp`) на члене — собственное правило: C++-декларация
            // члена приходит из заголовка владельца, отдельного символа у члена нет.
            const AstNodeAttr* memberAttrs = member->as_attr();
            const auto exportId = m_actx.ctx().attrs().lookup(attr::Export);
            const bool exportOnMember = memberAttrs != nullptr && exportId.has_value() && memberAttrs->has_attr(*exportId);
            if (!exportOnMember) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIs, member->range(), bare);
            }
            continue;
        }
        // Нативный класс `::=` описывает ИНТЕРФЕЙС: тело класса находится в C++-заголовке, поэтому
        // каждый член обязан быть предварительным объявлением. Тело/делегат метода и значение
        // поля не эмитятся и были бы молча потеряны.
        if (member->kind() == ParserToken::Kind::FuncDecl) {
            if (!static_cast<const FuncDecl&>(*member).isForwardDeclaration()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMember, member->range(), bare);
                continue;
            }
        } else if (member->kind() == ParserToken::Kind::VarDecl) {
            const VarDecl& vd = static_cast<const VarDecl&>(*member);
            // Экземплярное поле нативного интерфейса не имеет trust-места хранения (заголовок только
            // объявляет интерфейс) — значение потерялось бы. Статическое поле (`@::name`) — ИСКЛЮЧЕНИЕ:
            // `:= init` есть out-of-class определение (эмитит кодоген), `: T;` — лишь объявление.
            if (!isStatic && vd.initKind() != VarInitKind::Forward) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassField, member->range(), bare);
                continue;
            }
        }
        MethodKey staticKey = methodKeyFromSpelling(mname);
        // '^' нормализуется AST в attr::ReadOnly — константность читаем из атрибута.
        const AstNodeAttr* memberAttr = member->as_attr();
        const bool memberIsConst = memberAttr != nullptr && memberAttr->has_attr(m_actx.ctx().attrs(), attr::ReadOnly);
        staticKey.isConst = memberIsConst;
        MethodKey instanceKey = memberKeyValue;
        instanceKey.isConst = memberIsConst;
        if (bare.empty()) {
            continue;
        }
        if (op::isSystemName(bare) && !op::isOperatorFunctionName(bare)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystemName, member->range(), bare);
            continue;
        }
        // Оператор-метод (FuncDecl с m_isOperator): имя - СИМВОЛ (`==`, `()`, `[]`), правило
        // ведущей '.' к нему НЕ применяется (оператор не именованный член класса).
        const bool isOperatorMember = member->kind() == ParserToken::Kind::FuncDecl && static_cast<const FuncDecl&>(*member).m_isOperator;

        if (isStatic) {
            // Статический член: СТРУКТУРНЫЙ ключ с полным `ns::Class::name` (isStatic=true).
            // C++-имя = последний сегмент (bare). Регистрируем
            // как член типа (доступ Cls.field / Cls::field → cppName::name) и как статическую переменную
            // в скоупе (анализатор имён).
            if (member->kind() == ParserToken::Kind::FuncDecl) {
                auto& f = static_cast<FuncDecl&>(*member);
                // Статический член нативного класса: C++-объявление не эмитится, а C++-имя и
                // `@[include]` кодоген берёт из типа-владельца (`m_nativeOwner`). Отдельной
                // нативной привязки у члена НЕТ: проекция владельца — единственный источник.
                f.m_nativeOwner = cls;
                const TemplateBinders memberBinders = combinedBinders(classBinders, f);
                const bool isVirtual = f.has_attr(m_actx.ctx().attrs(), attr::Virtual) || f.has_attr(m_actx.ctx().attrs(), attr::Override);
                const auto ft = semantic::registerMethodSignature(m_actx, cls, staticKey, f, memberBinders, "static member", bare, isVirtual);
                if (!ft) {
                    continue;
                }
                Symbol ss;
                ss.name = stableSymbolName(mname);
                ss.type = QualType::fromTypeId(*ft);
                ss.decl = member.get();
                ss.storage = Storage::Static;
                ss.overloads.push_back(SymbolOverload{*ft, callableParamInfo(f), member.get()});
                const DeclResult sr = m_actx.symbols().declareOrComplete(ss);
                if (sr == DeclResult::AlreadyRegistered) {
                    continue; // идемпотентная повторная регистрация (ромбовидный/повторный импорт)
                }
                if (sr == DeclResult::Duplicate || sr == DeclResult::SignatureMismatch) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticMember, f.range(), bare);
                    continue;
                }
                m_actx.symbols().declareGlobalOrComplete(ss); // персистентно: поиск по `... = ns`
            } else if (member->kind() == ParserToken::Kind::VarDecl) {
                auto& vd = static_cast<VarDecl&>(*member);
                const auto ftype = resolveClassFieldType(m_actx, vd, bare);
                if (!ftype) {
                    continue;
                }
                // Тип статического члена материализуется в узел (факт семантики R6): кодоген печатает
                // определение `<owner>::<member> = init;` по `inferredType`, не резолвя имя (R39).
                // Квалификаторы аннотации типа (`@[reftype(ptr)] Char^`) живут в `IdentType::resolvedState`
                // (их применил `resolveTypeRef`); attrs узла объявления применяет `applyRefAttrs`.
                // Без этого нативный указатель-статик терял вид ссылки (R1/R2).
                QualType fieldState = QualType::fromTypeId(*ftype);
                if (vd.m_type && vd.m_type->kind() == ParserToken::Kind::TypeName) {
                    const auto& annotation = static_cast<const IdentType&>(*vd.m_type);
                    if (annotation.resolvedState.isValid()) {
                        fieldState = annotation.resolvedState;
                    }
                }
                fieldState = m_core.applyRefAttrs(fieldState, vd, vd.range(), &vd.m_deleterType);
                const TypeId fieldTypeId = fieldState.getTypeId();
                vd.inferredType = fieldState.withoutInferred();
                const TypeId memberFn = m_actx.registry().interner().getOrCreateFunctionType(fieldTypeId, {});
                if (m_actx.ctx().readTypes().methods().hasOwnMemberName(cls, staticKey)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticMemberIs, vd.range(), bare);
                    continue;
                }
                m_actx.registry().methods().addMethod(cls, staticKey, memberFn);
                Symbol ss;
                ss.name = stableSymbolName(mname);
                ss.type = fieldState;
                ss.decl = member.get();
                ss.storage = Storage::Static;
                vd.m_nativeOwner = cls; // C++-имя и @[include] печатает кодоген по владельцу
                m_actx.symbols().declare(ss);
                m_actx.symbols().declareGlobal(ss); // персистентно: поиск по `... = ns`
            }
            continue;
        }

        // Экземплярный член: без ведущей '.' → -Wclass-member-dot (по умолчанию ignore).
        // Оператор-метод исключён: его имя - символ, а не именованный член.
        if (mname.front() != '.' && !isOperatorMember) {
            m_actx.ctx().report(member->range(), semantic::DiagId::ClassMemberDot, "class member '{}' should be registered with a leading '.' (use '.{}')",
                                mname, bare);
        }
        const MethodKey& ikey = instanceKey;
        if (member->kind() == ParserToken::Kind::FuncDecl) {
            auto& f = static_cast<FuncDecl&>(*member);
            // Оператор-метод нативного класса: та же валидация, что и у user-record (символ/арность/
            // member-form/тип возврата) - иначе объявление принималось бы МОЛЧА (асимметрия).
            if (f.m_isOperator && !semantic::validateOperatorDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                continue;
            }
            // Логическая конверсия `_bool_(): Bool` — member, без параметров.
            if (f.text() == op::boolConversionFunctionName() && !semantic::validateBoolConversionDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                continue;
            }
            if (!f.hasBody() && !f.m_type) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeMethod, f.range(), bare);
                continue;
            }
            const std::string_view what = f.m_isOperator ? "operator" : "method";
            const std::string displayName = f.m_isOperator ? std::string(op::symbolOfFunction(f.text())) : bare;
            const TemplateBinders memberBinders = combinedBinders(classBinders, f);
            const bool isVirtual = f.has_attr(m_actx.ctx().attrs(), attr::Virtual) || f.has_attr(m_actx.ctx().attrs(), attr::Override);
            if (!semantic::registerMethodSignature(m_actx, cls, ikey, f, memberBinders, what, displayName, isVirtual)) {
                continue;
            }
        } else if (member->kind() == ParserToken::Kind::VarDecl) {
            auto& vd = static_cast<VarDecl&>(*member);
            const auto ftype = resolveClassFieldType(m_actx, vd, bare);
            if (!ftype) {
                continue;
            }
            const TypeId memberFn = m_actx.registry().interner().getOrCreateFunctionType(*ftype, {});
            if (m_actx.ctx().readTypes().methods().hasOwnMemberName(cls, ikey)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMemberIs, vd.range(), bare);
                continue;
            }
            m_actx.registry().methods().addMethod(cls, ikey, memberFn, {}, {}, {}, vd.visibility);
        }
    }

    m_core.exitScope();
}

void DeclAnalyzer::validateClassBases(ClassDecl& ncd, std::string_view typeName) {
    // Базисы ГЕНЕРИРУЕМОГО класса (СИНТАКСИС объявления): НАТИВНЫЕ (`%std::string` — готовое
    // C++-имя) либо ОБЫЧНЫЕ типы (`:Base` — резолвятся как record-классы). Смешивать нельзя:
    // порядок и правила разных доменов имён несовместимы.
    // Ошибки базисов НЕ прерывают анализ объявления: члены тела обязаны быть материализованы
    // (иначе HIR verify даёт ICE); кодоген на ошибках не запускается (errorCount > 0).
    if (!ncd.m_nativeBaseCppNames.empty() && !ncd.m_baseTypes.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClass, ncd.range(), typeName);
    }
    for (const NativeBase& nativeBase : ncd.m_nativeBaseCppNames) {
        if (nativeBase.cppName.empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNative, ncd.range(), typeName);
        }
    }
    for (const auto& base : ncd.m_baseTypes) {
        if (!base.type) {
            continue;
        }
        std::string baseText;
        const TypeId baseId = semantic::resolveBaseTypeRef(m_actx, *base.type, baseText);
        if (baseId == INVALID_TYPE_ID) {
            continue;
        }
        if (!m_actx.ctx().readTypes().store().isRecordType(baseId)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseType, base.type->range(), baseText, typeName);
        }
    }
}

} // namespace trust
