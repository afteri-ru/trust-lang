#pragma once

// Query-сервис резолва типов и имён в модульном пространстве: аннотации типов, ключи
// регистрации типа, материализация «идентификатор обозначает тип», модульные ссылки,
// runtime-символы/интринсики. Владеет только стеком типовых параметров generic-функций.
// Материализованные факты пишутся в ПОЛЯ узлов AST (кодоген их не пересчитывает).

#include "ast/ast_nodes.hpp"
#include "location/module_index.hpp"
#include "symbols/symbol_table.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {

class Context;
class NamespaceScope;
class Symbol;
class TypeSystem;

class TypeResolution {
  public:
    /// `registry` — WRITER-ссылка реестра типов ([types.owner-of-form]): канал записи резолвера (интернирование
    /// реф-типов и т.п.). Передаётся явно, а не через `Context` ([layer.owner-transfer]).
    TypeResolution(Context& ctx, TypeSystem& registry, const SymbolTable& symbols, const NamespaceScope& namespaces);

    // Скоуп типовых параметров шаблона: параметры должны регистрироваться во ВНЕШНЕМ скоупе,
    // а resolveTypeRef обязан видеть `T`. Scope — ТРАНЗИЕНТНОЕ состояние запроса (не логический
    // тип-факт): допустим push/pop из const-аксессоров вывода (buildLambdaValueType).
    void pushTemplateParamScope(std::vector<std::pair<std::string, TypeId>> params) const;
    void popTemplateParamScope() const;
    /// Активировать типовые параметры объявления функции (`<T> f(...)`, метод) как scope для
    /// resolveTypeRef ДО buildFuncType. Парная — popTemplateParamScope().
    void pushFuncTemplateParamScope(const FuncDecl& func_node) const;
    [[nodiscard]] std::optional<TypeId> lookupTemplateParam(std::string_view name) const;

    [[nodiscard]] std::vector<StorageKey> typeStorageKeys(std::string_view name) const;
    [[nodiscard]] std::vector<StorageKey> typeStorageKeys(const AstNodeBase& decl, std::string_view name) const;
    /// Квалифицированное trust-имя в ТЕКУЩЕЙ области имён (`namespacePath` + локальное имя) — ЕДИНЫЙ
    /// кодек с `typeStorageKeys`; отдельного построения квалификации нет.
    [[nodiscard]] std::string qualifiedTypeName(std::string_view name) const;
    void aliasTypeKeys(TypeId id, const std::vector<StorageKey>& keys, MapperRange range) const;

    /// Резолвит аннотацию и МАТЕРИАЛИЗУЕТ результат в узле (`IdentName::resolvedTypeId`).
    [[nodiscard]] std::optional<TypeId> resolveTypeRef(const AstNodeBase& type_node, TypeId* deleterOutsideType = nullptr) const;
    /// Резолв аннотации с fail-closed диагностикой неразрешённого имени: `SemanticTypeNot` + note о
    /// нетранзитивности импортов. ЕДИНСТВЕННАЯ точка диагностики «type not found» у аннотаций;
    /// `false` — не разрешено (диагностика выдана либо причина уже диагностирована выше).
    bool resolveAnnotationWithDiagnostic(const AstNodeBase& type_node, TypeId& out) const;
    /// Поиск типа по имени: скоуп-стек (алиасы/shadowing), затем реестр типов.
    [[nodiscard]] std::optional<TypeId> lookupTypeName(std::string_view name) const;
    /// Injected-class-name: короткое имя текущего типа внутри его тела (C++-правило; не зависит от
    /// символа конструктора с тем же именем).
    [[nodiscard]] std::optional<TypeId> injectedClassNameType(std::string_view name) const;
    /// Поиск типа ТОЛЬКО в реестре (те же ключи видимости). Фолбэк для шаблонной позиции: symbol-
    /// резолв мог вернуть предобъявление non-template, затеняющее зарегистрированный шаблон
    /// (provider-интерфейс импортируется позже, чем резолвится сигнатура). Не второй путь
    /// вычисления факта: тот же кодек ключей, что у `lookupTypeName`.
    [[nodiscard]] std::optional<TypeId> lookupTypeNameInRegistry(std::string_view name) const;
    /// Материализует «идентификатор обозначает тип» (`IdentName`/`IdentType::resolvedTypeId`).
    void recordTypeName(const AstNodeBase& node, TypeId type_id) const;
    /// Тип, если символ обозначает ТИП, иначе INVALID_TYPE_ID.
    [[nodiscard]] TypeId typeNameOfSymbol(const Symbol& sym) const;
    /// Узел-объявление типа, к которому относится доверенный тип (nullptr - не доверенный).
    [[nodiscard]] const AstNodeBase* trustTypeDeclOf(TypeId typeId) const;
    /// Узел-объявление по `TypeId` (якорь `typeDeclarationId`, [call.scope-aware-bounds]); nullptr — объявления нет
    /// (builtin/синтетический тип или фрагмент AST отсутствует).
    [[nodiscard]] const AstNodeBase* declarationNodeOf(TypeId typeId) const;
    /// Функциональный тип по сигнатуре объявления (вход `getOrCreateFunctionType`).
    [[nodiscard]] TypeId buildFuncType(const FuncDecl& func_node) const;
    /// Тип ЗНАЧЕНИЯ лямбды: для generic-лямбды — functional-тип с собственными типовыми параметрами
    /// (closure-тип, `auto`-носитель); для обычной — тот же `buildFuncType`. ЕДИНЫЙ путь.
    [[nodiscard]] TypeId buildLambdaValueType(const FuncDecl& func_node) const;
    /// Типизация конструктора шаблона по типу-цели контекста (иначе no-op).
    void coerceTemplateCtor(AstNodeBase* init, TypeId target) const;

    void reportAmbiguousName(const AstNodeBase& node, std::string_view name, const std::vector<ModuleIndex>& candidates, std::string_view what) const;
    [[nodiscard]] std::string moduleLabel(ModuleIndex index) const;

    /// Был ли узел-набор (`:(:A + :B)`) разрешён как ТИП (а не как значение): маркер ставит
    /// `resolveTypeRef`/`internTypeSet` (единая точка материализации факта).
    [[nodiscard]] bool isResolvedTypeSetNode(const AstNodeBase& node) const { return m_typeSetNodes.contains(&node); }
    void markTypeSetType(const AstNodeBase& node) const { m_typeSetNodes.insert(&node); }

    /// WRITER-ссылка реестра типов ([types.owner-of-form]): резолвер — часть зоны записи (интернирует реф-типы).
    [[nodiscard]] TypeSystem& registry() const noexcept { return m_registry; }

  private:
    [[nodiscard]] std::optional<TypeId> resolveTypeRefImpl(const AstNodeBase& type_node) const;
    /// Резолв член-ТИПА владельца-инстанса (`Owner<...>::A::B::…`): цепочка имён свёртывается по
    /// владельцу (с подстановкой типовых аргументов для native-шаблона). Диагностика — при отсутствии.
    [[nodiscard]] std::optional<TypeId> resolveMemberTypeOf(TypeId owner, const IdentType& it) const;
    /// Один шаг цепочки член-ТИПОВ: объявленный член-тип у `owner`. `INVALID_TYPE_ID` + диагностика,
    /// если член-тип не найден (в т.ч. на промежуточном уровне).
    [[nodiscard]] TypeId memberTypeStep(TypeId owner, const std::string& memberName, const MapperRange& range) const;
    /// Единственная точка применения ортогональных квалификаторов аннотации (const + reftype).
    /// `deleterOutsideType` (необязательный выход) — тип deleter'а, который НЕ входит в тип
    /// (`shared`); у `unique` deleter — часть identity (`RefTypeData`), выход не заполняется.
    [[nodiscard]] QualType applyAnnotationQualifiers(QualType base, const AstNodeAttr& node, MapperRange range, TypeId* deleterOutsideType = nullptr) const;
    [[nodiscard]] std::optional<TypeId> resolveRefAnnotation(const AstNodeBase& type_node) const;
    [[nodiscard]] std::optional<TypeId> resolveTupleAnnotation(const IdentType& it, std::string_view name) const;
    /// Резолв одного типового аргумента `Name<...>`/`:Function<...>` (тип/value-проверки — у вызывающего).
    [[nodiscard]] std::optional<TypeId> resolveTemplateArgument(const AstNodeBase& arg) const;
    /// Встроенный функциональный тип `:Function<:Ret, :P1, ..., :T...>` (return-first).
    [[nodiscard]] std::optional<TypeId> resolveFunctionTypeAnnotation(const IdentType& it) const;

    Context& m_ctx;
    TypeSystem& m_registry;
    const SymbolTable& m_symbols;
    const NamespaceScope& m_namespaces;
    /// Транзиентный стек scope'ов типовых параметров (query-state, не логический факт типа).
    mutable std::vector<std::unordered_map<std::string, TypeId>> m_templateParamScopes;
    /// Узлы-наборы, разрешённые как тип (маркер «тип-позиция» для проверки «набор как значение»).
    mutable std::unordered_set<const AstNodeBase*> m_typeSetNodes;
};

} // namespace trust
