#include "semantic/core/type_materialization.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/operator_check.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/solver.hpp"
#include "symbols/decl_binders.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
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
#include "types/type/method_key.hpp"
#include "types/type/reference_contract.hpp"
#include "types/names.hpp"
#include "target/target.hpp"
#include "target/cpp_include.hpp"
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

struct StaticViewShape {
    bool ok = false;
    std::string reason;
};

/// Проверка capability `static_view` по поверхности объявления нативного импорта:
/// `@[dependent@]` + const `.size^(): UInt64` + const `.data^(): ptr const Elem^`.
/// ЕДИНЫЙ предикат для автоматической расстановки и проверки явного `@[static_view@]`.
StaticViewShape checkStaticViewShape(AnalysisContext& actx, TypeId cls, const ClassDecl& ncd, bool importAlias) {
    if (!importAlias) {
        return {false, "only a native import ('::-') can be a static view"};
    }
    const AttrPool& attrs = actx.ctx().attrs();
    if (!ncd.has_attr(attrs, attr::Dependent)) {
        return {false, "it must also be marked '@[dependent@]' (non-owning view contract)"};
    }
    TypeSystem& reg = actx.registry();
    const auto methodReturn = [&](const char* name) -> const FunctionTypeData* {
        const auto ref = reg.methods().findMethodInfo(cls, trustMethodKey(name, /*isConst=*/true));
        if (!ref.has_value() || ref->entries.empty()) {
            return nullptr;
        }
        const TypeId sig = reg.store().desugaredTypeId(ref->entries.front().signature);
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
        if (fd == nullptr || !fd->paramTypes.empty() || fd->variadicType != INVALID_TYPE_ID || fd->paramPackType != INVALID_TYPE_ID) {
            return nullptr;
        }
        return fd;
    };
    const auto* size = methodReturn("size");
    if (size == nullptr) {
        return {false, "missing const method '.size^(): UInt64'"};
    }
    const TypeId uint64 = actx.ctx().readTypes().getType(type::UInt64);
    if (reg.store().desugaredTypeId(size->returnType) != reg.store().desugaredTypeId(uint64)) {
        return {false, "const method '.size^' must return UInt64"};
    }
    const auto* data = methodReturn("data");
    if (data == nullptr) {
        return {false, "missing const method '.data^(): @[reftype(\"ptr\")@] Elem^'"};
    }
    const TypeKind dataKind = getTypeKind(reg.store().desugaredTypeId(data->returnType));
    if (typeRefOf(dataKind) != RefType::kPtr || !hasPointeeConstFlag(dataKind)) {
        return {false, "const method '.data^' must return a pointer to const element ('@[reftype(\"ptr\")@] Elem^')"};
    }
    return {true, {}};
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
    // Топ-level объявление без квалификации несёт модуль: по нему единое правило foreign/duplicate
    // (`bindTypeName`) отличает одноимённый тип другого модуля (неоднозначность имени) от дубля в
    // своём модуле. Квалифицированные имена в namespace-блоках (`filesystem::path`) — не top-level.
    if (ownerModule.isValid() && !utils::isQualifiedName(ncd.text())) {
        ncd.module = ownerModule;
    }
    MapperRange range = ncd.range();
    const std::string trustName{ncd.text()};
    // Явная специализация НАТИВНОГО шаблон-класса не реализована (для record-шаблонов — реализована
    // в `record_decl_analyzer`): явная ошибка вместо тихой регистрации повторного имени.
    if (ncd.isSpecialization()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassSpecialization, range, std::string{utils::stripTypeSigil(trustName)});
        return;
    }
    const std::string cppName{m_actx.ctx().declCppFacts().cppNameOf(ncd.declId())};

    // `@[dependent@]` на классе помечает тип (и производные типы — см. dependent_type.hpp).
    // Метка регистрируется по TypeId после регистрации типа.

    // Обобщённая форма `<T1,T2> Pair ::= <T1,T2> %std::pair { ... }` и явная регистрируются
    // одинаково (cppName `std::pair`); маппинг `Pair<A,B>`→`std::pair<A,B>` происходит при
    // инстанциации по типовым параметрам (m_templateArgs для обобщённой остаётся nullopt).
    if (trustName.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMustHave, range);
        return;
    }
    if (semantic::isGlobalTypeNameInScope(m_actx, trustName) && utils::shortNameOf(utils::stripTypeSigil(trustName)) == type_category::Function) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameFunction, range);
        return;
    }
    if (cppName.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMust, range, trustName);
        return;
    }
    if (!semantic::checkTypeNameConflictsWithNamespace(m_actx, trustName, range)) {
        return;
    }

    // Pack-параметры в native template class: разрешены ТОЛЬКО как пустой type-synonym
    // (`<T...> StdTuple ::= %std::tuple<T...> { };`). Члены, зависящие от пакета, не
    // инстанцируются (у инстанциации нет substitution методов) — явная ошибка.
    bool hasPackParam = false;
    if (ncd.m_templateParams) {
        for (const auto& p : *ncd.m_templateParams) {
            if (p && p->is<TemplateParam>() && p->as<TemplateParam>()->isTypePack) {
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
    // читается через NamespaceScope ([fact.owner]/[fact.single-derivation]), тип материализует его в CppTypeFacts.
    std::vector<std::string> preprocIncludes;
    {
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const auto includeId = attrs.lookup(attr::Include); includeId.has_value() && ncd.has_attr(*includeId)) {
            if (const std::vector<std::string>* args = ncd.attr_args(*includeId)) {
                const std::optional<CppStandard> target = m_actx.ctx().target().cppStandardLevel();
                for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
                    if (cppIncludeActiveAt(entry, target)) {
                        preprocIncludes.push_back(includeDirective(entry.header));
                    }
                }
            }
        }
        for (std::string include : m_actx.namespaces().scopeIncludeDirectives()) {
            preprocIncludes.push_back(std::move(include));
        }
    }

    // Логические библиотеки из `@[link("name")@]` — применяются ON-USE (recordUsedType);
    // `@[link(...)@]` области наследуются так же, как include.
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

    // Регистрация типа: нативный класс (kNativeClass) или нативный шаблон-класс (NativeTemplateTypeData,
    // категория значения = Group::kContainers + TemplateFlag).
    const auto native_keys = m_actx.types().typeStorageKeys(trustName);
    TypeId cls = INVALID_TYPE_ID;
    // (B): C++-имя генерируемого класса-обёртки = trust-имя класса (namespace — как в коде).
    // Обёртка создаётся, когда C++-имя класса ОТЛИЧАЕТСЯ от RHS (`MyStr ::= %std::string`).
    // Совпадение (`CountDel ::= %CountDel`) — чистый алиас на существующий C++-класс (обёртки нет).
    // Владелец «обёртка/алиас»: сравнение с полным trust-именем (квалифицированным), а не с
    // коротким `ncd.text()`.
    const std::string qualifiedTrustName = m_actx.types().qualifiedTypeName(trustName);
    const bool wrapperize = !importAlias && qualifiedTrustName != cppName;
    const std::string ownCppName = wrapperize ? qualifiedTrustName : cppName;
    // ГЕНЕРИРУЕМЫЙ класс-обёртка публикуется ПАКЕТНЫМ заголовком СВОЕГО модуля (артефакты
    // агрегируются — один заголовок на пакет): тип СВОЕГО пакета (программы) — в том же
    // агрегированном заголовке (include не нужен); тип чужого пакета (stdlib) — через `stdlib.hppt`.
    // `@[include@]` при этом остаётся инклудом БАЗИСА и собирается кодогеном при эмиссии самой обёртки.
    if (wrapperize) {
        preprocIncludes.clear();
        if (ModuleResolver* resolver = m_actx.ctx().moduleResolver(); resolver != nullptr && ownerModule.isValid() && resolver->isStdlibModule(ownerModule)) {
            preprocIncludes.push_back("#include \"" + moduleHeaderFileName(kStdlibPackageName) + "\"");
        }
    }
    if (!ncd.m_templateParams.has_value()) {
        cls = m_actx.registry().registrar().registerNativeClass(trustName, range, native_keys.front());
    } else {
        cls = m_actx.registry().registrar().registerNativeTemplate(trustName, range, native_keys.front(), /*process_pool=*/false);
    }
    if (cls == INVALID_TYPE_ID) {
        return; // дубликат - диагностика сформирована реестром
    }
    semantic::materializeTypeScopeRoles(m_actx, cls);
    // `@[dependent@]` на классе помечает тип (наследование/инстансы — те же базы/абстрактный
    // шаблон, см. `types/registry/dependent_type.hpp`). Ключ — канонический TypeId.
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Dependent)) {
        m_actx.registry().annotations().markDependentType(m_actx.ctx().readTypes().store().desugaredTypeId(cls));
    }
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Final)) {
        m_actx.registry().registrar().markFinal(cls);
    }
    // `@[container@]` — только на шаблоне: элементы контейнера читаются из типовых аргументов инстанса.
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Container)) {
        if (ncd.m_templateParams.has_value()) {
            m_actx.registry().annotations().markContainerType(m_actx.ctx().readTypes().store().desugaredTypeId(cls));
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, ncd.range(), trustName);
        }
    }
    // `@[ref_contract(<ownership>)@]` — единый контракт ссылки для импортируемого шаблона/класса
    // (`::-`): потребители получают capability тем же аксессором, что и встроенные виды ([fact.owner]).
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::RefContract)) {
        const AttrPool& attrs = m_actx.ctx().attrs();
        const auto refContractId = attrs.lookup(attr::RefContract);
        const std::vector<std::string>* refContractArgs = refContractId.has_value() ? ncd.attr_args(*refContractId) : nullptr;
        if (!importAlias) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractRestricted, ncd.range(), trustName);
        } else if (refContractArgs == nullptr || refContractArgs->empty() || refContractArgs->at(0).empty() || refContractArgs->size() > 3) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractRequires, ncd.range());
        } else if (const std::optional<RefOwnership> ownership = refOwnershipFromString(refContractArgs->at(0)); !ownership.has_value()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractUnknown, ncd.range(), refContractArgs->at(0));
        } else {
            RefAccessMode access = RefAccessMode::kNone;
            RefGuardKind guard = RefGuardKind::kNone;
            bool valid = true;
            if (refContractArgs->size() >= 2) {
                const std::optional<RefAccessMode> parsed = refAccessModeFromString(refContractArgs->at(1));
                if (parsed.has_value()) {
                    access = *parsed;
                } else {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractUnknownAxis, ncd.range(), "access", refContractArgs->at(1));
                    valid = false;
                }
            }
            if (valid && refContractArgs->size() >= 3) {
                const std::optional<RefGuardKind> parsed = refGuardKindFromString(refContractArgs->at(2));
                if (parsed.has_value()) {
                    guard = *parsed;
                } else {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractUnknownAxis, ncd.range(), "guard", refContractArgs->at(2));
                    valid = false;
                }
            }
            if (valid && guard != RefGuardKind::kNone && access != RefAccessMode::kGuarded) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRefContractGuardRequires, ncd.range(), refContractArgs->at(2));
                valid = false;
            }
            if (valid) {
                m_actx.registry().annotations().markRefContract(m_actx.ctx().readTypes().store().desugaredTypeId(cls),
                                                                referenceContractForAxes(*ownership, access, guard));
            }
        }
    }
    // Целевые C++-факты типа (C++-имя/шаблон/include/libs) — в контракт цели (`target`), НЕ в
    // языковую модель ([fact.owner]/[target.facts-owner]). Ключ — канонический (`TypeStore::cppFactsKeyOf`).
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
    m_actx.types().aliasTypeKeys(cls, native_keys, range);
    // Идентичность типа на УЗЛЕ-объявлении (ClassDecl) — для проверки доступа к членам из
    // контекста тела класса (`NamespaceScope::currentTypeBodyId`).
    materializeResolvedTypeId(ncd, cls);

    // Frame-тип и его возможности (`@[coroutine(awaitable, yieldable)@]`): протокол — ОДИН факт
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
    // Текущий объект `$0` (self) — для тел членов (member-level export): тип — сам нативный класс,
    // кодоген эмитит приёмник `(*this)` в out-of-class определении. Тот же приём, что у record.
    {
        Symbol selfSym;
        selfSym.name = stableSymbolName("$0");
        selfSym.type = QualType::fromTypeId(cls);
        selfSym.storage = Storage::Local;
        m_actx.symbols().declare(selfSym);
    }
    if (ncd.m_templateParams) {
        // Типовые параметры native-шаблона РАЗЛИЧИМЫ по ИНДЕКСУ: иначе несколько параметров слились бы
        // в один абстрактный `TemplateParam` и инстанциация методов/операторов
        // (`instantiateNativeTemplateMethod`) подставила бы только первый аргумент.
        std::size_t paramIndex = 0;
        std::vector<TypeId> declaredParams;
        std::vector<TypeId> declaredDefaults;
        declaredParams.reserve(ncd.m_templateParams->size());
        declaredDefaults.reserve(ncd.m_templateParams->size());
        bool hasPackParam = false;
        for (const auto& p : *ncd.m_templateParams) {
            if (!p) {
                ++paramIndex;
                continue;
            }
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            // ПАКЕТ-параметр (`<T...>`): переменная арность — фиксированную арность НЕ объявляем
            // (иначе строгая проверка отвергала бы `StdTuple<A,B,C>` при одном объявленном слоте).
            if (p->is<TemplateParam>() && p->as<TemplateParam>()->isTypePack) {
                hasPackParam = true;
            }
            // VALUE-параметр (NTTP `<N:Int32>`): compile-time ЗНАЧЕНИЕ своего типа, а не типовой
            // параметр (в identity типов, как и у функций, не входит).
            if (p->is<TemplateParam>()) {
                if (const std::optional<TypeId> valueType = semantic::valueTemplateParamType(m_actx.types(), *p->as<TemplateParam>()); valueType.has_value()) {
                    ps.type = QualType::fromTypeId(*valueType);
                    ps.decl = p.get();
                    ps.storage = Storage::Local;
                    m_actx.symbols().declare(ps);
                    declaredParams.push_back(*valueType);
                    declaredDefaults.push_back(INVALID_TYPE_ID);
                    ++paramIndex;
                    continue;
                }
            }
            // ДЕФОЛТ (`<T, Alloc = allocator<T>>`): `m_type` несёт тип-паттерн дефолта (не границу) —
            // резолвим его в типе владельца (объявленные выше параметры уже в скоупе) и регистрируем как
            // дефолт; параметр интернируется БЕЗ границы. ЕДИНЫЙ путь с `=`-декларациями builtin
            // (`type_decl_analyzer`): арность/дефолты native-шаблона — факт `.src`-объявления ([fact.owner]/[naming.generic-vs-concrete]).
            if (p->is<TemplateParam>()) {
                const auto& binder = *p->as<TemplateParam>();
                if (binder.isTemplateDefault) {
                    const TypeId def =
                        binder.m_type ? getUnqualifiedType(m_actx.types().resolveTypeRef(*binder.m_type).value_or(INVALID_TYPE_ID)) : INVALID_TYPE_ID;
                    const TypeId pt = m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(binder), cls, /*depth=*/0, paramIndex);
                    ps.type = QualType::fromTypeId(pt);
                    ps.decl = p.get();
                    ps.storage = Storage::Local;
                    m_actx.symbols().declare(ps);
                    declaredParams.push_back(pt);
                    declaredDefaults.push_back(def);
                    ++paramIndex;
                    continue;
                }
            }
            // Граница (`<T:Bound>`) — через единый `templateParamTypeId` (как record-шаблоны и `=`-декларации).
            const TypeId pt = p->is<TemplateParam>()
                                  ? semantic::templateParamTypeId(m_actx.types(), m_actx.registry(), *p->as<TemplateParam>(), cls, /*depth=*/0, paramIndex)
                                  : m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(*p), cls, /*depth=*/0, paramIndex);
            ps.type = QualType::fromTypeId(pt);
            ps.decl = p.get();
            ps.storage = Storage::Local;
            m_actx.symbols().declare(ps);
            declaredParams.push_back(pt);
            declaredDefaults.push_back(INVALID_TYPE_ID);
            ++paramIndex;
        }
        // Арность/дефолты native-шаблона — факт из объявления (единый источник, [fact.owner]); общий путь
        // резолвера валидирует аргументы по нему без хардкода имён/арности в компиляторе. Пакетные
        // шаблоны фиксированную арность не объявляют (переменная арность) — валидация для них пропускается.
        if (!hasPackParam) {
            m_actx.registry().registrar().setNativeTemplateParams(cls, std::move(declaredParams), std::move(declaredDefaults));
        }
    }

    // Ключ члена: статический = ПОЛНОЕ имя `ns::Class::name` (содержит '::'); экземплярный = последний
    // сегмент после '::'. Flags (native/static/const) — ПОЛЯ MethodKey; `^` разбирается из spelling.
    const auto memberKey = [](const std::string& expanded) -> MethodKey {
        std::string seg(utils::shortNameOf(expanded));
        MethodKey key = methodKeyFromSpelling(utils::stripMemberDotSigil(seg));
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

    for (auto& member : ncd.m_body) {
        if (!member) {
            continue;
        }
        // `member = value` в теле нативного класса — ПРИСВАИВАНИЕ существующему члену, а не
        // объявление: явная ошибка ([diag.fail-closed]), иначе дальнейший `requiredText(*member)` увидел бы текст '='.
        if (member->kind() == ParserToken::Kind::AssignOp) {
            const auto* assign = member->as<Binary>();
            const AstNodeBase* target = (assign != nullptr) ? assign->m_left.get() : nullptr;
            const std::string name = (target != nullptr) ? std::string(requiredText(*target)) : std::string();
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMemberEquals, member->range(), name);
            continue;
        }
        // Нативный класс-интерфейс: C++-сущность члена объявлена во внешнем заголовке,
        // поэтому новые стандартные/GNU-атрибуты на таком члене невыразимы.
        semantic::checkAttrApplicability(m_actx.ctx(), {member.get()}, semantic::AttrCarrier::NativeMember);
        if (member->is<FuncDecl>()) {
            checkThreadMemberApplicability(m_actx, *member->as<FuncDecl>());
        }
        // Вложенный ТИП-член нативного алиаса (`:name ::- T;`) — интерфейсный ЧЛЕН-ТИП.
        // Анализируется в текущем (класс-)скоупе: вводит короткое имя и резолвит цель; объявленный
        // тип регистрируется на дескрипторе владельца (`memberTypes`) и как глобальный символ
        // `Owner::name` (внешняя адресация). Обрабатывается ДО `requiredText(*member)`: у Binary-узла
        // типа текста нет (иначе ICE `requiredText`).
        if (member->kind() == ParserToken::Kind::TypeDecl) {
            auto* def = member->as<Binary>();
            AstNodeBase* lhs = (def != nullptr) ? def->m_left.get() : nullptr;
            const std::string shown = (lhs != nullptr) ? std::string(requiredText(*lhs)) : std::string("<type>");
            // Поддерживается ТОЛЬКО форма алиаса (`:name ::- T;`): объявление НОВОГО типа
            // (record/enum/variant) в теле нативного интерфейса невыразимо — C++-класс не эмитится.
            if (def == nullptr || !def->isTypeAlias() || lhs == nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeMemberType, member->range(), shown);
                continue;
            }
            m_core.analyzeNode(member);
            const auto* ident = lhs->as<IdentName>();
            if (ident == nullptr || ident->resolvedTypeId == INVALID_TYPE_ID) {
                continue; // диагностика уже выдана при анализе объявления
            }
            const std::string memberName{utils::shortNameOf(utils::stripTypeSigil(requiredText(*lhs)))};
            m_actx.registry().methods().addMemberType(cls, memberName, ident->resolvedTypeId);
            // Символы класс-скоупа не переживают выход из тела: адресуемость снаружи (`Owner::name`)
            // обеспечивает глобальный символ под квалифицированным именем (как статический член).
            Symbol qualified;
            qualified.name = stableSymbolName(m_actx.types().qualifiedTypeName(utils::stripTypeSigil(requiredText(*lhs))));
            qualified.type = QualType::fromTypeId(ident->resolvedTypeId);
            qualified.decl = member.get();
            m_actx.symbols().declareGlobal(qualified);
            continue;
        }
        // Раскрытие @:: в имени члена (VarDecl/FuncDecl - потомки IdentName): @::field → ns::Class::field.
        if (member->is<IdentName>()) {
            member->as<IdentName>()->expandQualified(m_actx.namespaces().namespacePath());
        }
        const std::string mname{requiredText(*member)};
        if (mname.empty()) {
            continue;
        }
        const bool isStatic = utils::isStaticName(mname);
        const MethodKey memberKeyValue = memberKey(mname);
        const std::string bare = memberKeyValue.name;
        // Операторы индексации нативного типа (`_getitem_` чтение, `_setitem_` запись) — ЕДИНСТВЕННЫЕ
        // члены, которым разрешена нативная привязка: их C++-доступ задаётся ПРОВЕРЯЕМЫМ примитивом
        // (`%seq_at`/`%at` → `trust::seq_at`; `%put` → insert-on-write), а не «экспортом символа члена».
        const bool isIndexOperator = bare == op::indexFunctionName() || bare == op::setItemFunctionName();
        // Экспорт нативного имени — только для свободных функций/переменных: член класса
        // публикуется через проекцию владельца, отдельный C/C++-символ ему не задаётся.
        const Decl* memberDecl = member->is<FuncDecl>() ? static_cast<const Decl*>(member->as<FuncDecl>())
                                                        : (member->is<VarDecl>() ? static_cast<const Decl*>(member->as<VarDecl>()) : nullptr);
        if (memberDecl != nullptr && memberDecl->bindsNativeCpp() && !isIndexOperator) {
            // `@[export@]` на члене отвергает единая матрица (носитель NativeMember, вызов выше) — не
            // дублируем; явный `@[export@]` на члене — ошибка (член публикуется проекцией владельца).
            const AstNodeAttr* memberAttrs = member->as_attr();
            const auto exportId = m_actx.ctx().attrs().lookup(attr::Export);
            const bool exportOnMember = memberAttrs != nullptr && exportId.has_value() && memberAttrs->has_attr(*exportId);
            if (exportOnMember) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeExportIs, member->range(), bare);
                continue;
            }
            // Иначе `:= %cpp` на члене — ДЕЛЕГАТ РАСШИРЕНИЯ: реализация — внешняя free-функция/
            // шаблон для данного типа (C++-декларацию члена не эмитим). Привязка сохраняется в
            // `MethodDelegates` ниже — единый путь с проверяемой индексацией `%seq_at`.
        }
        // Нативный класс описывает ИНТЕРФЕЙС: реализация членов — в C++-заголовке, поэтому член без
        // тела — forward (объявление интерфейса). Член С ТЕЛОМ в `::-`-ИМПОРТЕ — member-level export:
        // мы даём реализацию члена ВНЕШНЕГО класса; кодоген эмитит его OUT-OF-CLASS определение.
        // У СОЗДАВАЕМОГО класса (`::=`, обёртка/реализация) тело члена не эмитится и потерялось бы.
        if (member->kind() == ParserToken::Kind::FuncDecl) {
            const bool memberHasBody = !static_cast<const FuncDecl&>(*member).isForwardDeclaration();
            if (memberHasBody && !isIndexOperator) {
                if (!importAlias) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeClassMember, member->range(), bare);
                    continue;
                }
                // `::-`-импорт: реализацию члена ВНЕШНЕГО класса даём мы (member-level export). ОБЩИЙ
                // конвейер анализирует сигнатуру/тело (`ClassDecl` пропущен семантическим проходом
                // `doSkip`, иначе тело не типизируется, а DSL-маркеры `@…` дошли бы до кодогена).
                // Регистрацию члена в MethodTable выполняет ручной путь ниже (единый путь нативного
                // интерфейса) — он НЕ пропускается.
                m_core.analyzeNode(member);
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
        // Сигнатуру члена материализуем ДО регистрации: неразрешённая аннотация обязана дать
        // обычную диагностику (иначе HIR-верификатор падает ICE). См. `materializeMemberSignatureTypes`.
        if (member->kind() == ParserToken::Kind::FuncDecl) {
            semantic::materializeMemberSignatureTypes(m_actx, static_cast<FuncDecl&>(*member));
        }
        // '^' нормализуется AST в attr::Const — константность читаем из атрибута.
        const AstNodeAttr* memberAttr = member->as_attr();
        const bool memberIsConst = memberAttr != nullptr && memberAttr->has_attr(m_actx.ctx().attrs(), attr::Const);
        staticKey.isConst = memberIsConst;
        MethodKey instanceKey = memberKeyValue;
        instanceKey.isConst = memberIsConst;
        if (bare.empty()) {
            continue;
        }
        if (op::isSystemName(bare) && !op::isOperatorFunctionName(bare) && bare != op::printDataFunctionName() && bare != op::boolConversionFunctionName()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystemName, member->range(), bare);
            continue;
        }
        // Оператор-метод (FuncDecl с m_isOperator): имя - СИМВОЛ (`==`, `()`, `[]`), правило
        // ведущей '.' к нему НЕ применяется (оператор не именованный член класса).
        const bool isOperatorMember = member->kind() == ParserToken::Kind::FuncDecl && static_cast<const FuncDecl&>(*member).m_isOperator;
        // Логическая конверсия `Bool` — тоже не именованный член (dunder-символ), правило '.' не применять.
        const bool isBoolConversionMember =
            member->kind() == ParserToken::Kind::FuncDecl && static_cast<const FuncDecl&>(*member).text() == op::boolConversionFunctionName();

        if (isStatic) {
            // Статический член: СТРУКТУРНЫЙ ключ с полным `ns::Class::name` (isStatic=true).
            // C++-имя = последний сегмент (bare). Регистрируем
            // как член типа (доступ Cls.field / Cls::field → cppName::name) и как статическую переменную
            // в скоупе (анализатор имён).
            if (member->kind() == ParserToken::Kind::FuncDecl) {
                auto& f = static_cast<FuncDecl&>(*member);
                f.m_nativeInterfaceMember = true;
                // Статический член нативного класса: C++-объявление не эмитится, а C++-имя и
                // `@[include@]` кодоген берёт из типа-владельца (`m_nativeOwner`). Отдельной
                // нативной привязки у члена НЕТ: проекция владельца — единственный источник.
                f.m_nativeOwner = cls;
                const TemplateBinders memberBinders = combinedBinders(classBinders, f);
                const bool isVirtual = semantic::methodDeclaresVirtual(m_actx.ctx().attrs(), f);
                const auto ft = semantic::registerMethodSignature(m_actx, cls, staticKey, f, memberBinders, "static member", bare, isVirtual);
                if (!ft) {
                    continue;
                }
                if (!f.hasBody()) {
                    analyzeCallableDefaults(f);
                }
                Symbol ss;
                ss.name = stableSymbolName(mname);
                ss.type = QualType::fromTypeId(*ft);
                ss.decl = member.get();
                ss.storage = Storage::Static;
                ss.overloads.push_back(f.declId()); // запись уже создана registerMethodSignature (тот же DeclId)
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
                // Тип статического члена материализуется в узел (факт семантики [layer.syntax-semantics-boundary]): кодоген печатает
                // определение `<owner>::<member> = init;` по `inferredType`, не резолвя имя ([backend.no-reanalysis]).
                // Квалификаторы аннотации типа (`@[reftype(ptr)@] Char^`) живут в `IdentType::resolvedState`
                // (их применил `resolveTypeRef`); attrs узла объявления применяет `applyRefAttrs`.
                // Без этого нативный указатель-статик терял вид ссылки ([fact.owner]/[fact.single-derivation]).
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
                m_actx.registry().methods().addMethod(cls, staticKey, memberFn, vd.declId(), {}, {}, {}, Visibility::Public);
                Symbol ss;
                ss.name = stableSymbolName(mname);
                ss.type = fieldState;
                ss.decl = member.get();
                ss.storage = Storage::Static;
                vd.m_nativeOwner = cls; // C++-имя и @[include@] печатает кодоген по владельцу
                m_actx.symbols().declare(ss);
                m_actx.symbols().declareGlobal(ss); // персистентно: поиск по `... = ns`
            }
            continue;
        }

        // Экземплярный член: без ведущей '.' → -Wclass-member-dot (по умолчанию ignore).
        // Оператор-метод исключён: его имя - символ, а не именованный член.
        if (mname.front() != '.' && !isOperatorMember && !isBoolConversionMember) {
            m_actx.ctx().report(member->range(), semantic::DiagId::ClassMemberDot, "class member '{}' should be registered with a leading '.' (use '.{}')",
                                mname, bare);
        }
        const MethodKey& ikey = instanceKey;
        if (member->kind() == ParserToken::Kind::FuncDecl) {
            auto& f = static_cast<FuncDecl&>(*member);
            f.m_nativeInterfaceMember = true;
            const TemplateBinders memberBinders = combinedBinders(classBinders, f);
            const bool isVirtual = semantic::methodDeclaresVirtual(m_actx.ctx().attrs(), f);
            // Оператор-метод нативного класса: валидация формы + запись в MethodTable — общей точкой
            // `registerMemberOperator` (та же, что у user-record); иначе объявление принималось бы
            // МОЛЧА (асимметрия).
            if (f.m_isOperator) {
                if (!semantic::registerMemberOperator(m_actx, cls, ikey, f, memberBinders, isVirtual)) {
                    continue;
                }
            } else {
                // Логическая конверсия `Bool(): Bool` — member, без параметров.
                if (f.text() == op::boolConversionFunctionName() && !semantic::validateBoolConversionDecl(m_actx.ctx(), f, /*isMember=*/true)) {
                    continue;
                }
                const std::string ctorName{utils::shortNameOf(utils::stripTypeSigil(trustName))};
                if (!f.hasBody() && !f.m_type && bare != ctorName) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeMethod, f.range(), bare);
                    continue;
                }
                if (!semantic::registerMethodSignature(m_actx, cls, ikey, f, memberBinders, "method", bare, isVirtual)) {
                    continue;
                }
                if (bare == ctorName) {
                    // Индекс конструкторов владельца ([fact.delegated]): native ctor регистрируется по TypeId.
                    m_actx.registry().methods().addConstructor(cls, f.declId());
                }
            }
            semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
            if (!f.hasBody()) {
                analyzeCallableDefaults(f);
            }
            if (f.bindsNativeCpp()) {
                // Нативная привязка члена — делегат целевого C++-вызова ([target.facts-owner]): `%seq_at` (проверяемая
                // индексация) ИЛИ расширение `%fn`/`%trust::fn` (free-функция/шаблон для данного типа).
                // Spelling сохраняется ЦЕЛИКОМ — форму (member vs free) выводит кодоген (`::` ⇒ free).
                const std::string_view native = m_actx.ctx().declCppFacts().cppNameOf(f.declId());
                if (!native.empty()) {
                    m_actx.ctx().target().methodDelegates().set(m_actx.ctx().readTypes().store().desugaredTypeId(cls), bare, std::string(native));
                }
            }
        } else if (member->kind() == ParserToken::Kind::VarDecl) {
            auto& vd = static_cast<VarDecl&>(*member);
            if (vd.has_attr(m_actx.ctx().attrs(), attr::Container)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, vd.range(), bare);
            }
            if (vd.has_attr(m_actx.ctx().attrs(), attr::Releases)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReleasesNotMethod, vd.range(), bare);
            }
            const auto ftype = resolveClassFieldType(m_actx, vd, bare);
            if (!ftype) {
                continue;
            }
            const TypeId memberFn = m_actx.registry().interner().getOrCreateFunctionType(*ftype, {});
            if (m_actx.ctx().readTypes().methods().hasOwnMemberName(cls, ikey)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMemberIs, vd.range(), bare);
                continue;
            }
            m_actx.registry().methods().addMethod(cls, ikey, memberFn, vd.declId(), {}, {}, {}, vd.visibility);
        }
    }

    // Capability `static_view`: вычисляется по структуре объявления автоматически; явный
    // `@[static_view@]` проверяется тем же предикатом и при несоответствии даёт диагностику.
    {
        const StaticViewShape shape = checkStaticViewShape(m_actx, cls, ncd, importAlias);
        if (shape.ok) {
            m_actx.registry().markStaticViewType(cls);
        } else if (ncd.has_attr(m_actx.ctx().attrs(), attr::StaticView)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticViewRequires, ncd.range(), trustName, shape.reason);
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
        // Единая матрица применимости: база — носитель BaseClass (допускает `@[virtual@]`).
        semantic::checkAttrApplicability(m_actx.ctx(), {base.type.get()}, semantic::AttrCarrier::BaseClass);
        std::string baseText;
        const TypeId baseId = semantic::resolveBaseTypeRef(m_actx, *base.type, baseText);
        if (baseId == INVALID_TYPE_ID) {
            continue;
        }
        if (!m_actx.ctx().readTypes().store().isRecordType(baseId)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseType, base.type->range(), baseText, typeName);
            continue;
        }
        if (m_actx.ctx().readTypes().store().isFinalType(baseId)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBaseIsFinal, base.type->range(), baseText);
        }
    }
}

} // namespace trust
