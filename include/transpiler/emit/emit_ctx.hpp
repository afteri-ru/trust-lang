#pragma once

// Общий контекст кодогенерации (CppEmitContext): всё mutable-состояние транспилятора и
// низкоуровневые операции вывода/маппинга/отступа. Вынесено из монолитного CppTranspiler
// в отдельный, независимо тестируемый контейнер. Эмиттеры (TypeNameResolver/DeclEmitter/...) и
// драйвер CppTranspiler разделяют этот контекст. CppEmitContext НЕ зависит от диспетчера.

#include "ast/ast_nodes.hpp"
#include "analysis/modes.hpp"
#include "attrs/attr_pool.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/report.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "representation/table.hpp"
#include "session/run_services.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <unordered_set>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

class CppEmitContext;
class ModuleResolver;
class CallExpr;

/// Вид защиты стека вызова функции (из атрибута @[stack_check@]),
/// собираемый при эмиссии объявления/определения функции (см. DeclEmitter).
/// size == 0 → check_stack_limit() (free >= m_stack_limit + reserve); size > 0 → check_overflow(size).
struct StackCheckGuard {
    long size = 0; ///< @[stack_check(N)@] → check_overflow(N); 0 = limit (check_stack_limit)
};

/// Защита стека функции из атрибута @[stack_check@]: size==0 → check_stack_limit(),
/// size>0 → check_overflow(N). Семантика уже проверила неотрицательность/целочисленность.
[[nodiscard]] std::optional<StackCheckGuard> stackCheckGuardOf(const FuncDecl& func, const AttrPool& attrs);

/// Индекс «текст trust-имени → объявление» для источников без узла-ссылки (атрибуты, CLI):
/// второй кандидат с тем же текстом делает запись неоднозначной (диагностика в точке использования).
struct TextDeclarationIndex {
    DeclId decl{};
    bool ambiguous = false;

    void add(DeclId identity) noexcept {
        if (!decl.isValid()) {
            decl = identity;
            return;
        }
        if (decl != identity) {
            ambiguous = true;
        }
    }
};

/// Результат текстового поиска в таблицах кодогена (см. TextDeclarationIndex).
struct TextLookup {
    enum class Status {
        Found,
        NotFound,
        Ambiguous,
    };
    Status status = Status::NotFound;
    const std::string* value = nullptr; ///< валиден только при status == Found
};

/// Контекст вложенности генерации: уровень отступа. Единый стек вместо вложенных

/// CppTranspiler-объектов и ручного проброса indent аргументами. Индентация
/// определяется по вершине стека (см. indentLevel()).
struct ScopeContext {
    int indent = 0; ///< уровень отступа (4 пробела на уровень)
};

/// RAII-обёртка временной подстановки «имя функции → C++-значение возврата» при эмиссии
/// пост-условий перед `return`: устанавливает m_resultName/m_resultCpp, восстанавливает
/// предыдущие значения в деструкторе (безопасно при раннем выходе).
class ResultGuard {
  public:
    ResultGuard(CppEmitContext& ectx, std::string name, std::string cpp);
    ~ResultGuard();
    ResultGuard(const ResultGuard&) = delete;
    ResultGuard& operator=(const ResultGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    std::string m_savedName;
    std::string m_savedCpp;
};

/// RAII-обёртка активных имён типовых параметров шаблона: сохраняет/восстанавливает
/// `m_activeTemplateParams` (generic-функции не должны затирать активные параметры
/// объемлющего record-шаблона; ранние return не оставляют мусор).
class ActiveTemplateParamsGuard {
  public:
    ActiveTemplateParamsGuard(CppEmitContext& ectx, std::vector<std::string> names);
    ~ActiveTemplateParamsGuard();
    ActiveTemplateParamsGuard(const ActiveTemplateParamsGuard&) = delete;
    ActiveTemplateParamsGuard& operator=(const ActiveTemplateParamsGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    std::vector<std::string> m_saved;
};

/// Выходной поток и лексическая область текущей эмиссии.
struct OutputState {
    MapperFile out;
    std::vector<ScopeContext> scopeStack;
    std::vector<std::string> namespaceStack;
    /// Абсолютные trust-пути открытых namespace-областей (параллельно `namespaceStack`): нужны
    /// extension-предикату вложенных блоков (`A:: { C:: ... }` → `A::C`).
    std::vector<std::string> trustNamespaceStack;
    ModuleIndex currentModule = ModuleIndex::invalid();
    std::string selfHeaderInclude;
    /// Препендить `selfHeaderInclude` первой директивой `generateToFile`. `false` — модуль
    /// дописывается в TU, чей пакетный заголовок уже включён (один TU на пакет); при этом
    /// `selfHeaderInclude` СОХРАНЯЕТСЯ как сигнал «диапазоны объявлений принадлежат заголовку»
    /// ([artifacts.source-map]: `recordRange=false` в карте).
    bool prependSelfInclude = true;
    /// Директива `#include "<own>.hppt"` собственного заголовка модуля: при генерации
    /// заголовка/`.cppt` include типа из ТОГО ЖЕ модуля не эмитится (self-include бессмыслен).
    std::string ownHeaderInclude;
    /// Выражение приёмника для системного имени `$0` (текущий объект): `(*this)` внутри
    /// метода-члена; вне метода пусто (`$0` недопустим).
    std::string selfExpr;

    [[nodiscard]] int indentLevel() const noexcept { return scopeStack.empty() ? 0 : scopeStack.back().indent; }
    [[nodiscard]] std::string indentPrefix() const { return std::string(static_cast<std::size_t>(indentLevel()) * 4, ' '); }
    /// C++-имя сущности внутри текущих namespace-областей: `<ns>::...::<name>`.
    /// `namespaceStack` хранит уже закодированные C++-пути (целевой кодек), поэтому здесь
    /// только конкатенация — кодек применяется один раз, на входе стека ([fact.canonicalizer]).
    [[nodiscard]] std::string qualifiedCppName(std::string_view name) const;
};

/// Переключатели текущей точки эмиссии.
struct EmitModeState {
    int exprDepth = 0;
    /// Корень условия (`if`/`while`/`do-while`) уже изолирован внешними скобками конструкции:
    /// бинарное выражение на глубине 1 эмитится без собственной пары скобок (`if (a == b)`).
    bool rootBinaryUnparenthesized = false;
    bool inDefaultArg = false;
    bool inCppBlock = false;
    bool forwardDeclOnly = false;
    /// Идёт эмиссия ИНТЕРФЕЙСА модуля (header-проход, `generateHeaderToFile`) — «публикация/загрузка»,
    /// а НЕ использование потребителем. Отличается от `forwardDeclOnly` тем, что НЕ снимается
    /// `BodyEmitInHeaderGuard` при эмиссии тела в заголовке. Гейт `@[cpp_std@]` типа ([target.facts-owner]) на этот
    /// проход НЕ срабатывает: ре-экспорт c++20-типа (`\std();`) не должен отвергать программу.
    bool interfaceEmit = false;
};

/// Факты объявлений: identity объявления (`DeclId`, [identity.declaration-determinism]) → значение/индекс по тексту.
/// Адресная идентичность узлов не используется: `DeclId` переживает клонирование AST→HIR.
struct DeclFacts {
    /// Объявления, чьи ОПРЕДЕЛЕНИЯ заголовок модуля уже опубликовал: `.cppt` их не повторяет
    /// (иначе redefinition). Заполняется оркестратором на единицу `.cppt` (`configureModuleUnit`).
    std::set<DeclId> publishedByHeader;
    /// Всё, что заголовок ОБЪЯВЛЯЕТ (включая прототипы без тела): инвариант для проверки
    /// «тело обязано быть в заголовке, но ссылается на непубликуемую сущность». Заполняется
    /// только на проходе заголовка; с `publishedByHeader` не смешивается (разные наборы и фазы).
    /// ВСЕ объявления, эмитированные в заголовок (включая прототипы). На проходе заголовка —
    /// инвариант проверки тела; на проходе `.cppt` — запрет повторной эмиссии default-аксессоров.
    std::set<DeclId> declaredByHeader;
    std::map<DeclId, StackCheckGuard> stackCheck;
    std::map<DeclId, std::string> functionNames;
    /// C++-область default-аксессора функции по `DeclId` (namespace-префикс, где аксессор
    /// определяется; пусто — глобальная область). Записывается при эмиссии объявления тем же
    /// владельцем, что и C++-имя ([fact.owner]): кодоген не разбирает `::` на сайте вызова.
    std::map<DeclId, std::string> functionScopes;
    /// Поиск по spelling, введённому пользователем (`--stack-check-functions`), — не identity
    /// объявления: второй кандидат с тем же текстом делает запись неоднозначной.
    /// Запись существует ТОЛЬКО ради раннего предупреждения; эмиссия печатает строку дословно
    /// (определение функции может быть в другой единице трансляции, [antipatterns.forbidden]).
    std::unordered_map<std::string, TextDeclarationIndex> userNamesByText;
    std::set<std::string> forwardFunctionDefaults;

    void registerStackCheck(const AstNodeBase& decl, StackCheckGuard guard);
    void registerFunctionName(const AstNodeBase& decl, std::string cppName, std::string_view trustText, std::string defaultScope = {});
    [[nodiscard]] const StackCheckGuard* findStackCheck(DeclId decl) const noexcept;
    /// C++-имя функции по `DeclId` (запроектировано при эмиссии объявления) — кодоген читает
    /// итоговое C++-имя без строкового дубля trust-имени на узле вызова.
    [[nodiscard]] std::string_view functionCppNameOf(DeclId decl) const noexcept;
    /// Область default-аксессора функции по `DeclId` (пусто — глобальная область).
    [[nodiscard]] std::string_view functionScopeOf(DeclId decl) const noexcept;
    [[nodiscard]] TextLookup lookupFunctionCppNameByText(std::string_view text) const;
    [[nodiscard]] bool isPublishedByHeader(const AstNodeBase* node) const;
    [[nodiscard]] bool isDeclaredByHeader(const AstNodeBase* node) const;
};

/// Накопители требований сгенерированного кода (инклуды/типы/линковка/POD-проверки).
/// Активные include/link namespace-области при эмиссии: `collectInclude`/`collectLinkLib`
/// добавляют директивы всех объемлющих областей к собственным атрибутам объявления.
/// Стек живёт на `EmissionAccumulators` (см. ScopeIntegrationGuard).
struct EmissionAccumulators {
    std::set<std::string> packageHeaders;
    std::set<std::string> requiredIncludes;
    /// Внешние (`@[include("...")@]`/namespace) заголовки пользователя: эмитятся ПОСЛЕ
    /// compiler/system-инклюдов, чтобы их макросы не ломали заголовки stdlib/стандартной библиотеки;
    /// затем macro-guard изолирует trust-идентификаторы.
    std::set<std::string> userIncludes;
    std::set<TypeId> usedTypes;
    std::vector<std::string> structPodAsserts;
    /// static_assert-проверки интерфейсных границ native-шаблонов (на инстанцирование).
    std::vector<std::string> nativeInterfaceAsserts;
    std::set<std::string> linkLibs;
    /// Активные C++-зависимости namespace-области (`@[include@]`/`@[link@]` перед `ns:: { ... }`).
    std::vector<std::string> scopeIncludes;
    std::vector<std::string> scopeLinkLibs;
};

/// Состояние единицы трансляции: entry-факты и режим однофайловой генерации.
struct UnitState {
    bool singleFileMode = false;
    std::string singleFileEntryName;
    std::string entryParams;
    bool sawEntry = false;
};

/// Временное связывание имени функции → C++-значение возврата при эмиссии пост-условий.
struct ResultBinding {
    std::string name;
    std::string cpp;
};

/// Кодоген получает ЕДИНЫЙ read-model порт прогона (`RunServices`, [layer.owner-transfer]/[session.facade-not-owner]) — тот же, что стадии
/// бэкенда; мутабельного `Context` кодоген НЕ видит. Псевдоним документирует назначение порта
/// у кодогена; определение — `session/run_services.hpp` (единственный источник, AGENTS §4).
using CodegenServices = RunServices;

/// Общий контекст кодогенерации: зависимости и именованные зоны mutable-состояния.
class CppEmitContext {
  public:
    explicit CppEmitContext(CodegenServices services, analysis::BehavioralModes behavioral = {},
                            const representation::RepresentationTable* representations = nullptr);

    /// Единственный sink вывода кодогена ([fact.owner] по имени): append в текущий артефакт прогона.
    void append(std::string_view text) { routeAppend(m_output.out, text); }
    /// Append в явно названный артефакт (заголовок/исходник модуля).
    void appendTo(MapperFile file, std::string_view text) { routeAppend(file, text); }

    /// Захват последующего вывода В ЦЕЛЕВОЙ файл `target` в буфер (остальные файлы, напр. временные
    /// для `renderExprToString`, не затрагиваются). Определение ВЛОЖЕННОГО типа строится в строку и
    /// вставляется в тело владельца. Парные `beginOutputCapture`/`endOutputCapture`.
    void beginOutputCapture(MapperFile target, std::string& sink) {
        m_captureTarget = target;
        m_captureSink = &sink;
    }
    void endOutputCapture() {
        m_captureSink = nullptr;
        m_captureTarget.reset();
    }

    /// Сбросить хвост вывода к метке `mark`, если после неё напечатаны только пробельные
    /// символы (пустая namespace-обёртка/«сиротский» отступ без объявлений).
    void discardWhitespaceOnly(MapperFile file, std::size_t mark);

    /// Направить последующие `append`(в `file`) в HOST-POSTLUDE-секцию выходного файла (эмитится
    /// ПОСЛЕ тела, после всех `namespace`). `nullopt` — обычный режим. Нужно для `std::formatter<T>` и
    /// out-of-line кода для типа, объявленного внутри `namespace` (специализация обязана быть глобальной).
    void setPostludeTarget(std::optional<MapperFile> file) { m_postludeTarget = file; }

    /// Резолв имён функций в C++-адреса (`reinterpret_cast<void*>(&c_name)`) для ограничения
    /// `m_stack_limit`. Неизвестное или неоднозначное имя — диагностика; возвращаются адреса
    /// только разрешённых функций (порядок сохраняется).
    std::vector<std::string> resolveStackCheckAddresses(const std::vector<std::string>& names);

    /// Декларативное требование стандарта `@[cpp_std("<min>"[, "<removed>"])@]` объявления.
    struct CppStdRequirement {
        CppStandard min;                    ///< минимальный стандарт (обязателен)
        std::optional<CppStandard> removed; ///< стандарт, в котором объявление deprecated/удалено (опционально)
    };
    /// Требование стандарта у объявления (`nullopt` — атрибута нет).
    [[nodiscard]] std::optional<CppStdRequirement> declaredCppStdOf(const AstNodeAttr& node) const;
    /// C++-имя сущности (единая точка для значений/функций). Модуль в имя не входит.
    [[nodiscard]] std::string cppName(std::string_view trustName, CppEntityKind kind) const;

    /// Модуль-уникальный суффикс C++-имени ВНУТРЕННЕГО (file-private) символа: `$$<enc>`
    /// (разделитель `$` коллизионно-безопасен — не встречается ни в имени, ни в `<enc>`).
    /// Заменяет механизм anonymous namespace: одноимённые file-private символы разных модулей не
    /// сливаются при агрегации модулей пакета в один TU. Пусто — модуль невалиден/имя пустое.
    [[nodiscard]] std::string internalNameSuffix(ModuleIndex module) const;

    /// То же для PROTECTED (`_::`) module-level символа: `$<enc>` (один `$`; private — `$$<enc>`).
    [[nodiscard]] std::string internalProtectedNameSuffix(ModuleIndex module) const;

    /// C++-имя свободного оператора: `<ns>::operator<sym>` (модуль в имя не входит).
    [[nodiscard]] std::string operatorCppName(std::string_view symbol, std::string_view trustNamespacePath) const;

    /// C++-имя именованной реализации оператора — его dunder-идентичность (`_add_`→`_add_`;
    /// изоляция — `namespace trust`). Единственный источник этого факта — целевой кодек (`target`, [target.facts-owner]/[fact.owner]).
    [[nodiscard]] std::string operatorImplName(std::string_view functionName) const;

    /// C++-глиф оператора для инфиксной эмиссии (целевой кодек; `//`/`//=` → пусто). Второй
    /// таблицы trust-глиф→C++-глиф в кодогене нет ([fact.owner]/[target.facts-owner]).
    [[nodiscard]] std::string_view operatorCppGlyph(std::string_view symbol) const;

    /// Порт целевых C++-фактов типа: карта фактов (`target`) + языковые предикаты адресации `types`.
    [[nodiscard]] TypeCppFactsView cppFactsView() const;

    /// C/C++-имя нативной привязки объявления — ЧТЕНИЕ у владельца (`target::DeclCppFacts`, [fact.owner]/[layer.owner-transfer]),
    /// без локальной копии. Пусто — привязки нет (объявление не нативное/не экспортное).
    [[nodiscard]] std::string_view nativeCppNameOf(const AstNodeBase* decl) const noexcept;

    /// Представление слота значения (владелец факта — стадия `Optimize`, [backend.no-reanalysis]). `nullopt` — факта нет,
    /// кодоген выводит C++-тип из языкового типа слота. Специализированный слот базовой записи не
    /// имеет: его представление читается из активной единицы по ПОЗИЦИИ (`representationOfParameter`).
    [[nodiscard]] std::optional<TypeId> representationOf(const AstNodeBase* slot) const {
        return m_representations != nullptr ? m_representations->representationOf(slot) : std::nullopt;
    }

    /// Представление параметра в АКТИВНОЙ единице специализации — только при эмиссии ИМЕННО её
    /// объявления (иначе единица внешней функции не применялась бы к лямбде/вложенному объявлению).
    /// `nullopt` — позиция не входит в единицу (читать базовое `representationOf`).
    [[nodiscard]] std::optional<TypeId> representationOfParameter(const FuncDecl& decl, std::size_t position) const {
        if (m_activeUnit == nullptr || m_activeUnitDecl != &decl) {
            return std::nullopt;
        }
        const TypeId* representation = m_activeUnit->representationOf(position);
        return representation != nullptr ? std::optional<TypeId>(*representation) : std::nullopt;
    }

    /// Единица специализации, выбранная САЙТОМ вызова (вхождение, [fact.no-ordinal-coupling]): из неё читается представление
    /// параметра для аргумента этой позиции. `nullptr` — сайт не специализируется (T1/T2: базовые
    /// записи) либо функция не специализирована.
    [[nodiscard]] const representation::SpecializationUnit* specializationUnitOf(const CallExpr& call) const noexcept {
        return m_representations != nullptr ? m_representations->specializationUnitOf(call) : nullptr;
    }

    /// Единицы специализации объявления (порядок вставки — порядок эмиссии, [determinism.reproducibility]).
    [[nodiscard]] const std::vector<representation::SpecializationUnit>* specializationsOf(const AstNodeBase* decl) const noexcept {
        return m_representations != nullptr ? m_representations->specializationsOf(decl) : nullptr;
    }

    CodegenServices m_services;

    /// Заголовок ПАКЕТА модуля (program — `<stem>.hppt`, stdlib — `stdlib.hppt`): сайт импорта
    /// включает заголовок ТОЛЬКО кросс-пакетный; внутри пакета — без `#include` (один TU на пакет).
    /// Пусто — не задан (unit-кодоген без импортов); сайт импорта тогда FAULT (нет второго режима).
    std::function<std::string(ModuleIndex)> packageHeaderOf;

    /// Факт представления значений (владелец — стадия `Optimize`, [backend.no-reanalysis]): `nullptr` — кодоген
    /// использует языковой тип слота. Читается через `representationOf`, не пересчитывается.
    const representation::RepresentationTable* m_representations = nullptr;

    /// Текущая единица специализации при эмиссии объявления (`nullptr` — обычная эмиссия).
    const representation::SpecializationUnit* m_activeUnit = nullptr;
    /// Объявление, к которому относится `m_activeUnit` (единица — факт ФУНКЦИИ, не вложенного узла).
    const FuncDecl* m_activeUnitDecl = nullptr;
    /// Уже эмитированные closure-классы generic-лямбд (ключ — `DeclId`): один класс на лямбду.
    std::unordered_set<uint64_t> emittedGenericLambdas;

    /// Поведенческие режимы кодогена — ДАННЫЕ, разрешённые владельцем флагов (`transpiler`,
    /// `codegenModes`) один раз за прогон. Кодоген НЕ читает `diag::Options`/`FlagKind` ([backend.no-reanalysis]).
    analysis::BehavioralModes m_behavioral;

    OutputState m_output;
    EmitModeState m_mode;

    DeclFacts m_declFacts;
    UnitState m_unit;
    ResultBinding m_result;

    EmissionAccumulators m_accumulators;

    /// Активные имена типовых параметров шаблон-класса (стек времени эмиссии).
    std::vector<std::string> m_activeTemplateParams;

  private:
    /// Единый маршрутизатор вывода: в постлюд-секцию, если она нацелена на `file`, иначе — в тело.
    void routeAppend(MapperFile file, std::string_view text) {
        if (m_captureSink != nullptr && m_captureTarget.has_value() && *m_captureTarget == file) {
            m_captureSink->append(text);
            return;
        }
        if (m_postludeTarget.has_value() && *m_postludeTarget == file) {
            m_services.source().outputPostlude(file, text);
        } else {
            m_services.source().outputAppend(file, text);
        }
    }
    std::optional<MapperFile> m_postludeTarget;
    /// Активный буфер захвата вывода (`beginOutputCapture`); `nullptr` — обычный режим.
    std::string* m_captureSink = nullptr;
    /// Файл-цель захвата: перехватывается вывод ТОЛЬКО в него (временные файлы не затрагиваются).
    std::optional<MapperFile> m_captureTarget;
};

/// RAII-обёртка активных include/link namespace-области: на входе в `ScopeBlock` с `@[include@]`/
/// `@[link@]` директивы кладутся в стек эмиссии, на выходе — снимаются (ранние return не оставляют
/// мусор). Собирает `ScopeBlock` как единственного владельца факта (NamespaceScope — семантика).
class ScopeIntegrationGuard {
  public:
    ScopeIntegrationGuard(CppEmitContext& ectx, const ScopeBlock& scope);
    ~ScopeIntegrationGuard();
    ScopeIntegrationGuard(const ScopeIntegrationGuard&) = delete;
    ScopeIntegrationGuard& operator=(const ScopeIntegrationGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    std::size_t m_includeMark = 0;
    std::size_t m_linkMark = 0;
};

/// Скоуп эмиссии одной единицы специализации: представление параметров читается из её ключа.
class ActiveSpecializationGuard {
  public:
    ActiveSpecializationGuard(CppEmitContext& ectx, const FuncDecl& decl, const representation::SpecializationUnit* unit)
    : m_ectx(ectx)
    , m_savedUnit(ectx.m_activeUnit)
    , m_savedDecl(ectx.m_activeUnitDecl) {
        m_ectx.m_activeUnit = unit;
        m_ectx.m_activeUnitDecl = &decl;
    }
    ~ActiveSpecializationGuard() {
        m_ectx.m_activeUnit = m_savedUnit;
        m_ectx.m_activeUnitDecl = m_savedDecl;
    }
    ActiveSpecializationGuard(const ActiveSpecializationGuard&) = delete;
    ActiveSpecializationGuard& operator=(const ActiveSpecializationGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    const representation::SpecializationUnit* m_savedUnit;
    const FuncDecl* m_savedDecl;
};

} // namespace trust
