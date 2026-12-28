#include "semantic/diag.hpp"

// Семантический гейт реализаций builtin-типов (до HIR/кодогена).
#include "semantic/verify/provider_check.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "target/target.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "types/types.hpp"

#include <set>
#include <string>

namespace trust {

namespace {

/// ЕДИНЫЙ энумератор type-полей узла AST/HIR: вызывает `fn(QualType)`/`fn(TypeId)` для каждого
/// семантического слота типа. Единственный источник списка полей ([fact.owner]) — используется и
/// provider-гейтом (`ProviderChecker`), и сборщиком используемых типов (`TypeCollector`).
template <typename FState, typename FType>
void forEachNodeTypeField(const AstNodeBase& node, FState&& onState, FType&& onType) {
    if (const auto* lit = node.is<Literal>() ? node.as<Literal>() : nullptr) {
        onState(lit->typeState);
    }
    if (const auto* b = node.is<Binary>() ? node.as<Binary>() : nullptr) {
        onState(b->lhsType);
        onState(b->rhsType);
        onState(b->resultType);
        onState(b->commonType);
        for (const TypeId t : ast::callSiteOf(*b).argumentCasts()) {
            onType(t);
        }
    }
    if (const auto* call = node.is<CallExpr>() ? node.as<CallExpr>() : nullptr) {
        onState(call->resultState);
        onType(call->resultType);
        onType(ast::callSiteOf(*call).effectiveSignature());
        for (const TypeId t : ast::callSiteOf(*call).argumentCasts()) {
            onType(t);
        }
        for (const TypeId t : ast::callSiteOf(*call).templateArguments()) {
            onType(t);
        }
    }
    if (const auto* var = node.is<VarDecl>() ? node.as<VarDecl>() : nullptr) {
        onState(var->inferredType);
    }
    if (const auto* destr = node.is<DestructureDecl>() ? node.as<DestructureDecl>() : nullptr) {
        onState(destr->m_sourceType);
        for (const DestructureDecl::Target& target : destr->m_targets) {
            onType(target.anyCastType);
        }
        for (const DestructureDecl::Target& target : destr->m_targets) {
            onType(target.declaredType);
        }
    }
    if (const auto* take = node.is<RefTakeExpr>() ? node.as<RefTakeExpr>() : nullptr) {
        onState(take->m_resultType);
    }
    if (const auto* make = node.is<RefMakeExpr>() ? node.as<RefMakeExpr>() : nullptr) {
        onState(make->m_resultType);
        for (const TypeId t : make->callResolution.templateArguments()) {
            onType(t);
        }
        if (make->m_explicitTemplateArgs.has_value()) {
            for (const TemplateArg& arg : *make->m_explicitTemplateArgs) {
                if (arg.node == nullptr || !arg.node->is<IdentType>()) {
                    continue;
                }
                const auto& it = static_cast<const IdentType&>(*arg.node);
                onState(it.resolvedState);
                onType(it.resolvedTypeId);
            }
        }
    }
    if (const auto* dl = node.is<DictLiteralNode>() ? node.as<DictLiteralNode>() : nullptr) {
        onState(dl->arrayType);
        onState(dl->tensorType);
        onState(dl->castSourceType);
        onState(dl->resultState);
    }
    if (const auto* range = node.is<RangeExpr>() ? node.as<RangeExpr>() : nullptr) {
        onState(range->resultState);
        onType(range->elementType.getTypeId());
    }
    if (const auto* name = node.is<IdentName>() ? node.as<IdentName>() : nullptr) {
        onType(name->resolvedTypeId);
        onState(name->valueType);
    }
    if (const auto* arg = node.is<Parameter>() ? node.as<Parameter>() : nullptr) {
        onState(arg->resultType);
    }
    if (const auto* cap = node.is<Capture>() ? node.as<Capture>() : nullptr) {
        onState(cap->resultType);
    }
    if (const auto* arg = node.is<CallArgument>() ? node.as<CallArgument>() : nullptr) {
        onState(arg->resultType);
    }
    if (const auto* elem = node.is<ElementMember>() ? node.as<ElementMember>() : nullptr) {
        onState(elem->resultType);
    }
}

class ProviderChecker {
  public:
    ProviderChecker(Context& ctx, const TypeReadModel& types)
    : m_ctx(ctx)
    , m_types(types) {}

    void walk(const AstNodePtr& node) {
        if (!node) {
            return;
        }
        visit(*node);
        for (const AstNodePtr& child : node->children()) {
            walk(child);
        }
    }

    void visit(const AstNodeBase& node) {
        forEachNodeTypeField(node, [&](QualType state) { checkState(state, node.range()); }, [&](TypeId id) { checkType(id, node.range()); });
    }

  private:
    void checkState(QualType state, MapperRange range) {
        if (state.isValid()) {
            checkType(state.getTypeId(), range);
        }
    }

    void checkType(TypeId id, MapperRange range) {
        if (id == INVALID_TYPE_ID) {
            return;
        }
        // Низкоуровневый const типового аргумента (`const T`) — identity-бит АРГУМЕНТА: реализация
        // builtin-типа и его C++-факты принадлежат внутреннему типу `T` (провайдер от const не зависит).
        const TypeId desugared = m_types.store().desugaredTypeId(id);
        const TypeId canonical = isLowConstValueType(desugared) ? withoutLowConst(desugared) : desugared;
        if (canonical == INVALID_TYPE_ID || !m_visitedTypes.insert(canonical).second) {
            return; // циклы ссылочных типов (self-referencing Node) не обходим повторно
        }
        // Провайдер TChar обязан предоставить символьный C++-тип (wchar_t/char16_t/char32_t):
        // иной C++-тип не имеет префикса строкового литерала `'…'`.
        if (canonical == m_types.getType(type::TChar)) {
            const std::string_view cpp = m_ctx.target().typeCppFacts().cppNameOf(m_types.store().cppFactsKeyOf(canonical));
            if (cpp != "wchar_t" && cpp != "char16_t" && cpp != "char32_t") {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTCharProvider, range, std::string(cpp));
            }
        }
        // Ссылочные обёртки: `shared`/`weak`/`unique` лоуэрятся в стандартные типы C++ (`<memory>`),
        // guarded-варианты (`AccessShared`/`Weak`) — заголовок `trusted-cpp-sync.hpp` (подключает
        // коллектор включаемых типов по политике доступа); отдельная provider-проверка не нужна.
        // Структурные контейнеры не имеют собственной реализации: требуют реализацию
        // абстрактного builtin-типа (единый маппинг — BuiltinRegistry::abstractBuiltinOf).
        if (const TypeId abstractId = m_types.builtins().abstractBuiltinOf(canonical); abstractId != INVALID_TYPE_ID) {
            requireBuiltin(abstractId, range);
        } else if (m_types.store().isBuiltinType(canonical)) {
            requireBuiltin(canonical, range);
        }
        // Составные типы: рекурсия по типовым полям (цикл-защита — m_visitedTypes).
        if (const auto data = m_types.store().getTypeData(canonical); data.has_value()) {
            forEachTypeChild(*data, ChildChecker{*this, range});
        }
    }

    void requireBuiltin(TypeId id, MapperRange range) {
        if (id == INVALID_TYPE_ID) {
            return;
        }
        const TypeId desugaredId = m_types.store().desugaredTypeId(id);
        const TypeId canonical = isLowConstValueType(desugaredId) ? withoutLowConst(desugaredId) : desugaredId;
        // Ссылочные обёртки (ptr/ref/unique/shared/…) реализацию не несут: для unique/shared
        // обёртку проверяет ветка RefType в checkType, а pointee-значение не материализуется.
        if (typeRefOf(canonical).has_value()) {
            return;
        }
        // Обобщённые группы-алиасы (Integers/Numbers/Strings/Tensors) — только статические
        // сравнения типов, реализации не требуют.
        if (canonical == m_types.getType(type_generic::Integers) || canonical == m_types.getType(type_generic::Numbers) ||
            canonical == m_types.getType(type_generic::Strings) || canonical == m_types.getType(type_generic::Tensors)) {
            return;
        }
        // Тип с загруженной реализацией (`=` из `.src`) или собственной C++-репрезентацией
        // (интринсик: Bool/Int*/UInt*/Float32/64, Char/WChar) покрыт.
        const TypeId factsKey = m_types.store().cppFactsKeyOf(canonical);
        if (m_ctx.target().typeCppFacts().hasUser(factsKey)) {
            return;
        }
        if (!m_ctx.target().typeCppFacts().cppNameOf(factsKey).empty()) {
            return;
        }
        // Нативный шаблон (`std::basic_string<Elem, Traits, Alloc>`, `allocator<Elem>`, `Optional<T>`): целевое C++-имя —
        // `cppTemplate` владельца-маркера (факты консолидированы на нём через `cppFactsKeyOf`).
        if (const CppTypeFacts* facts = m_ctx.target().typeCppFacts().factsOf(factsKey); facts != nullptr && !facts->cppTemplate.empty()) {
            return;
        }
        // Метки групп/sentinel'ы (Void/None/Auto/категории) как значения не материализуются.
        if (isMarkerGroup(typeGroupOf(canonical))) {
            return;
        }
        if (!m_checkedBuiltins.insert(canonical).second) {
            return;
        }
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticImplementationOf, range, m_types.printer().typeNameOf(canonical));
    }

    struct ChildChecker {
        ProviderChecker& checker;
        MapperRange range;

        void operator()(TypeId child) const { checker.checkType(child, range); }
    };

    Context& m_ctx;
    const TypeReadModel& m_types;
    std::set<TypeId> m_checkedBuiltins;
    std::set<TypeId> m_visitedTypes;
};

/// Сборщик типов, реально встречающихся в типизированной AST/HIR (те же type-поля, что проверяет
/// provider-гейт — единый `forEachNodeTypeField`, [fact.owner]). Транзитивно обходит type-детей
/// (`forEachTypeChild`) с защитой от циклов. Диагностик НЕ выдаёт: это read-model для гейта
/// публикации (эмитируются объявления только используемых типов).
class TypeCollector {
  public:
    TypeCollector(const TypeReadModel& types, std::set<TypeId>& out)
    : m_types(types)
    , m_out(out) {}

    void walk(const AstNodePtr& node) {
        if (!node) {
            return;
        }
        forEachNodeTypeField(*node, [&](QualType state) { collectState(state); }, [&](TypeId id) { collectType(id); });
        for (const AstNodePtr& child : node->children()) {
            walk(child);
        }
    }

  private:
    void collectState(QualType state) {
        if (state.isValid()) {
            collectType(state.getTypeId());
        }
    }

    void collectType(TypeId id) {
        if (id == INVALID_TYPE_ID) {
            return;
        }
        const TypeId canonical = m_types.store().desugaredTypeId(id);
        if (canonical == INVALID_TYPE_ID || !m_seen.insert(canonical).second) {
            return;
        }
        m_out.insert(canonical);
        if (const auto data = m_types.store().getTypeData(canonical); data.has_value()) {
            forEachTypeChild(*data, [&](TypeId child) { collectType(child); });
        }
    }

    const TypeReadModel& m_types;
    std::set<TypeId>& m_out;
    std::set<TypeId> m_seen;
};

} // namespace

bool verifyBuiltinProviders(Context& ctx, const TypeReadModel& types, const std::vector<AstNodePtr>& roots) {
    const std::size_t errorsBefore = ctx.diag().errorCount();
    ProviderChecker checker(ctx, types);
    for (const AstNodePtr& root : roots) {
        checker.walk(root);
    }
    return ctx.diag().errorCount() == errorsBefore;
}

bool verifySemanticProviders(Context& ctx, const std::vector<AstNodePtr>& roots) {
    return verifyBuiltinProviders(ctx, ctx.types(), roots);
}

void collectTypesInAst(const TypeReadModel& types, const std::vector<AstNodePtr>& roots, std::set<TypeId>& out) {
    TypeCollector collector(types, out);
    for (const AstNodePtr& root : roots) {
        collector.walk(root);
    }
}

} // namespace trust