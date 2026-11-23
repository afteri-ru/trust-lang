#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/type_attr_check.hpp"
#include "analysis/builtin_class.hpp"
#include "location/module_name.hpp"
#include "module_api/module_resolver.hpp"
#include "types/type_data.hpp"
#include "types/types.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/type_set.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/call_binding.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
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
                ctx.diag().report(Severity::Error, node->range(),
                                  "@[{}] declares a native async protocol (promise_type / operator co_await): {} has no C++ implementation to provide it", mark,
                                  what);
            } else {
                ctx.diag().report(Severity::Error, node->range(),
                                  "@[{}] cannot be applied to {}; it is only valid on a function declaration or a native type/template declaration", mark,
                                  what);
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

} // namespace

// TypeName резолвится через resolveTypeRef (материализует факт в узле, включая шаблонные
// инстанциации); Ident - имя типа из таблицы символов (ссылка на переменную справа - ошибка).
TypeId DeclAnalyzer::resolveAliasTargetType(const AstNodeBase& right, std::string_view opSpelling) {
    if (right.kind() == ParserToken::Kind::TypeName) {
        const TypeId id = m_actx.types().resolveTypeRef(right).value_or(INVALID_TYPE_ID);
        if (id == INVALID_TYPE_ID) {
            m_actx.ctx().diag().report(Severity::Error, right.range(), "type '{}' not found", requiredText(right));
        }
        return id;
    }
    if (right.kind() == ParserToken::Kind::Ident) {
        // Модульно-квалифицированная ссылка (`\lib::T`) - единый путь резолва типа
        // (resolveTypeRef ограничивает поиск экспорт-набором указанного модуля).
        if (const auto* ident = right.as<IdentName>(); ident != nullptr && ident->moduleRef.has_value()) {
            const TypeId id = m_actx.types().resolveTypeRef(right).value_or(INVALID_TYPE_ID);
            if (id == INVALID_TYPE_ID) {
                m_actx.ctx().diag().report(Severity::Error, right.range(), "type '{}' not found", requiredText(right));
            }
            return id;
        }
        // Голое имя типа без сигила (`:B ::- Int32;`): реестр типов + видимость объявления.
        if (const auto named = m_actx.types().lookupTypeName(requiredText(right)); named.has_value()) {
            return *named;
        }
        const Symbol* vs = m_actx.symbols().resolve(requiredText(right));
        if (!vs) {
            m_actx.ctx().diag().report(Severity::Error, right.range(), "undefined name '{}'", requiredText(right));
            return INVALID_TYPE_ID;
        }
        if (vs->decl->kind() != ParserToken::Kind::TypeDecl) {
            m_actx.ctx().diag().report(Severity::Error, right.range(), "'{}' right side must be a type, '{}' is not a type", opSpelling, requiredText(right));
            return INVALID_TYPE_ID;
        }
        const TypeId id = vs->type.getTypeId();
        if (id == INVALID_TYPE_ID) {
            m_actx.ctx().diag().report(Severity::Error, right.range(), "type of '{}' is not resolved", requiredText(right));
        }
        return id;
    }
    return INVALID_TYPE_ID;
}

void DeclAnalyzer::analyzeTypeDecl(Binary& binary_node) {
    // Атрибуты, не применимые к объявлению ТИПА: `@[thread]`/`@[thread_safe]` относятся к типу
    // как annotation-носителю (переменная/поле/параметр). Остальные (thread_local/virtual/override/
    // readonly/constexpr) отвергает единая матрица применимости.
    {
        for (std::string_view name : {std::string_view(attr::Thread)}) {
            const auto id = m_actx.ctx().attrs().lookup(name);
            if (!id.has_value()) {
                continue;
            }
            if (carriesAttr(&binary_node, *id) || carriesAttr(binary_node.m_left.get(), *id) || carriesAttr(binary_node.m_right.get(), *id)) {
                m_actx.ctx().diag().report(Severity::Error, binary_node.range(), "attribute '@[{}]' does not apply to a type declaration", name);
            }
        }
    }
    // Экспорт публикует C/C++-символ свободной функции/переменной; у типа такого символа нет.
    // Атрибут может быть привязан к Binary/имени слева/RHS — проверяются все носители.
    if (const auto exportId = m_actx.ctx().attrs().lookup(attr::Export); exportId.has_value()) {
        if (carriesAttr(&binary_node, *exportId) || carriesAttr(binary_node.m_left.get(), *exportId) || carriesAttr(binary_node.m_right.get(), *exportId)) {
            m_actx.ctx().diag().report(Severity::Error, binary_node.range(),
                                       "native export is applicable only to a free function or variable; a type declaration does not publish a C/C++ symbol");
            return;
        }
    }
    // `=` (TYPE_DEFINE) - две формы: реализация/доопределение УЖЕ объявленного типа и ВТОРОЕ имя
    // существующего типа. `::-` (ALIAS_TYPE) - только второе имя. `::=` создаёт новый тип.
    if (binary_node.isTypeDefine() || binary_node.isTypeAlias()) {
        analyzeTypeDefine(binary_node);
        return;
    }

    auto* left = binary_node.m_left.get();
    // Имя типа слева от `::=`: `Name` (Ident) или `:Name` (TypeName, напр. в `:Point ::= :Struct{...}`).
    if (!left || (left->kind() != ParserToken::Kind::Ident && left->kind() != ParserToken::Kind::TypeName)) {
        m_actx.ctx().diag().report(Severity::Error, binary_node.range(), "type declaration must have a name on the left");
        return;
    }

    std::string type_name = std::string(requiredText(*left));
    // `@[thread_safe]` — маркер ТИПА при его объявлении/определении: им помечается сам тип,
    // а использования этого типа (переменная/поле/параметр) обязаны иметь тот же маркер.
    if (const auto safeId = m_actx.ctx().attrs().lookup(attr::ThreadSafe); safeId.has_value()) {
        if (carriesAttr(&binary_node, *safeId) || carriesAttr(binary_node.m_left.get(), *safeId) || carriesAttr(binary_node.m_right.get(), *safeId)) {
            m_actx.registry().annotations().markThreadSafeType(std::string(utils::stripTypeSigil(type_name)));
        }
    }
    // Материализация «имя объявления обозначает тип»: кодоген читает `resolvedTypeId`, не резолвит
    // имя в реестре. Регистрация могла не состояться (диагностика уже выдана) - тогда no-op.
    const auto recordDeclaredName = [&](TypeId id) {
        if (id != INVALID_TYPE_ID) {
            m_actx.types().recordTypeName(*left, id);
        }
    };
    const auto recordRegisteredName = [&]() {
        if (auto id = m_actx.types().lookupTypeName(type_name)) {
            recordDeclaredName(*id);
        }
    };
    if (utils::isCppReservedIdent(utils::encodeIdent(utils::stripTypeSigil(type_name)))) {
        m_actx.ctx().report(left->range(), semantic::DiagId::ReservedIdentifier,
                            "type identifier '{}' is reserved in C++ ('__' or '_' followed by an uppercase letter); rename it", type_name);
    }
    if (op::isSystemName(utils::stripTypeSigil(type_name))) {
        m_actx.ctx().diag().report(Severity::Error, left->range(), "system name '{}' is reserved for compiler-generated entities", type_name);
        return;
    }
    // `Function` — зарезервированное имя встроенного конструктора функционального типа.
    if (utils::stripTypeSigil(type_name) == type_category::Function) {
        m_actx.ctx().diag().report(Severity::Error, left->range(),
                                   "type name 'Function' is reserved for the builtin functional type constructor ':Function<...>'");
        return;
    }

    // Встроенное имя предобъявлено: `::=` создаёт НОВЫЙ тип и потому запрещён.
    // Реализация определяется оператором `=` (analyzeTypeDefine).
    if (m_actx.ctx().readTypes().names().isBuiltinTypeName(type_name)) {
        m_actx.ctx().diag().report(Severity::Error, left->range(), "built-in type '{}' is pre-declared; use '=' to define its implementation", type_name);
        return;
    }

    auto* right = binary_node.m_right.get();
    if (!right) {
        m_actx.ctx().diag().report(Severity::Error, binary_node.range(), "type '{}' must have a definition", type_name);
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
        analyzeClassDecl(static_cast<ClassDecl&>(*right), binary_node.module);
        recordRegisteredName();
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
    // на нативном типе (канонический носитель метки — имя после ':': `: @[coroutine] Name ...`).
    semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&binary_node, left, right}, "the type declaration '" + type_name + "'");

    // Enum/Variant-объявление (ПОСТФИКС `(...):Enum`/`(...):Variant`, НЕ префикс `:Enum(...)`):
    // правая часть - DictLiteral с аннотацией «Enum»/«Variant». Голые члены = безнарные (валидны).
    // Классификация формы — единый предикат `enumVariantDeclKindOf` (R2): постфикс vs type-call.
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
        // Набор допустимых типов `Name ::= :A + :B;` / `Name ::= ~~(:View);`: ЕДИНЫЙ вход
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
        m_actx.ctx().diag().report(Severity::Error, right->range(), "unsupported type alias definition");
        return;
    }

    // Регистрация алиаса в реестре типов (метаданные TypeId). Тип-алиас с trust-условиями
    // (непустой m_trust после имени) помечается битом trust в TypeKind - семантический
    // дифференциатор идентичности (и защита от авто-вывода типа, см. typeExpr).
    const auto alias_keys = m_actx.types().typeStorageKeys(binary_node, type_name);
    TypeId alias_id = m_actx.registry().registrar().registerType(type_name, base_id, {}, right->range(), !binary_node.m_trust.empty(), alias_keys.front());
    if (alias_id == INVALID_TYPE_ID) {
        return; // дубликат - диагностику сформировал реестр
    }
    semantic::checkDeclarationExportVisibility(m_actx, base_id, right->range(), "type alias '" + type_name + "'");
    m_actx.types().aliasTypeKeys(alias_id, alias_keys);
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
        m_actx.ctx().diag().report(Severity::Error, binary_node.range(), "type definition must have a name on the left");
        return;
    }
    const std::string type_name{requiredText(*left)};

    auto* right = binary_node.m_right.get();
    if (!right) {
        m_actx.ctx().diag().report(Severity::Error, binary_node.range(), "type '{}' must have a definition", type_name);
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
        // (канонический носитель метки — имя после ':': `: @[awaitable] Alias ::- T;`).
        semantic::reportAsyncMarksOnNonNativeType(m_actx.ctx(), {&binary_node, left, right}, "the type alias '" + type_name + "'");
        const TypeId target = resolveAliasTargetType(*right, binary_node.isTypeAlias() ? "::-" : "=");
        if (target == INVALID_TYPE_ID) {
            return;
        }
        // Trust-условия - свойство РЕАЛИЗАЦИИ типа; у второго имени своей реализации нет.
        if (!binary_node.m_trust.empty()) {
            m_actx.ctx().diag().report(Severity::Error, left->range(),
                                       "trust conditions cannot be attached to a type alias '{}'; declare a new type with '::='", type_name);
            return;
        }
        const auto alias_keys = m_actx.types().typeStorageKeys(binary_node, type_name);
        if (m_actx.registry().names().aliasTypeName(target, alias_keys.front(), type_name, left->range()) == INVALID_TYPE_ID) {
            return; // имя занято - диагностику сформировал reserveTypeName
        }
        semantic::checkDeclarationExportVisibility(m_actx, target, right->range(), "type alias '" + type_name + "'");
        m_actx.types().aliasTypeKeys(target, alias_keys);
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
        m_actx.ctx().diag().report(Severity::Error, left->range(), "type '{}' is not declared; use '::=' to create a new type", type_name);
        return;
    }
    // Имя в `Name = ...` обозначает уже объявленный тип (материализация для кодогена).
    m_actx.types().recordTypeName(*left, *type_id);

    // Пользовательский forward-record: `:Name ::= :Base ...;` ... `Name = :Base { ... };`.
    if (right->kind() == ParserToken::Kind::StructDecl) {
        if (m_actx.ctx().readTypes().store().isBuiltinType(*type_id)) {
            m_actx.ctx().diag().report(Severity::Error, right->range(), "built-in type '{}' cannot be defined as a user record", type_name);
            return;
        }
        analyzeRecordDecl(binary_node);
        return;
    }

    if (right->kind() != ParserToken::Kind::ClassDecl) {
        m_actx.ctx().diag().report(Severity::Error, right->range(), "unsupported definition of type '{}': expected native class/template or record", type_name);
        return;
    }

    auto& ncd = static_cast<ClassDecl&>(*right);
    if (!m_actx.ctx().readTypes().store().isBuiltinType(*type_id)) {
        m_actx.ctx().diag().report(Severity::Error, left->range(), "'=' defines implementations of pre-declared built-in types; '{}' is not built-in",
                                   type_name);
        return;
    }
    // ОДНА реализация на builtin-TypeId: повторное `=`-определение (напр. GMP + OpenSSL одного
    // типа) — переопределение встроенного ТИПА (не модуля). Настраивается `-Wbuiltin-override`
    // (дефолт warning): первая реализация сохраняется, повторная игнорируется.
    if (m_actx.ctx().target().typeCppFacts().hasUser(
            m_actx.ctx().readTypes().store().cppFactsKeyOf(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id)))) {
        if (const Severity sever = m_actx.ctx().opts().get(semantic::DiagId::BuiltinOverride); sever != Severity::Ignore) {
            m_actx.ctx().diag().report(sever, left->range(),
                                       "built-in type '{}' already has an implementation; redefinition is ignored (silence with -Wbuiltin-override=ignore)",
                                       type_name);
        }
        return;
    }
    validateClassBases(ncd, type_name);

    // `=`-реализация builtin-ШАБЛОНА (`<Elem> Str = ...`): типовые параметры объявляются в
    // class-скоупе ровно теми же TypeId, что и интерфейс абстрактного builtin-типа. Это делает
    // сигнатуры членов совместимыми с seed-интерфейсом и позволяет подстановку `Elem→Char*`.
    const bool implementationTemplate = ncd.m_templateParams.has_value();
    if (implementationTemplate) {
        m_core.enterScope(ncd);
        std::size_t paramIndex = 0;
        for (const auto& p : *ncd.m_templateParams) {
            const std::size_t index = paramIndex++;
            if (!p) {
                continue;
            }
            if (p->is<ArgNode>() && p->as<ArgNode>()->m_type) {
                m_actx.ctx().diag().report(Severity::Error, p->range(), "bounds on template parameters of a type declaration are not implemented yet");
                continue;
            }
            const TypeId pt = m_actx.registry().interner().getOrCreateTemplateParamType(requiredText(*p), *type_id, /*depth=*/0, /*index=*/index);
            Symbol ps;
            ps.name = stableSymbolName(std::string(requiredText(*p)));
            ps.type = QualType::fromTypeId(pt);
            ps.decl = p.get();
            ps.storage = Storage::Local;
            m_actx.symbols().declare(ps);
        }
    }

    // Тело `=`-реализации builtin — РЕАЛИЗАЦИИ интерфейсных методов (нативная довязка `%x` или
    // делегирование). Интерфейс — методы на дескрипторе предобъявленного типа. buildFuncType
    // материализует return-тип (нужно для HIR-verify).
    const auto* ifaceMethods = m_actx.ctx().readTypes().store().methodsOf(*type_id);
    // Ключ покрытия — ФОРМА метода (bare-имя + константность), а не только имя: интерфейс может
    // объявлять `name()` и `name() const` как разные методы. std::map — детерминированный порядок
    // диагностик покрытия (R42).
    using InterfaceSignature = std::pair<std::string, bool>;
    std::map<InterfaceSignature, MethodKey> ifaceBySignature;
    if (ifaceMethods != nullptr) {
        for (const auto& [ifaceKey, ifaceInfo] : *ifaceMethods) {
            (void)ifaceInfo;
            const auto insertion = ifaceBySignature.emplace(InterfaceSignature{ifaceKey.name, ifaceKey.isConst}, ifaceKey);
            INVARIANT("semantic.builtin.interface_signature_unique", insertion.second);
        }
    }
    std::set<InterfaceSignature> seenSignatures;
    for (auto& member : ncd.m_body) {
        if (!member) {
            continue;
        }
        if (member->kind() != ParserToken::Kind::FuncDecl) {
            m_actx.ctx().diag().report(Severity::Error, member->range(), "implementation member of built-in type '{}' must be a method", type_name);
            continue;
        }
        auto& f = static_cast<FuncDecl&>(*member);
        MethodKey methodKey = methodKeyFromSpelling(requiredText(*member));
        methodKey.isConst = f.has_attr(m_actx.ctx().attrs(), attr::ReadOnly);
        const std::string bare = methodKey.name;
        // Аналитическая метка `@[dependent]` на методе `=`-реализации builtin обязана попадать в зону
        // аннотаций: иначе импортированный контракт (напр. c_str/data строки) не виден DependentFlowPass
        // (для обычных классов это делает FuncDeclAnalyzer).
        if (f.has_attr(m_actx.ctx().attrs(), attr::Dependent)) {
            m_actx.registry().annotations().markDependentMethod(bare);
        }
        const InterfaceSignature signature{bare, methodKey.isConst};
        const auto ifaceIt = ifaceBySignature.find(signature);
        if (ifaceIt == ifaceBySignature.end()) {
            // Имя есть в интерфейсе, но с другой константностью — это другой метод формы.
            if (ifaceBySignature.find(InterfaceSignature{bare, !methodKey.isConst}) != ifaceBySignature.end()) {
                m_actx.ctx().diag().report(Severity::Error, member->range(),
                                           "implementation of method '{}' has wrong constness vs the interface in built-in type '{}'", bare, type_name);
                continue;
            }
            // Имя не из интерфейса ЯДРА: реализация builtin вправе объявлять методы ШИРЕ — они
            // регистрируются на типе как обычные методы (интерфейс ядра остаётся минимальным).
            // `@[override]` без цели — ошибка.
            if (auto oid = m_actx.ctx().attrs().lookup(attr::Override); oid.has_value() && f.has_attr(*oid)) {
                m_actx.ctx().diag().report(
                    Severity::Error, member->range(),
                    "method '{}' does not exist in the base class / interface to be overridden by '@[override]' in '='-definition of built-in type '{}'", bare,
                    type_name);
                continue;
            }
            // Доп. метод обязан нести реализацию (тело, делегат `:= y ...` или нативную `%x ...`).
            // ИСКЛЮЧЕНИЕ — оператор: его C++-символ выводится из символа оператора
            // (`operator==`/`operator[]` по контракту бэкенда), поэтому у внешнего native-класса
            // объявление оператора без привязки корректно (напр. `:TypeInfo`).
            if (!f.hasImplementation() && !op::isOperatorFunctionName(bare)) {
                m_actx.ctx().diag().report(Severity::Error, member->range(),
                                           "member '{}' in '='-definition of built-in type '{}' is a forward declaration without implementation", bare,
                                           type_name);
                continue;
            }
            const TypeId extraFt = m_actx.types().buildFuncType(f);
            if (extraFt == INVALID_TYPE_ID) {
                continue;
            }
            if (m_actx.ctx().readTypes().methods().hasOwnMethodSignature(*type_id, methodKey, extraFt)) {
                m_actx.ctx().diag().report(Severity::Error, member->range(),
                                           "duplicate implementation of method '{}' with the same parameter types in '='-definition of built-in type '{}'",
                                           bare, type_name);
                continue;
            }
            m_actx.registry().methods().addBuiltinExtraMethod(*type_id, methodKey, extraFt, callableParamInfo(f));
            const std::string_view native = m_actx.ctx().declCppFacts().cppNameOf(f.declId());
            if (!native.empty()) {
                std::string delegate = utils::bareName(native);
                if (!delegate.empty()) {
                    m_actx.ctx().target().methodDelegates().set(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id), bare, std::move(delegate));
                }
            } else if (const std::string* d = f.forwardingTarget(); d != nullptr && semantic::validateDelegationTarget(m_actx.ctx(), f)) {
                std::string delegate = utils::bareName(*d);
                if (!delegate.empty()) {
                    m_actx.ctx().target().methodDelegates().set(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id), bare, std::move(delegate));
                }
            }
            continue;
        }
        // Дубль ФОРМЫ в одном `=`-теле: одна форма интерфейсного метода реализуется ровно один раз
        // (const- и non-const-версии одного имени — разные формы и допустимы вместе).
        if (!seenSignatures.insert(signature).second) {
            m_actx.ctx().diag().report(Severity::Error, member->range(), "duplicate implementation of method '{}' in '='-definition of built-in type '{}'",
                                       bare, type_name);
            continue;
        }
        // Резолвим сигнатуру (в т.ч. return-тип, напр. ptr<const Char>) и сверяем с сигнатурой интерфейсного метода.
        const TypeId ft = m_actx.types().buildFuncType(f);
        if (ft != INVALID_TYPE_ID && !m_actx.ctx().readTypes().methods().hasOwnMethodSignature(*type_id, methodKey, ft)) {
            m_actx.ctx().diag().report(Severity::Error, member->range(),
                                       "implementation of method '{}' does not match its interface signature in built-in type '{}'", bare, type_name);
        }
        // Член `=`-тела builtin обязан нести РЕАЛИЗАЦИЮ (тело, делегат `:= y ...` или нативную `%x ...`
        // привязку); голое предварительное объявление (forward) в реализации — ошибка. Структурный
        // признак — FuncDecl::hasImplementation() (вид: тело | делегат | native-import).
        if (!f.hasImplementation()) {
            m_actx.ctx().diag().report(Severity::Error, member->range(),
                                       "member '{}' in '='-definition of built-in type '{}' is a forward declaration without implementation; provide a "
                                       "delegate ':= %name ...;' or ':= name ...;'",
                                       bare, type_name);
            continue;
        }
        // Привязка реализации: нативный `%x ...` даёт C++-имя члена (`DeclCppFacts` хранилища, R1), а
        // делегирование к функции `:= y ...` — trust-цель (Definition::forwardedTo). Оба вида
        // записываются в таблицу делегатов: иначе C++-имя, отличное от trust-имени интерфейса,
        // было бы недоступно кодогену (предобъявление интерфейса его не несёт).
        // Самоделегирование (`:= x ...` для самого x) неотличимо от нативной привязки того же
        // имени — общая проверка Z6a (validateDelegationTarget).
        const std::string_view native = m_actx.ctx().declCppFacts().cppNameOf(f.declId());
        if (!native.empty()) {
            std::string delegate = utils::bareName(native);
            if (!delegate.empty()) {
                m_actx.ctx().target().methodDelegates().set(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id), bare, std::move(delegate));
            }
        } else if (const std::string* d = f.forwardingTarget(); d != nullptr && semantic::validateDelegationTarget(m_actx.ctx(), f)) {
            std::string delegate = utils::bareName(*d);
            if (!delegate.empty()) {
                m_actx.ctx().target().methodDelegates().set(m_actx.ctx().readTypes().store().desugaredTypeId(*type_id), bare, std::move(delegate));
            }
        }
    }
    // Строгое покрытие: каждая ФОРМА интерфейсного метода (имя + константность) обязана быть
    // реализована (`%name`/`name`). Порядок — по ключу std::map (детерминированные диагностики).
    for (const auto& [signature, ifaceKey] : ifaceBySignature) {
        (void)ifaceKey;
        if (seenSignatures.find(signature) == seenSignatures.end()) {
            m_actx.ctx().diag().report(Severity::Error, left->range(), "interface method '{}' of built-in type '{}' has no implementation in '='-definition",
                                       signature.first, type_name);
        }
    }
    const std::string_view ncdCppName = m_actx.ctx().declCppFacts().cppNameOf(ncd.declId());
    if (ncdCppName.empty()) {
        if (implementationTemplate) {
            m_core.exitScope();
        }
        m_actx.ctx().diag().report(Severity::Error, ncd.range(), "implementation of built-in type '{}' must have a native C++ name", type_name);
        return;
    }

    std::vector<std::string> includes;
    std::vector<std::string> libs;
    {
        // Тип, чей C++-класс ГЕНЕРИРУЕТСЯ (реализация описывает собственный класс), публикуется
        // заголовком модуля-владельца: заголовок модуля = его интерфейс, поэтому include типа —
        // именно этот заголовок, а не внешний `@[include]` из `.src`.
        if (analysis::builtinImplGeneratesCppClass(ncd, m_actx.ctx().attrs())) {
            // Модуль-владелец берётся с узла TypeDecl: RHS ClassDecl модулем не штампуется.
            if (ModuleResolver* resolver = m_actx.ctx().moduleResolver(); resolver != nullptr && binary_node.module.isValid()) {
                const std::string encoded = moduleEncodedName(resolver->moduleLogicalName(binary_node.module));
                if (!encoded.empty()) {
                    includes.push_back("#include \"" + moduleHeaderFileName(encoded) + "\"");
                }
            }
        }
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const std::string* header = firstAttrArg(attrs, ncd, attr::Include)) {
            includes.push_back(includeDirective(*header));
        }
        if (const std::string* lib = firstAttrArg(attrs, ncd, attr::Link)) {
            libs.push_back(*lib);
        }
    }

    if (!ncdCppName.empty()) {
        // Целевые C++-факты реализации builtin (C++-имя/include/libs) — в контракт цели (`target`),
        // НЕ в языковую модель (R1/R37); хранится на КАНОНИЧЕСКОМ типе (алиас `String` и цель `StrChar`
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
    }
    if (implementationTemplate) {
        m_core.exitScope();
    }
}

} // namespace trust
