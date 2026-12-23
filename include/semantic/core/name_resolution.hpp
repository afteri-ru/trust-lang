#pragma once

// Единый однопроходный проход разрешения имён (обязательное ядро семантики).
// NameResolutionPass - ДРАЙВЕР (издатель событий): владеет обходом AST, скоуп-стеком и
// подключёнными InlineAnalysisHook. Тяжёлая анализ-логика - в компонентах
// DeclAnalyzer/ExprTyper/AccessResolver/TrustAnalyzer (см. *_analyzer.hpp/*_analyzer.cpp),
// разделяющие AnalysisContext (m_actx) и обращающиеся к драйверу (рекурсия/скоупы/резолв имён)
// через ссылку m_core (дружба). Публичный контракт и модель «драйвер + хуки» сохранены.

#include "semantic/core/pass.hpp"
#include "semantic/core/inline_hook.hpp"
#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/typer/expr_typer.hpp"
#include "semantic/typer/access_resolver.hpp"
#include "semantic/verify/trust_analyzer.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/kind_dispatch.hpp"
#include "location/module_index.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace trust {

namespace semantic {
/// Условие управляющей конструкции (`if`/`while`/`do-while`/`iif`) обязано иметь логическое
/// значение; единый владелец правила для всех конструкций.
bool checkConditionHasLogicalValue(AnalysisContext& actx, const AstNodeBase* cond, std::string_view construct);
} // namespace semantic

class NameResolutionPass {
  public:
    explicit NameResolutionPass(AnalysisContext& actx);

    /// Подключает опциональный анализатор (параллельно к обходу ядра).
    /// ВАЖНО: всегда-подключённый ContextMacroExpander должен быть добавлен до
    /// остальных хуков (его onNode первым раскрывает ContextMacro/квалификатор @::).
    void addHook(std::unique_ptr<InlineAnalysisHook> hook);

    /// Выполняет однопроходное разрешение имён над корневым списком операторов.
    void run(std::vector<AstNodePtr>& ast_nodes);

    /// Финальный проход по подключённым хукам (после завершения обхода).
    void finalize();

    void analyzeNode(AstNodePtr& self);
    void enterScope(const AstNodeBase& node);
    void exitScope();
    Symbol* resolveSimple(AstNodeBase* node, std::string_view name);
    /// Применение квалификаторов объявления/аннотации (const/reftype/deleter/…) единым резолвером.
    /// `deleterOutsideType` (необязательный выход) — тип deleter'а, не входящий в тип (`shared`).
    QualType applyRefAttrs(QualType base, const AstNodeAttr& node, MapperRange range, TypeId* deleterOutsideType = nullptr);
    std::vector<std::unique_ptr<InlineAnalysisHook>>& hooks() noexcept { return m_hooks; }
    ExprTyper& typer() noexcept { return m_typer; }
    TrustAnalyzer& trust() noexcept { return m_trust; }

  private:
    /// Обход реальных детей через единый источник AstNodeBase::collectChildren
    /// (ссылки на слоты, чтобы хук мог заменять узлы). Не открывает скоупы -
    /// это делает analyzeNode.
    void analyzeChildren(AstNodePtr& self);

    // ОДНА таблица: default doTraverse (обход детей + пост-обработка), override-ы - полное
    // действие фазы для группы kinds. `consumed` - узел заменён хуком: leaf-действие
    // пропускается, обход детей сохраняется. `END` - reject, а не default-обход.
    using NodeHandler = void (NameResolutionPass::*)(AstNodePtr&, bool consumed);
    using NodeHandlerTable = std::array<NodeHandler, kParserKindSlotCount>;

    static const NodeHandlerTable& semaActions();
    /// Явный reject для END: END - не узел (см. ast/MEMORY.md).
    void doReject(AstNodePtr& self, bool consumed);

    // Групповые обработчики: каждый - полное действие фазы для группы kinds.
    void doModuleDecl(AstNodePtr& self, bool consumed);
    void doScopeBlock(AstNodePtr& self, bool consumed);
    void doScopeContainer(AstNodePtr& self, bool consumed);
    void doLoop(AstNodePtr& self, bool consumed);
    void doDoWhile(AstNodePtr& self, bool consumed);
    void doWith(AstNodePtr& self, bool consumed);
    void doFuncDecl(AstNodePtr& self, bool consumed);
    void doSkip(AstNodePtr& self, bool consumed);
    void doCatch(AstNodePtr& self, bool consumed);
    void doDestructure(AstNodePtr& self, bool consumed);
    void doDict(AstNodePtr& self, bool consumed);
    void doArray(AstNodePtr& self, bool consumed);
    void doRange(AstNodePtr& self, bool consumed);
    void doCheckArea(AstNodePtr& self, bool consumed);
    void doDebug(AstNodePtr& self, bool consumed);
    void doTrustContract(AstNodePtr& self, bool consumed);
    void doTrustElem(AstNodePtr& self, bool consumed);
    void doAccess(AstNodePtr& self, bool consumed);
    /// Walrus `(name := expr)` к семантике доходить не должен (разворачивается пре-семантически);
    /// выживший узел (напр. в условии управляющей конструкции) - явная ошибка, без тихой типизации.
    void doWalrus(AstNodePtr& self, bool consumed);
    void doAssign(AstNodePtr& self, bool consumed);
    void doBranch(AstNodePtr& self, bool consumed);
    void doTraverse(AstNodePtr& self, bool consumed);

    // Групповые обработчики: leaf-действие + стандартный обход детей/пост-обработка.
    void doVarDecl(AstNodePtr& self, bool consumed);
    void doTypeDecl(AstNodePtr& self, bool consumed);
    void doReturnStmt(AstNodePtr& self, bool consumed);
    /// Корутинная передача (`await`/`yield`): допустима только в функции с `@[coroutine@]`.
    void doCoroutineTransfer(AstNodePtr& self, bool consumed);
    /// Комбинатор ожидания (`when_all`/`when_any`): guard `@[coroutine@]` + непустой набор операндов.
    void doWhen(AstNodePtr& self, bool consumed);
    void doIdentOrArg(AstNodePtr& self, bool consumed);
    /// Синтаксическая ссылка `$N`: семантика определяет роль (`$0` → приёмник метода и т.п.).
    void doArgRef(AstNodePtr& self, bool consumed);
    /// Роли системных ссылок `$^` / `$$` / `$*` (kind LastResultRef/ParentRef/ArgsDictRef).
    void doSystemRef(AstNodePtr& self, bool consumed);
    /// Текущий объект `$0` (семантический узел SelfExpr): тип из символа приёмника; вне метода — ошибка.
    void doSelfExpr(AstNodePtr& self, bool consumed);
    /// `:$0` — значение рантайм-дескриптора текущего объекта (тип `:TypeInfo`); вне метода — ошибка.
    void doContextTypeValue(AstNodePtr& self, bool consumed);
    void doTypeInfoRef(AstNodePtr& self, bool consumed);
    void doEmbedExpr(AstNodePtr& self, bool consumed);
    /// Литерал системного имени (`SYSTEM_NAME`): как значение запрещён (потребитель — рефлекторы).
    void doSystemName(AstNodePtr& self, bool consumed);
    void doAppendStmt(AstNodePtr& self, bool consumed);
    /// Встроенный рефлектор компилятора `_name_(...)`: разрешение (reflect_expander).
    void doCall(AstNodePtr& self, bool consumed);

    /// Единая диагностика неразрешённой псевдопеременной `$^` (Ident/SystemRefExpr).
    void reportResultCaptureError(const AstNodePtr& self);

    // Leaf-действия (без рекурсии); вызываются только из групповых обработчиков.
    void handleVarDecl(AstNodePtr& self);
    void handleTypeDecl(AstNodePtr& self);
    void handleReturnStmt(AstNodePtr& self);
    /// Пост-проверка: значение `return` совместимо с функциональным типом возврата функции.
    void checkFunctionReturnValue(const JumpStmt& jump);
    /// Проверка: `await`/`yield` вне функции с `@[coroutine@]` — ошибка.
    void handleCoroutineTransfer(AstNodePtr& self);
    /// Guard комбинатора ожидания: только в `@[coroutine@]`, набор операндов непуст.
    void handleWhen(AstNodePtr& self);
    void handleIdent(AstNodePtr& self);
    void handleEmbedExpr(AstNodePtr& self);
    void handleAppendNode(AstNodePtr& self);

    /// Стандартное завершение обработчика: обход детей + пост-порядковая обработка.
    void finishTraverse(AstNodePtr& self);

    /// Скоуп-контейнеры (ModuleDecl/sequence/ScopeBlock/TryCatchStmt): вложенный скоуп на тело.
    void analyzeScopeContainer(AstNodePtr& self);
    /// Оператор with(...){...}else{...} (RAII-менеджер контекста): биндинги, тело, ветка else.
    void analyzeWithStmt(AstNodePtr& self);
    /// Объявление функции/лямбды/нативного шаблона-типа.
    void analyzeFuncDeclNode(AstNodePtr& self);
    /// Ветка catch(...) : отдельный вложенный скоуп + связывание переменной.
    void analyzeCatchBlockNode(AstNodePtr& self);
    /// Термин решателя trust-контракта @( term, args... @); для кванторов - связка.
    void analyzeTrustElemNode(AstNodePtr& self);
    /// Пост-порядковая обработка узла: типизация + синтетические временные ($^ / match / return).
    void analyzeNodeTail(AstNodePtr& self);

    // Вспомогательные: вход/выход скоупа с уведомлением хуков.
    /// Проверка зарегистрированной области поиска (`... = X`): `using namespace` принимает ТОЛЬКО
    /// namespace-области. Тип владеет членским скоупом (`T::member`) и отклоняется; значение/функция —
    /// тоже; отсутствующая область — «нет имён».
    void checkSearchScope(const UsingScopeRecord& search);
    /// Ключ сайта импорта в скоупе: импортёр + модуль части + нормализованные маски.
    /// ЕДИНЫЙ типизированный формат идентичности сайта.
    struct ImportSiteKey {
        ModuleIndex importer{};
        ModuleIndex imported{};
        std::string masksKey;

        bool operator==(const ImportSiteKey&) const = default;
    };

    struct ImportSiteKeyHash {
        [[nodiscard]] std::size_t operator()(const ImportSiteKey& key) const noexcept {
            const std::size_t importerHash = std::hash<ModuleIndex>{}(key.importer);
            const std::size_t importedHash = std::hash<ModuleIndex>{}(key.imported);
            const std::size_t masksHash = std::hash<std::string_view>{}(key.masksKey);
            return importerHash ^ (importedHash * 0x9e3779b9u) ^ (masksHash << 1);
        }
    };

    /// Ключи импорт-сайтов текущего scope: (moduleIndex|normalized masks) -> сайт.
    /// Очищаются при выходе из scope; повторный ключ — duplicate-import.
    std::unordered_map<std::size_t, std::unordered_set<ImportSiteKey, ImportSiteKeyHash>> m_importKeys;

    /// Ссылка, разрешённая в объявление ДРУГОГО модуля (алиас функции, реэкспорт): текст узла
    /// нормализуется на имя объявления, `moduleRef` — на модуль-владелец (иначе кодоген напечатал
    /// бы несуществующий C++-символ по имени-алиасу).
    void normalizeResolvedRef(AstNodeBase* node, const Symbol& sym);
    /// Обработка оператора `... = X` (using): регистрирует область/области имён RHS
    /// как префиксы поиска в текущем скоупе. Возвращает true, если узел обработан
    /// (AssignOp с левым Ellipsis) - RHS как значение не резолвится.
    bool handleUsingImport(const AstNodeBase& self);
    /// Резолв имени узла с диагностикой «undefined name» (единый источник для компонентов).
    const Symbol* lookupOrError(AstNodeBase& node);
    /// Неявный доступ к члену текущего объекта: поле/метод без объекта внутри экземплярного
    /// метода. true — узел обработан (заменён на `$0.member` или ErrorExpr с диагностикой).
    bool tryImplicitMemberReference(AstNodePtr& self);
    /// `using`-резолв уже выдал диагностику неоднозначности для текущего узла: повторное
    /// «undefined name» не печатается (иначе одна ошибка даёт две строки).
    bool m_usingAmbiguityReported = false;
    /// Проверка встроенного маркера `@_CHECK_AREA_`: валидирует текущую область (из
    /// единого скоуп-стека - создатели скоупов) и атрибуты области, затем удаляет маркер.
    void analyzeCheckAreaStmt(AstNodePtr& self);
    /// Учёт `[]=` в статическом размере словаря: `d []= v` увеличивает известный размер (dims);
    /// spread-merge `d []= ... dict` переносит размер/типы полей операнда. LHS — простой Ident.
    void handleAppendStmt(const Binary& append);

    /// Обработка встроенных системных маркеров отладочного вывода (УРОВЕНЬ 1): `@_DEBUG_(...)`
    /// устанавливает (пустой => сбрасывает) фильтр вывода; `@_DEBUG_SCOPE_(...)` печатает дамп
    /// состояния скоупа анализатора в этой точке (если ключевые слова проходят под фильтр).
    /// Маркер кода не генерирует и УДАЛЯЕТСЯ после обработки.
    void analyzeDebugStmt(AstNodePtr& self);
    /// Проверка атрибута `@[matcher("fn")@]` на операторе match: резолвит имя функции-предиката
    /// `bool fn(T_value, T_pattern)` и проверяет её объявление (арность=2, возврат bool). Вызывается
    /// пост-порядково для MatchingStmt (типы scrutinee/pattern уже известны). Код не генерирует.
    void analyzeMatchMatcher(MatchStmt& match);

    /// Проверка применимости сравнения по значению (`tmp == pattern`) для value-шаблонов match:
    /// синтезирует узел `==` и типизирует его ЕДИНОЙ логикой `ExprTyper` (без дублирования правил).
    /// Type-match и matcher-режим пропускаются (у них своя семантика).
    void analyzeMatchPatterns(MatchStmt& match);

    /// Полнота match по перечислению без `default` (P3-1): если все паттерны — члены того же
    /// enum-типа, отсутствие ветвей для части членов — ошибка. Для иных паттернов полнота
    /// недоказуема → пропуск. Действует для `:Enum` и `:CEnum`.
    void checkEnumMatchExhaustive(MatchStmt& match);

    /// План type-ветвей match (`~`/`~~`/`~~~`/`<~`/`<~~`): валидирует вид паттерна и пишет
    /// `MatchCasePattern::check` через ЕДИНЫЙ `planTypeCheck` (тот же, что у выражений).
    /// Полевые проверки (`~~`/`~~~`) на полиморфном/стёртом типе — явная ошибка (нет метаданных).
    void analyzeMatchTypeBranches(MatchStmt& match);

    /// Подготовка match ДО анализа тел ветвей: синтез scrutinee-временной, matcher/паттерны/планы
    /// type-ветвей, валидация и материализация биндингов `case(x:T)`. Семантика — единственный
    /// владелец этих фактов; тела ветвей видят биндинг с суженным типом.
    void prepareMatchAnalysis(MatchStmt& match);

    /// Валидация/материализация биндингов ветвей `case(x:T)` (после планов type-ветвей):
    /// проверяет применимость и допустимость формы сужения, пишет `MatchCasePattern::narrowForm`
    /// и `VarDecl::inferredType` биндинга (константный тип паттерна).
    void analyzeMatchBindings(MatchStmt& match);

    /// Объявляет биндинг ветки в текущем (ветвевом) скоупе: локальный символ с типом сужения.
    void declareMatchBinding(MatchStmt::MatchCasePattern& pattern);

    /// Полнота type-match без `default`/`:Any`: для закрытых trust-иерархий, перечислений и
    /// перечислимых вариантов/наборов-значений проверяет покрытие; для открытых/стёртых/
    /// интерфейсных источников требует явную ветвь `default`/`:Any` (диагностика `type-match-not-exhaustive`).
    void checkTypeMatchExhaustive(MatchStmt& match);

    /// Общий контекст семантики (разделяется между драйвером и анализаторами).
    AnalysisContext& m_actx;
    /// Опциональные анализаторы (подписчики событий обхода).
    std::vector<std::unique_ptr<InlineAnalysisHook>> m_hooks;

    /// Компоненты-анализаторы (владеют анализом деклараций/типизацией/доступами/контрактами).
    DeclAnalyzer m_decl;
    ExprTyper m_typer;
    AccessResolver m_access;
    TrustAnalyzer m_trust;
};

} // namespace trust
