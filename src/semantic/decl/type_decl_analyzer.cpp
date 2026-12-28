#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/type_attr_check.hpp"
#include "analysis/builtin_class.hpp"
#include "location/module_name.hpp"
#include "module_api/module_resolver.hpp"
#include "types/type_data.hpp"
#include "types/types.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/decl/cpp_std_requirement.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/type_set.hpp"
#include "semantic/typer/template_param.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/call_binding.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/token.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/enum_variant_decl.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "target/target.hpp"
#include "target/cpp_include.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"
#include <map>
#include <set>
#include <string>
#include <utility>

namespace trust {

namespace semantic {

namespace {

enum class AsyncMarkIssue { NonNativeType, InvalidCarrier };

void reportAsyncMarks(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what, AsyncMarkIssue issue) {
    const AttrPool& attrs = ctx.attrs();
    // Один атрибут может быть привязан к нескольким носителям одной позиции — одна диагностика.
    std::set<AttrId> reported;
    for (const AstNodeBase* carrier : carriers) {
        const AstNodeAttr* node = carrier != nullptr ? carrier->as_attr() : nullptr;
        if (node == nullptr) {
            continue;
        }
        for (const std::string_view mark : {attr::Coroutine, attr::Awaitable}) {
            const auto id = attrs.lookup(mark);
            if (!id.has_value() || !node->has_attr(*id) || !reported.insert(*id).second) {
                continue;
            }
            if (issue == AsyncMarkIssue::NonNativeType) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticDeclares, node->range(), mark, what);
            } else {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticCannotBe, node->range(), mark, what);
            }
        }
    }
}

} // namespace

void reportAsyncMarksOnNonNativeType(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what) {
    reportAsyncMarks(ctx, carriers, what, AsyncMarkIssue::NonNativeType);
}

void reportAsyncMarksOnInvalidCarrier(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, std::string_view what) {
    reportAsyncMarks(ctx, carriers, what, AsyncMarkIssue::InvalidCarrier);
}

} // namespace semantic

namespace {

bool carriesAttr(const AstNodeBase* node, AttrId id) {
    const auto* attr = node != nullptr ? node->as_attr() : nullptr;
    return attr != nullptr && attr->has_attr(id);
}

/// Единая привязка делегата C++-имени метода-члена builtin-`=`-реализации: нативная привязка
/// `%name ...` (C++-имя в `DeclCppFacts`) либо trust-цель `:= name ...`. Кодоген эмитит вызов
/// члена по этому имени. Используется обеими ветками `=`-цикла (член контракта и доп. член).
void bindBuiltinMemberDelegate(AnalysisContext& actx, TypeId owner, std::string_view bare, const FuncDecl& f) {
    std::string delegate;
    if (const std::string_view native = actx.ctx().declCppFacts().cppNameOf(f.declId()); !native.empty()) {
        delegate = std::string(utils::bareName(native));
    } else if (const std::string* d = f.forwardingTarget(); d != nullptr && semantic::validateDelegationTarget(actx.ctx(), f)) {
        delegate = std::string(utils::bareName(*d));
    }
    if (!delegate.empty()) {
        actx.ctx().target().methodDelegates().set(actx.ctx().readTypes().store().desugaredTypeId(owner), std::string(bare), std::move(delegate));
    }
}

} // namespace

// TypeName резолвится через resolveTypeRef (материализует факт в узле, включая шаблонные
// инстанциации); Ident - имя типа из таблицы символов (ссылка на переменную справа - ошибка).
TypeId DeclAnalyzer::resolveAliasTargetType(const AstNodeBase& right, std::string_view opSpelling) {
    if (right.kind() == ParserToken::Kind::TypeName) {
        // [naming.generic-vs-concrete]: цель алиаса может быть АБСТРАКТНЫМ builtin-маркером-ШАБЛОНОМ (`:TVector ::- :Vector;`,
        // `:TVector ::- :Vector;`): как тип-ЗНАЧЕНИЕ bare `:std::basic_string` требует аргументов, но как ЦЕЛЬ
        // алиаса абстрактный маркер валиден. Резолвим по имени ОБЩИМ предикатом (isBuiltinType +
        // native-template-маркер с пустыми аргументами) — без списка конкретных имён ([naming.generic-vs-concrete]).
        // Квалифицированные/шаблонные цели (`X<...>`) идут обычным путём resolveTypeRef.
        // Проверка — по УЗЛУ (не по тексту): `requiredText` для `:std::pair<:K,:V>` даёт лишь
        // базовое имя, поэтому текстовый поиск `<` ошибочно матчил бы шаблонную цель.
        const auto* tnNode = right.as<IdentType>();
        if (tnNode != nullptr && !tnNode->isTemplate() && !tnNode->isMemberType()) {
            const auto& store = m_actx.ctx().readTypes().store();
            if (const auto marker = m_actx.types().lookupTypeName(utils::stripTypeSigil(requiredText(right)))) {
                const TypeId canon = store.desugaredTypeId(*marker);
                // [naming.generic-vs-concrete]: цель алиаса — АБСТРАКТНЫЙ маркер нативного ШАБЛОНА (builtin `:std::basic_string`/`:Vector`/
                // `:Optional` ЛИБО пользовательский `std::pair`/`std::map`). Как тип-ЗНАЧЕНИЕ bare
                // шаблон требует аргументов; как ЦЕЛЬ алиаса маркер валиден (связывание имени).
                if (store.isNativeTemplateType(canon) && store.nativeTemplateArgs(canon).empty()) {
                    // Материализация факта на узле (как у resolveTypeRef): HIR-verify требует
                    // `resolvedTypeId` у TypeName-аннотации.
                    m_actx.types().recordTypeName(right, canon);
                    return canon;
                }
            }
        }
        const TypeId id = m_actx.types().resolveTypeRef(right).value_or(INVALID_TYPE_ID);
        if (id == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, right.range(), requiredText(right));
            return id;
        }
        // Квалификаторы цели (`@[reftype(...)@]`/policy) материализованы в `resolvedState`, а
        // `resolveTypeRef` возвращает лишь identity: без этого алиас на ссылочный тип терял вид
        // (`:S ::- :@[reftype("shared")@] Int32;` давал S ≡ Int32 в семантике).
        if (tnNode != nullptr && tnNode->resolvedState.isValid()) {
            const TypeId materialized = tnNode->resolvedState.getTypeId();
            if (materialized != INVALID_TYPE_ID) {
                return materialized;
            }
        }
        return id;
    }
    if (right.kind() == ParserToken::Kind::Ident) {
        // Модульно-квалифицированная ссылка (`\lib::T`) - единый путь резолва типа
        // (resolveTypeRef ограничивает поиск экспорт-набором указанного модуля).
        if (const auto* ident = right.as<IdentName>(); ident != nullptr && ident->moduleRef.has_value()) {
            const TypeId id = m_actx.types().resolveTypeRef(right).value_or(INVALID_TYPE_ID);
            if (id == INVALID_TYPE_ID) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, right.range(), requiredText(right));
            }
            return id;
        }
        // Голое имя типа без сигила (`:B ::- Int32;`): реестр типов + видимость объявления.
        if (const auto named = m_actx.types().lookupTypeName(requiredText(right)); named.has_value()) {
            return *named;
        }
        const Symbol* vs = m_actx.symbols().resolve(requiredText(right));
        if (!vs) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUndefined, right.range(), requiredText(right));
            return INVALID_TYPE_ID;
        }
        if (vs->decl->kind() != ParserToken::Kind::TypeDecl) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRight, right.range(), opSpelling, requiredText(right));
            return INVALID_TYPE_ID;
        }
        const TypeId id = vs->type.getTypeId();
        if (id == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeOf, right.range(), requiredText(right));
        }
        return id;
    }
    return INVALID_TYPE_ID;
}

void DeclAnalyzer::analyzeNativeClassDecl(Binary& binary_node, ClassDecl& ncd, std::string_view typeName, bool importAlias) {
    analyzeClassDecl(ncd, binary_node.module, importAlias);
    // Требование стандарта `@[cpp_std@]` объявления нативного класса — в целевые факты типа ON-USE
    // (сам тип регистрируется всегда; проверка требования — на использовании, не на загрузке модуля).
    materializeDeclaredTypeCppStd(m_actx.ctx(), ncd.resolvedTypeId, {binary_node.m_left.get(), &binary_node, &ncd});
    const auto id = m_actx.types().lookupTypeName(std::string(typeName));
    if (id.has_value() && binary_node.m_left) {
        m_actx.types().recordTypeName(*binary_node.m_left, *id);
    }
}

void DeclAnalyzer::analyzeTypeDecl(Binary& binary_node) {
    // Атрибуты, не применимые к объявлению ТИПА: `@[thread@]`/`@[thread_safe@]` относятся к типу
    // как annotation-носителю (переменная/поле/параметр). Остальные (thread_local/virtual/override/
    // const/constexpr) отвергает единая матрица применимости.
    {
        for (std::string_view name : {std::string_view(attr::Thread)}) {
            const auto id = m_actx.ctx().attrs().lookup(name);
            if (!id.has_value()) {
                continue;
            }
            if (carriesAttr(&binary_node, *id) || carriesAttr(binary_node.m_left.get(), *id) || carriesAttr(binary_node.m_right.get(), *id)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeDoesNot, binary_node.range(), name);
            }
        }
    }
    // Экспорт публикует C/C++-символ свободной функции/переменной; у типа такого символа нет.
    // Применимость `@[export@]` к типу отвергает единая матрица (`checkAttrApplicability`, ниже) —
    // здесь её не дублируем (один владелец правила «атрибут × носитель», [fact.owner]).
    // `=` (TYPE_DEFINE) - две формы: реализация/доопределение УЖЕ объявленного типа и ВТОРОЕ имя
    // существующего типа. `::-` (ALIAS_TYPE) - только второе имя. `::=` создаёт новый тип.
    if (binary_node.isTypeDefine() || binary_node.isTypeAlias()) {
        analyzeTypeDefine(binary_node);
        return;
    }

    auto* left = binary_node.m_left.get();
    // Имя типа слева от `::=`: `Name` (Ident) или `:Name` (TypeName, напр. в `:Point ::= :Struct{...}`).
    if (!left || (left->kind() != ParserToken::Kind::Ident && left->kind() != ParserToken::Kind::TypeName)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeDeclaration, binary_node.range());
        return;
    }

    std::string type_name = std::string(requiredText(*left));
    // `@[thread_safe@]` — маркер ТИПА при его объявлении/определении: им помечается сам тип,
    // а использования этого типа (переменная/поле/параметр) обязаны иметь тот же маркер.
    if (const auto safeId = m_actx.ctx().attrs().lookup(attr::ThreadSafe); safeId.has_value()) {
        if (carriesAttr(&binary_node, *safeId) || carriesAttr(binary_node.m_left.get(), *safeId) || carriesAttr(binary_node.m_right.get(), *safeId)) {
            m_actx.registry().annotations().markThreadSafeType(std::string(utils::stripTypeSigil(type_name)));
        }
    }
    // Материализация «имя объявления обозначает тип»: кодоген читает `resolvedTypeId`, не резолвит
    // имя в реестре. Регистрация могла не состояться (диагностика уже выдана) - тогда no-op.
    // Заодно — требование `@[cpp_std@]` объявления в целевые факты типа (проверка ON-USE, не на загрузке).
    const auto recordDeclaredName = [&](TypeId id) {
        if (id != INVALID_TYPE_ID) {
            m_actx.types().recordTypeName(*left, id);
            materializeDeclaredTypeCppStd(m_actx.ctx(), id, {left, &binary_node});
        }
    };
    const auto recordRegisteredName = [&]() {
        if (auto id = m_actx.types().lookupTypeName(type_name)) {
            recordDeclaredName(*id);
        }
    };
    const std::string_view short_type_name = utils::shortNameOf(utils::stripTypeSigil(type_name));
    if (utils::isCppReservedIdent(utils::encodeIdent(short_type_name))) {
        m_actx.ctx().report(left->range(), semantic::DiagId::ReservedIdentifier,
                            "type identifier '{}' is reserved in C++ ('__' or '_' followed by an uppercase letter); rename it", type_name);
    }
    if (op::isSystemName(short_type_name)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystem, left->range(), type_name);
        return;
    }
    // `Function` — зарезервированное имя встроенного конструктора функционального типа
    // (только в глобальной области; в namespace допустим `ns::Function`).
    if (semantic::isGlobalTypeNameInScope(m_actx, type_name) && short_type_name == type_category::Function) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameFunction, left->range());
        return;
    }

    // Встроенное имя предобъявлено в ГЛОБАЛЬНОЙ области: `::=` создаёт НОВЫЙ тип и потому запрещён.
    // В namespace-блоке (`Sass:: { String ::= ...; }`) это самостоятельное имя; реализация — `=`.
    if (semantic::isGlobalTypeNameInScope(m_actx, type_name) && m_actx.ctx().readTypes().names().isBuiltinTypeName(short_type_name)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBuiltIn, left->range(), type_name);
        return;
    }
    if (!semantic::checkTypeNameConflictsWithNamespace(m_actx, type_name, left->range())) {
        return;
    }

    auto* right = binary_node.m_right.get();
    if (!right) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeMustHave, binary_node.range(), type_name);
        return;
    }

    // Стандартные C++-атрибуты объявления типа: вид носителя зависит от формы объявления.
    // `::-`/именованный набор не имеют C++-декларации → любые новые атрибуты отвергаются.
    {
        semantic::AttrCarrier typeCarrier = semantic::AttrCarrier::TypeSynonym;
        switch (right->kind()) {
        case ParserToken::Kind::ClassDecl:
        case ParserToken::Kind::StructDecl:
        case ParserToken::Kind::DictLiteral:
            typeCarrier = semantic::AttrCarrier::Type;
            break;
        case ParserToken::Kind::TypeName:
        case ParserToken::Kind::Ident:
            typeCarrier = semantic::AttrCarrier::TypeAlias;
            break;
        default:
            typeCarrier = semantic::AttrCarrier::TypeSynonym;
            break;
        }
        semantic::checkAttrApplicability(m_actx.ctx(), {&binary_node, left, right}, typeCarrier);
    }
    // Forward-объявление (нативного) класса `Pair ::= %std::pair<T1,T2>{...};`:
    // RHS - ClassDecl (trust-имя слева, нативное C++-имя из RHS, члены-интерфейс).
    if (right->kind() == ParserToken::Kind::ClassDecl) {
        // `::=` для нативного класса СОЗДАЁТ НОВЫЙ номинальный trust-класс. Для импорта
        // существующего C++-класса с сохранением ABI — оператор алиаса `::-`.
        m_actx.ctx().report(binary_node.range(), semantic::DiagId::NativeImportAlias,
                            "native class '{}' is imported with '::=', which creates a NEW nominal class; use '::-' to import the native class "
                            "preserving its C++ ABI",
                            type_name);
        analyzeNativeClassDecl(binary_node, static_cast<ClassDecl&>(*right), type_name, /*importAlias=*/false);
        return;
    }

    // Объявление пользовательского Record-типа (Struct/Class) `:Name ::= :Base{, :Base}{ ... };`:
    // RHS - RecordDecl. Struct vs Class определяется базой (семантика → Group TypeKind).
    if (right->kind() == ParserToken::Kind::StructDecl) {
        analyzeRecordDecl(binary_node);
        recordRegisteredName();
        return;
    }

    // Не нативный класс/record (enum/variant/алиас/набор): асинхронный протокол объявляется только
    // на нативном типе (канонический носитель метки — имя после ':': `: @[coroutine@] Name ...`).
    semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&binary_node, left, right}, "the type declaration '" + type_name + "'");

    // Enum/Variant-объявление (ПОСТФИКС `(...):Enum`/`(...):Variant`, НЕ префикс `:Enum(...)`):
    // правая часть - DictLiteral с аннотацией «Enum»/«Variant». Голые члены = безнарные (валидны).
    // Классификация формы — единый предикат `enumVariantDeclKindOf` ([fact.single-derivation]): постфикс vs type-call.
    if (right->kind() == ParserToken::Kind::DictLiteral) {
        switch (enumVariantDeclKindOf(static_cast<const DictLiteralNode&>(*right))) {
        case EnumVariantDeclKind::Enum:
            analyzeEnumDecl(binary_node);
            recordRegisteredName();
            return;
        case EnumVariantDeclKind::Variant:
            analyzeVariantDecl(binary_node);
            recordRegisteredName();
            return;
        case EnumVariantDeclKind::None:
            break;
        }
    }

    // Далее — алиас/набор значений базового типа (не нативный класс и не record).
    // Определяем базовый TypeId правой части (имя типа: алиас или встроенный).
    TypeId base_id = INVALID_TYPE_ID;
    if (right->kind() == ParserToken::Kind::TypeName || right->kind() == ParserToken::Kind::Ident) {
        // y ::= Int; / y ::= :Int32; - alias на существующий тип (новый ТИП).
        base_id = resolveAliasTargetType(*right, "::=");
        if (base_id == INVALID_TYPE_ID) {
            return;
        }
    } else if (right->kind() == ParserToken::Kind::TypeSet) {
        m_actx.types().markTypeSetType(*right);
        // Набор допустимых типов `Name ::= :A + :B;` / `Name ::= ~~(:IView);`: ЕДИНЫЙ вход
        // `internTypeSet` (валидация комбинации + интернирование по СОСТАВУ — эквивалентный
        // inline-набор даст тот же TypeId; имя объявления даёт резолв имени). Структурная ветка в
        // именованном наборе разрешена: он выражает ИНТЕРФЕЙС (граница), разворачиваемый в позиции
        // параметра в скрытый типовой параметр.
        const std::optional<TypeId> set_id = semantic::internTypeSet(m_actx.types(), m_actx.registry(), m_actx.ctx().diag(), type_name,
                                                                     static_cast<const Sequence&>(*right), /*allowStructural=*/true);
        if (!set_id) {
            return; // ошибки комбинации уже выданы / имя занято
        }
        if (!semantic::bindTypeName(m_actx, m_core, type_name, *set_id, &binary_node, left->range())) {
            return;
        }
        recordDeclaredName(*set_id);
        return;
    } else {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnsupportedType, right->range());
        return;
    }

    // Регистрация алиаса в реестре типов (метаданные TypeId). Тип-алиас с trust-условиями
    // (непустой m_trust после имени) помечается битом trust в TypeKind - семантический
    // дифференциатор идентичности (и защита от авто-вывода типа, см. typeExpr).
    const auto alias_keys = m_actx.types().typeStorageKeys(binary_node, type_name);
    TypeId alias_id = m_actx.registry().registrar().registerType(type_name, base_id, {}, right->range(), !binary_node.m_trust.empty(), alias_keys.front());
    if (alias_id != INVALID_TYPE_ID && binary_node.visibility == AstNodeBase::Visibility::Protected) {
        m_actx.registry().registrar().markProtected(alias_id);
    }
    if (alias_id == INVALID_TYPE_ID) {
        return; // дубликат - диагностику сформировал реестр
    }
    semantic::checkDeclarationExportVisibility(m_actx, base_id, right->range(), "type alias '" + type_name + "'");
    m_actx.types().aliasTypeKeys(alias_id, alias_keys, left->range());
    semantic::materializeTypeScopeRoles(m_actx, alias_id);
    recordDeclaredName(alias_id);
    if (right->kind() == ParserToken::Kind::Ident) {
        m_actx.types().recordTypeName(*right, base_id); // база алиаса обозначает тип
    }

    // Биндинг имени алиаса в текущем скоупе (shadowing/коллизии через скоуп-стек).
    if (!semantic::bindTypeName(m_actx, m_core, type_name, alias_id, &binary_node, left->range())) {
        return;
    }

    // Trust-условия типа: резолв имён + обработка по -Wsolver/--solver-mode (verify/MEMORY.md).
    m_core.trust().processTrustConditions(binary_node.m_trust, binary_node);
}

void DeclAnalyzer::analyzeTypeDefine(Binary& binary_node) {
    auto* left = binary_node.m_left.get();
    if (!left || (left->kind() != ParserToken::Kind::Ident && left->kind() != ParserToken::Kind::TypeName)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeDefinition, binary_node.range());
        return;
    }
    const std::string type_name{requiredText(*left)};

    auto* right = binary_node.m_right.get();
    if (!right) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeMustHave, binary_node.range(), type_name);
        return;
    }
    // ADOPTION: `Name ::- TTemplate<:Arg> { extensions }` — привязка к инстансу trust-шаблона БЕЗ
    // смены TypeId. `Name` может быть предобъявленным (builtin/пользовательским): тогда сохраняет СВОЙ
    // TypeId и получает интерфейс инстанса + C++-проекцию аргумента (`BigInteger ::- TBigInteger<:BigIntegerGmp>`);
    // иначе `Name` — НОВОЕ имя типа-инстанса (тот же TypeId, что у инстанса).
    if (right->kind() == ParserToken::Kind::ClassDecl && static_cast<ClassDecl&>(*right).isTemplateAdoption()) {
        auto& ncd = static_cast<ClassDecl&>(*right);
        const auto declaredId = m_actx.types().lookupTypeName(type_name);
        const auto tmplId = m_actx.types().lookupTypeName(ncd.m_adoptionTemplateName);
        if (!tmplId.has_value() || !m_actx.ctx().readTypes().store().isRecordTemplate(*tmplId)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, right->range(), ncd.m_adoptionTemplateName);
            return;
        }
        std::vector<TypeId> args;
        bool argsOk = true;
        for (const auto& argNode : ncd.m_adoptionArgTypes) {
            const TypeId a = argNode != nullptr ? m_actx.types().resolveTypeRef(*argNode).value_or(INVALID_TYPE_ID) : INVALID_TYPE_ID;
            if (a == INVALID_TYPE_ID) {
                argsOk = false;
                break;
            }
            args.push_back(a);
        }
        if (!argsOk || args.size() != m_actx.ctx().readTypes().store().templateParamsOf(*tmplId).size()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, right->range(), ncd.m_adoptionTemplateName);
            return;
        }
        // Инстанс: SELF-тип `T` = предобъявленный `Name` (сохранение identity) либо тип-аргумент
        // (для НОВОГО имени). Аргумент `args` (`:BigIntegerGmp`) — НОСИТЕЛЬ C++-представления.
        // Члены читаем материализующе (memberKeysOf) — raw `methodsOf` их не материализует.
        const std::size_t paramCount = args.size();
        const std::vector<TypeId> selfArgs = declaredId.has_value() ? std::vector<TypeId>(paramCount, *declaredId) : args;
        const TypeId instance = m_actx.registry().interner().getOrCreateRecordTemplateInstance(*tmplId, selfArgs);
        if (instance == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, right->range(), ncd.m_adoptionTemplateName);
            return;
        }
        const auto& store = m_actx.ctx().readTypes().store();

        if (!declaredId.has_value()) {
            // НОВОЕ имя для типа-инстанса (тот же TypeId): интерфейс уже у инстанса — только привязка имени.
            const auto alias_keys = m_actx.types().typeStorageKeys(binary_node, type_name);
            if (m_actx.registry().names().aliasTypeName(instance, alias_keys.front(), type_name, left->range()) == INVALID_TYPE_ID) {
                return;
            }
            semantic::checkDeclarationExportVisibility(m_actx, instance, right->range(), "type alias '" + type_name + "'");
            m_actx.types().aliasTypeKeys(instance, alias_keys, left->range());
            m_actx.types().recordTypeName(*left, instance);
            if (!semantic::bindTypeName(m_actx, m_core, type_name, instance, &binary_node, left->range())) {
                return;
            }
            return;
        }

        const TypeId targetId = *declaredId;
        // ОДНА реализация на builtin-TypeId (как у `=`-пути): повторное определение игнорируется с
        // `-Wbuiltin-override` — иначе интерфейс молча наращивался бы второй реализацией.
        if (store.isBuiltinType(targetId) && m_actx.ctx().target().typeCppFacts().hasUser(store.cppFactsKeyOf(store.desugaredTypeId(targetId)))) {
            if (const Severity sever = m_actx.ctx().opts().get(semantic::DiagId::BuiltinOverride); sever != Severity::Ignore) {
                m_actx.ctx().diag().report(sever, left->range(), semantic::DiagId::BuiltinOverride,
                                           "built-in type '{}' already has an implementation; redefinition is ignored (silence with -Wbuiltin-override=ignore)",
                                           type_name);
            }
            return;
        }
        // Перенос интерфейса инстанса в overlay target (методы — нативная проекция на C++-класс
        // аргумента; C++-имя члена = trust-имени, т.к. методы шаблона объявлены как форварды `:= ...`).
        TypeSystem& types = m_actx.registry();
        const auto& methodsZone = m_actx.ctx().readTypes().methods();
        // [call.single-entity-and-axes]: перенесённые методы получают синтетическое объявление с валидным DeclId (не AST-узел).
        const DeclId transferDecl = declarationIdOf(binary_node);
        EXPECT(transferDecl.isValid() && "builtin transfer declaration must carry DeclId (assigned before semantics)");
        const std::uint32_t ownerHash = transferDecl.ownerHash();
        for (const MethodKey& key : methodsZone.memberKeysOf(instance)) {
            const auto ref = methodsZone.findMethodInfo(instance, key);
            if (!ref.has_value()) {
                continue;
            }
            const DeclId syntheticDecl = syntheticDeclId(ownerHash, "builtin.method:" + std::to_string(targetId.raw()) + ":" + key.name);
            m_actx.ctx().declCppFacts().setCppName(syntheticDecl, std::string(utils::shortNameOf(key.name)));
            for (const TypeId sig : effectiveMethodSignatures(types, instance, *ref)) {
                if (sig == INVALID_TYPE_ID) {
                    continue;
                }
                if (!methodsZone.hasOwnMethodSignature(targetId, key, sig)) {
                    m_actx.registry().methods().addBuiltinMethod(targetId, key, sig, {}, syntheticDecl);
                }
            }
            m_actx.ctx().target().methodDelegates().set(store.desugaredTypeId(targetId), key.name, key.name);
        }
        // C++-проекция target = C++-факты аргумента-носителя.
        if (!args.empty()) {
            const TypeId argKey = store.cppFactsKeyOf(store.desugaredTypeId(args.front()));
            const TypeId targetKey = store.cppFactsKeyOf(store.desugaredTypeId(targetId));
            if (const CppTypeFacts* af = m_actx.ctx().target().typeCppFacts().factsOf(argKey); af != nullptr) {
                m_actx.ctx().target().typeCppFacts().set(targetKey, *af);
            }
        }
        m_actx.types().recordTypeName(*left, targetId);
        return;
    }

    // Импорт нативного класса через алиас (`Name ::- %std::name { ... };`): регистрируется как
    // нативный класс (C++ ABI сохраняется), форма узла та же, что у `::=`. В отличие от `::=`
    // (создаёт НОВЫЙ номинальный класс) это ЯВНЫЙ импорт существующего C++-класса.
    if (binary_node.isTypeAlias() && right->kind() == ParserToken::Kind::ClassDecl) {
        // Импорт нативного класса — C++-декларация существует → носитель атрибутов `Type`
        // (та же единая матрица, что у `::=`): `@[export@]`/`@[thread@]` и т.п. отвергаются.
        semantic::checkAttrApplicability(m_actx.ctx(), {&binary_node, left, right}, semantic::AttrCarrier::Type);
        analyzeNativeClassDecl(binary_node, static_cast<ClassDecl&>(*right), type_name, /*importAlias=*/true);
        return;
    }
    // `::-` — только второе имя: C++-сущности не появляется, новые C++-атрибуты невыразимы.
    if (binary_node.isTypeAlias()) {
        semantic::checkAttrApplicability(m_actx.ctx(), {&binary_node, left, right}, semantic::AttrCarrier::TypeSynonym);
    } else {
        // `=`-определение: record/класс/enum/variant порождают C++-декларацию, вторая форма
        // `Name = T;` — второе имя без неё. Атрибуты проверяются той же единой матрицей.
        semantic::AttrCarrier def_carrier = semantic::AttrCarrier::TypeSynonym;
        switch (right->kind()) {
        case ParserToken::Kind::ClassDecl:
        case ParserToken::Kind::StructDecl:
        case ParserToken::Kind::DictLiteral:
            def_carrier = semantic::AttrCarrier::Type;
            break;
        default:
            break;
        }
        semantic::checkAttrApplicability(m_actx.ctx(), {&binary_node, left, right}, def_carrier);
    }

    // `:A ::- T;` / `:A ::- :T;` - ВТОРОЕ ИМЯ существующего типа (семантический алиас): новый TypeId
    // НЕ создаётся, `A` вводится как имя цели. Признак формы - RHS-имя типа; `::=` создаёт
    // создаёт НОВЫЙ номинальный тип. Поэтому LHS здесь обязан быть СВОБОДЕН (в отличие от
    // реализации/доопределения ниже, где LHS уже объявлен).
    if (right->kind() == ParserToken::Kind::TypeName || right->kind() == ParserToken::Kind::Ident) {
        // Второе имя существующего типа: протокол объявляется на нативном типе, не на алиасе
        // (канонический носитель метки — имя после ':': `: @[awaitable@] Alias ::- T;`).
        semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&binary_node, left, right}, "the type alias '" + type_name + "'");
        const TypeId target = resolveAliasTargetType(*right, binary_node.isTypeAlias() ? "::-" : "=");
        if (target == INVALID_TYPE_ID) {
            return;
        }
        // Trust-условия - свойство РЕАЛИЗАЦИИ типа; у второго имени своей реализации нет.
        if (!binary_node.m_trust.empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTrustConditions, left->range(), type_name);
            return;
        }
        const auto alias_keys = m_actx.types().typeStorageKeys(binary_node, type_name);
        if (m_actx.registry().names().aliasTypeName(target, alias_keys.front(), type_name, left->range()) == INVALID_TYPE_ID) {
            return; // имя занято - диагностику сформировал reserveTypeName
        }
        semantic::checkDeclarationExportVisibility(m_actx, target, right->range(), "type alias '" + type_name + "'");
        m_actx.types().aliasTypeKeys(target, alias_keys, left->range());
        m_actx.types().recordTypeName(*left, target);
        if (right->kind() == ParserToken::Kind::Ident) {
            m_actx.types().recordTypeName(*right, target); // база алиаса обозначает тип
        }

        if (!semantic::bindTypeName(m_actx, m_core, type_name, target, &binary_node, left->range())) {
            return;
        }
        return;
    }

    // Иначе `=` - реализация/доопределение УЖЕ объявленного типа.
    const auto type_id = m_actx.types().lookupTypeName(type_name);
    if (!type_id.has_value()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeIsNotDeclared, left->range(), type_name);
        return;
    }
    // Имя в `Name = ...` обозначает уже объявленный тип (материализация для кодогена).
    m_actx.types().recordTypeName(*left, *type_id);

    // Пользовательский forward-record: `:Name ::= :Base ...;` ... `Name = :Base { ... };`.
    if (right->kind() == ParserToken::Kind::StructDecl) {
        if (m_actx.ctx().readTypes().store().isBuiltinType(*type_id)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBuilt, right->range(), type_name);
            return;
        }
        analyzeRecordDecl(binary_node);
        return;
    }

    if (right->kind() != ParserToken::Kind::ClassDecl) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnsupported, right->range(), type_name);
        return;
    }

    auto& ncd = static_cast<ClassDecl&>(*right);
    if (!m_actx.ctx().readTypes().store().isBuiltinType(*type_id)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefines, left->range(), type_name);
        return;
    }
    // ОДНА реализация на builtin-TypeId: повторное `=`-определение (напр. GMP + OpenSSL одного
    // типа) — переопределение встроенного ТИПА (не модуля). Настраивается `-Wbuiltin-override`
    // (дефолт warning): первая реализация сохраняется, повторная игнорируется.
    if (m_actx.ctx().target().typeCppFacts().hasUser(
            m_actx.ctx().readTypes().store().cppFactsKeyOf(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id)))) {
        if (const Severity sever = m_actx.ctx().opts().get(semantic::DiagId::BuiltinOverride); sever != Severity::Ignore) {
            m_actx.ctx().diag().report(sever, left->range(), semantic::DiagId::BuiltinOverride,
                                       "built-in type '{}' already has an implementation; redefinition is ignored (silence with -Wbuiltin-override=ignore)",
                                       type_name);
        }
        return;
    }
    std::vector<BaseClass> declaredBases = validateClassBases(ncd, type_name);
    if (!declaredBases.empty()) {
        m_actx.registry().registrar().setBaseClasses(*type_id, std::move(declaredBases));
    }

    // `=`-реализация builtin-ШАБЛОНА (`<Elem> basic_string = ...`): типовые параметры объявляются в
    // class-скоупе ровно теми же TypeId, что у абстрактного builtin-типа. Это делает сигнатуры
    // членов совместимыми с контрактом и позволяет подстановку `Elem→Char*`.
    const bool implementationTemplate = ncd.m_templateParams.has_value();
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Container)) {
        if (implementationTemplate) {
            m_actx.registry().annotations().markContainerType(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id));
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, ncd.range(), type_name);
        }
    }
    // `@[dependent@]` на `=`-реализации builtin-view (`std::span`): тот же контракт, что у
    // `::-`-класса — markDependentType (наследуется инстансами через абстрактный маркер).
    if (ncd.has_attr(m_actx.ctx().attrs(), attr::Dependent)) {
        m_actx.registry().annotations().markDependentType(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id));
    }
    if (implementationTemplate) {
        m_core.enterScope(ncd);
        std::size_t paramIndex = 0;
        std::vector<TypeId> declaredParams;
        std::vector<TypeId> declaredDefaults;
        declaredParams.reserve(ncd.m_templateParams->size());
        declaredDefaults.reserve(ncd.m_templateParams->size());
        for (const auto& p : *ncd.m_templateParams) {
            const std::size_t index = paramIndex++;
            if (!p) {
                continue;
            }
            if (p->is<TemplateParam>()) {
                const auto& binder = *p->as<TemplateParam>();
                // ДЕФОЛТ (`<Elem, Alloc = allocator<Elem>>`): `m_type` несёт тип-паттерн дефолта
                // (не границу) — резолвим его в типе владельца (объявленные выше параметры уже
                // в скоупе) и регистрируем как дефолт; параметр интернируется БЕЗ границы.
                if (binder.isTemplateDefault) {
                    const TypeId def =
                        binder.m_type ? getUnqualifiedType(m_actx.types().resolveTypeRef(*binder.m_type).value_or(INVALID_TYPE_ID)) : INVALID_TYPE_ID;
                    const TypeId pt = m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(binder), *type_id, /*depth=*/0, index);
                    declaredParams.push_back(pt);
                    declaredDefaults.push_back(def);
                    Symbol ps;
                    ps.name = stableSymbolName(std::string(requiredText(*p)));
                    ps.type = QualType::fromTypeId(pt);
                    ps.decl = p.get();
                    ps.storage = Storage::Local;
                    m_actx.symbols().declare(ps);
                    continue;
                }
                if (binder.m_type && semantic::valueTemplateParamType(m_actx.types(), binder).has_value()) {
                    // VALUE-параметр (NTTP) на native-шаблоне не поддержан.
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticValueTemplateParamOn, p->range());
                    continue;
                }
                // ЕДИНЫЙ путь типового параметра объявления: имя + владелец/позиция + ГРАНИЦА (`T:Bound`,
                // напр. `<Elem:Arithmetics>`) — `templateParamTypeId` (то же, что у generic-функций).
                const TypeId pt = semantic::templateParamTypeId(m_actx.types(), m_actx.registry(), binder, *type_id, /*depth=*/0, index);
                declaredParams.push_back(pt);
                declaredDefaults.push_back(INVALID_TYPE_ID);
                Symbol ps;
                ps.name = stableSymbolName(std::string(requiredText(*p)));
                ps.type = QualType::fromTypeId(pt);
                ps.decl = p.get();
                ps.storage = Storage::Local;
                m_actx.symbols().declare(ps);
                continue;
            }
            const TypeId pt = m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(*p), *type_id, /*depth=*/0, /*index=*/index);
            declaredParams.push_back(pt);
            declaredDefaults.push_back(INVALID_TYPE_ID);
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            ps.type = QualType::fromTypeId(pt);
            ps.decl = p.get();
            ps.storage = Storage::Local;
            m_actx.symbols().declare(ps);
        }
        // Арность/дефолты native-шаблона — факт из `.src`-декларации (единый источник, [fact.owner]): общий путь
        // резолвера валидирует аргументы по нему и заполняет хвостовые дефолты, без хардкода в компиляторе.
        m_actx.registry().registrar().setNativeTemplateParams(*type_id, std::move(declaredParams), std::move(declaredDefaults));
    }

    // Тело `=`-реализации builtin объявляет API встроенного типа: нативная привязка `%x` или
    // делегирование. Минимальный ядровый контракт (только члены, невыразимые в `.src`) проверяется
    // ниже; buildFuncType материализует return-тип (нужно для HIR-verify).
    const auto* ifaceMethods = m_actx.ctx().readTypes().store().methodsOf(*type_id);
    // Ключ покрытия — ФОРМА метода (bare-имя + константность): контракт может объявлять
    // `name()` и `name() const` как разные формы. std::map — детерминированный порядок ([determinism.reproducibility]).
    using InterfaceSignature = std::pair<std::string, bool>;
    std::map<InterfaceSignature, MethodKey> ifaceBySignature;
    if (ifaceMethods != nullptr) {
        for (const auto& [ifaceKey, ifaceInfo] : *ifaceMethods) {
            // Программный core-метод с зависимой сигнатурой (`signatureDependent`: shape-зависимые
            // tensor-методы) реализуется семантическим вычислителем сигнатуры и целевым C++-именем
            // (`DeclCppFacts`), а не телом `.src` — строгое покрытие `=`-тела к нему не применяется.
            bool programmatic = false;
            for (const CallableId id : ifaceInfo.overloads) {
                const CallableOverload* record = m_actx.ctx().readTypes().callables().find(id);
                if (record != nullptr && record->signatureDependent) {
                    programmatic = true;
                    break;
                }
            }
            if (programmatic) {
                continue;
            }
            const auto insertion = ifaceBySignature.emplace(InterfaceSignature{ifaceKey.name, ifaceKey.isConst}, ifaceKey);
            INVARIANT("semantic.builtin.interface_signature_unique", insertion.second);
        }
    }
    std::set<InterfaceSignature> seenSignatures;
    for (auto& member : ncd.m_body) {
        if (!member) {
            continue;
        }
        // Член-ТИП `=`-реализации builtin (`:value_type ::- …;`) — объявленный интерфейсный член-тип
        // (единый механизм, зеркало C++-интерфейса класса). Цель резолвится НАПРЯМУЮ (без рекурсии в
        // `analyzeTypeDecl`); регистрация — ЕДИНЫЙ вход `MethodTable::addMemberType` (builtin → overlay).
        if (member->kind() == ParserToken::Kind::TypeDecl) {
            auto* def = member->as<Binary>();
            AstNodeBase* lhs = (def != nullptr) ? def->m_left.get() : nullptr;
            const std::string shown = (lhs != nullptr) ? std::string(requiredText(*lhs)) : std::string("<type>");
            if (def == nullptr || !def->isTypeAlias() || lhs == nullptr || def->m_right == nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeMemberType, member->range(), shown);
                continue;
            }
            const TypeId target = resolveAliasTargetType(*def->m_right, "::-");
            if (target == INVALID_TYPE_ID) {
                continue; // диагностика уже выдана резолвом цели
            }
            const std::string memberName{utils::shortNameOf(utils::stripTypeSigil(requiredText(*lhs)))};
            m_actx.registry().methods().addMemberType(*type_id, memberName, target);
            continue;
        }
        if (member->kind() != ParserToken::Kind::FuncDecl) {
            // Статическая константа `@::npos: T := ...;` в `=`-реализации builtin — ИМПОРТ
            // статического члена C++-владельца (`std::basic_string::npos`): регистрируется в
            // builtin-overlay как static-член типа (`Type::npos`), C++-выражение строит кодоген
            // по типу-получателю (`std::string::npos` → `std::basic_string<char, std::char_traits<char>, std::allocator<char>>::npos`).
            if (member->kind() == ParserToken::Kind::VarDecl) {
                auto& vd = static_cast<VarDecl&>(*member);
                if (vd.has_attr(m_actx.ctx().attrs(), attr::Container)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, vd.range(), requiredText(*member));
                }
                if (vd.has_attr(m_actx.ctx().attrs(), attr::Releases)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReleasesNotMethod, vd.range(), requiredText(*member));
                }
                const std::string raw{requiredText(*member)};
                if (!utils::isStaticName(raw)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticImplementation, member->range(), type_name);
                    continue;
                }
                if (!vd.m_type) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeField, vd.range(), raw);
                    continue;
                }
                const TypeId ftype = m_actx.types().resolveTypeRef(*vd.m_type).value_or(INVALID_TYPE_ID);
                if (ftype == INVALID_TYPE_ID) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownField, vd.m_type->range(), requiredText(*vd.m_type));
                    continue;
                }
                QualType fieldState = QualType::fromTypeId(ftype);
                if (vd.m_type->kind() == ParserToken::Kind::TypeName) {
                    const auto& annotation = static_cast<const IdentType&>(*vd.m_type);
                    if (annotation.resolvedState.isValid()) {
                        fieldState = annotation.resolvedState;
                    }
                }
                fieldState = m_core.applyRefAttrs(fieldState, vd, vd.range(), &vd.m_deleterType);
                vd.inferredType = fieldState.withoutInferred();
                const std::string bare = std::string(utils::shortNameOf(utils::bareName(raw)));
                const std::string fullName = type_name + "::" + bare;
                const MethodKey staticKey = staticMethodKey(fullName);
                const TypeId memberFn = m_actx.registry().interner().getOrCreateFunctionType(fieldState.getTypeId(), {});
                m_actx.registry().methods().addBuiltinMethod(*type_id, staticKey, memberFn, {}, vd.declId());
                continue;
            }
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticImplementation, member->range(), type_name);
            continue;
        }
        auto& f = static_cast<FuncDecl&>(*member);
        f.m_nativeInterfaceMember = true;
        MethodKey methodKey = methodKeyFromSpelling(utils::stripMemberDotSigil(requiredText(*member)));
        methodKey.isConst = f.has_attr(m_actx.ctx().attrs(), attr::Const);
        const std::string bare = methodKey.name;
        // Конструктор типа (`Class(...)` — имя члена совпадает с именем класса): НЕ метод, в
        // MethodTable не регистрируется (построение `:T(args)` разрешается целевым C++). Если помечен
        // `@[deprecated@]`, фиксируем факт (TypeId + арность) — точка построения `:T(args)` предупредит.
        if (bare == utils::stripTypeSigil(type_name)) {
            if (f.has_attr(m_actx.ctx().attrs(), attr::Deprecated)) {
                const std::string* reason = firstAttrArg(m_actx.ctx().attrs(), f, attr::Deprecated);
                const std::size_t arity = f.m_params.has_value() ? f.m_params->size() : 0;
                m_actx.registry().annotations().markDeprecatedCtor(
                    *type_id, arity, (reason != nullptr && !reason->empty()) ? *reason : std::string("use of a deprecated feature"));
            }
            // Сигнатуру резолвим (материализуем аннотации) даже без регистрации метода: иначе
            // неразрешённый узел типа дойдёт до HIR-верификатора (ICE). Конструктор также
            // регистрируется в MethodTable под именем типа, чтобы единый bound-резолвер видел
            // его параметры/named/default.
            const TypeId ctorSig = m_actx.types().buildFuncType(f);
            if (ctorSig != INVALID_TYPE_ID) {
                m_actx.registry().methods().addBuiltinMethod(*type_id, methodKey, ctorSig, callableParamInfo(f), f.declId());
                m_actx.registry().methods().addConstructor(*type_id, f.declId());
            }
            analyzeCallableDefaults(f);
            continue;
        }
        const InterfaceSignature signature{bare, methodKey.isConst};
        const auto ifaceIt = ifaceBySignature.find(signature);
        if (ifaceIt == ifaceBySignature.end()) {
            // Метод есть в контракте, но с другой константностью — это другая форма.
            if (ifaceBySignature.find(InterfaceSignature{bare, !methodKey.isConst}) != ifaceBySignature.end()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticImplementationOfMethodHas, member->range(), bare, type_name);
                continue;
            }
            // Метода нет в минимальном ядровом контракте: `.src` объявляет API, метод
            // регистрируется в per-instance overlay. `@[override@]` без цели — ошибка.
            if (auto oid = m_actx.ctx().attrs().lookup(attr::Override); oid.has_value() && f.has_attr(*oid)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodDoes, member->range(), bare, type_name);
                continue;
            }
            // Метод `.src`-реализации может быть ИМПОРТОМ интерфейса (forward `:= ...;` без
            // реализации): C++-реализация — в классе-владельце (как у члена `::-`-импорта).
            // Оператор без привязки также корректен (C++-символ выводится из символа оператора).
            const TypeId methodFt = m_actx.types().buildFuncType(f);
            if (methodFt == INVALID_TYPE_ID) {
                continue;
            }
            if (m_actx.ctx().readTypes().methods().hasOwnMethodSignature(*type_id, methodKey, methodFt)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateImplementationOf, member->range(), bare, type_name);
                continue;
            }
            m_actx.registry().methods().addBuiltinMethod(*type_id, methodKey, methodFt, callableParamInfo(f), f.declId(),
                                                         f.has_attr(m_actx.ctx().attrs(), attr::Virtual));
            bindBuiltinMemberDelegate(m_actx, *type_id, bare, f);
            semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
            analyzeCallableDefaults(f);
            continue;
        }
        // Дубль ФОРМЫ в одном `=`-теле: одна форма контрактного метода реализуется ровно один раз
        // (const- и non-const-версии одного имени — разные формы и допустимы вместе).
        if (!seenSignatures.insert(signature).second) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateImplementation, member->range(), bare, type_name);
            continue;
        }
        // Резолвим сигнатуру (в т.ч. return-тип, напр. ptr<const Char>) и сверяем с сигнатурой контракта.
        const TypeId ft = m_actx.types().buildFuncType(f);
        if (ft != INVALID_TYPE_ID && !m_actx.ctx().readTypes().methods().hasOwnMethodSignature(*type_id, methodKey, ft)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticImplementationOfMethod, member->range(), bare, type_name);
        }
        // Делегат C++-имени члена (`%x ...` или `:= y ...`) — общая точка (обе ветки `=`-цикла).
        bindBuiltinMemberDelegate(m_actx, *type_id, bare, f);
        semantic::applyMethodAnalyticAttrs(m_actx, f, bare);
        analyzeCallableDefaults(f);
    }
    // Строгое покрытие: каждая ФОРМА ядрового контракта (имя + константность) обязана быть
    // реализована (`%name`/`name`). Порядок — по ключу std::map (детерминированные диагностики).
    for (const auto& [signature, ifaceKey] : ifaceBySignature) {
        (void)ifaceKey;
        if (seenSignatures.find(signature) == seenSignatures.end()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticInterface, left->range(), signature.first, type_name);
        }
    }
    const std::string_view ncdCppName = m_actx.ctx().declCppFacts().cppNameOf(ncd.declId());
    if (ncdCppName.empty()) {
        if (implementationTemplate) {
            m_core.exitScope();
        }
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticImplementationOfBuilt, ncd.range(), type_name);
        return;
    }

    std::vector<std::string> includes;
    std::vector<std::string> libs;
    {
        // Тип, чей C++-класс ГЕНЕРИРУЕТСЯ (реализация описывает собственный класс), публикуется
        // ПАКЕТНЫМ заголовком модуля-владельца. Тип чужого ПАКЕТА (stdlib) нужен через заголовок
        // пакета `stdlib.hppt`; тип СВОЕГО пакета (программы) — в том же агрегированном заголовке
        // (include не нужен). Модуль-владелец берётся с узла TypeDecl: RHS ClassDecl модулем не штампуется.
        if (analysis::builtinImplGeneratesCppClass(ncd, m_actx.ctx().attrs())) {
            if (ModuleResolver* resolver = m_actx.ctx().moduleResolver(); resolver != nullptr && binary_node.module.isValid()) {
                if (resolver->isStdlibModule(binary_node.module)) {
                    includes.push_back("#include \"" + moduleHeaderFileName(kStdlibPackageName) + "\"");
                }
            }
        }
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const auto includeId = attrs.lookup(attr::Include); includeId.has_value() && ncd.has_attr(*includeId)) {
            if (const std::vector<std::string>* args = ncd.attr_args(*includeId)) {
                const std::optional<CppStandard> target = m_actx.ctx().target().cppStandardLevel();
                for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
                    if (cppIncludeActiveAt(entry, target)) {
                        includes.push_back(includeDirective(entry.header));
                    }
                }
            }
        }
        if (const std::string* lib = firstAttrArg(attrs, ncd, attr::Link)) {
            libs.push_back(*lib);
        }
        // C++-зависимости объемлющих namespace-областей наследуются как единый факт области
        // (`NamespaceScope` — единственный аксессор, [fact.owner]/[fact.single-derivation]); тип лишь материализует его on-use.
        for (std::string include : m_actx.namespaces().scopeIncludeDirectives()) {
            includes.push_back(std::move(include));
        }
        for (std::string lib : m_actx.namespaces().scopeLinkLibs()) {
            libs.push_back(std::move(lib));
        }
    }

    if (!ncdCppName.empty()) {
        // Целевые C++-факты реализации builtin (C++-имя/include/libs) — в контракт цели (`target`),
        // НЕ в языковую модель ([fact.owner]/[target.facts-owner]); хранится на КАНОНИЧЕСКОМ типе (алиас `String` и цель `std::string`
        // — одна реализация). Инварианты «builtin» и «одна реализация» уже проверены выше.
        CppTypeFacts implFacts;
        if (implementationTemplate) {
            implFacts.cppTemplate = std::string(ncdCppName);
        } else {
            implFacts.cppName = std::string(ncdCppName);
        }
        implFacts.preprocIncludes = std::move(includes);
        implFacts.libs = std::move(libs);
        const TypeId implKey = m_actx.ctx().readTypes().store().cppFactsKeyOf(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id));
        m_actx.ctx().target().typeCppFacts().set(implKey, std::move(implFacts));
        // Требование стандарта `@[cpp_std@]` объявления — в целевые факты типа ON-USE. Тип (напр.
        // `Float16` под c++23) регистрируется ВСЕГДА; сообщение — лишь при использовании типа.
        materializeDeclaredTypeCppStd(m_actx.ctx(), *type_id, {binary_node.m_left.get(), &binary_node});
    }
    if (implementationTemplate) {
        const semantic::StaticViewShape shape = semantic::checkStaticViewShape(m_actx, *type_id, ncd, /*nativeDeclaration=*/true);
        if (shape.ok) {
            m_actx.registry().markStaticViewType(*type_id);
        } else if (ncd.has_attr(m_actx.ctx().attrs(), attr::StaticView)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticViewRequires, ncd.range(), type_name, shape.reason);
        }
    }
    if (implementationTemplate) {
        m_core.exitScope();
    }
}

} // namespace trust
