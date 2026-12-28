#pragma once

#include "ast/token_base.hpp"
#include "ast/call_resolution.hpp"
#include "ast/slots/slot_engine.hpp"
#include "ast/binary_op.hpp"
#include "location/decl_id.hpp"
#include "location/module_index.hpp"
#include "ast/token.hpp"
#include "syntax/check_area.hpp"
#include "ast/ident_name.hpp"
#include "ast/token_type.hpp"
#include "diag/severity.hpp"
#include "ast/trust_prop.hpp"
#include "ast/nodes/contract_term.hpp"
#include "types/type_id.hpp"
#include "utils/error.hpp"
#include "utils/import_masks.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace trust {

struct ConvertServices;
class DeclCppFacts;
class DeclNodeIndex;

/// Ортогональные оси формы вызова (единственный факт формы на узле, [fact.owner]/[call.single-resolver]/[call.single-entity-and-axes]):
///   - `CallSyntax` — синтаксис ссылки на callee;
///   - `CallCalleeKind` — вид вызываемой сущности (именуемая функция/метод/статистический член,
///     оператор, конверсия, конструктор, агрегатная конструкция, callee-выражение).
/// Категория builtin-операции (intrinsic/runtime-символ) остаётся свойством записи `Callable`
/// (`builtinOpOf`), а не осью вызова ([call.single-entity-and-axes]).
enum class CallSyntax : std::uint8_t {
    kDirect,           ///< `f(...)`, `T(...)`, `V.A(...)`, неявный вызов метода в теле типа
    kDot,              ///< `x.f(...)`
    kExplicitInstance, ///< `X::m(x, args)`
    kQualifiedStatic,  ///< `X::m(args)` (статический член)
    kExplicitTemplate, ///< `:f<:T>(...args)`: вызов функции с явными типовыми аргументами
};

enum class CallCalleeKind : std::uint8_t {
    kFunction,    ///< именуемая callable-сущность: свободная функция, метод, статический член
    kOperator,    ///< объявленный оператор (member или free — по `methodOwner`)
    kConversion,  ///< объявленная конверсия (`:T(x)`, `!x` → `Bool()`)
    kConstructor, ///< объявленный/синтетический конструктор (включая альтернативу `:Variant`)
    kAggregate,   ///< агрегатная конструкция без callable (`callee` невалиден)
    kIndirect,    ///< callee-выражение: call-operator (callee валиден) либо косвенный (callee невалиден)
};

/// Две ортогональные оси формы вызова — единая запись на кандидате/альтернативе/выборе ([fact.no-ordinal-coupling]).
struct CallAxes {
    CallSyntax syntax{CallSyntax::kDirect};
    CallCalleeKind calleeKind{CallCalleeKind::kFunction};

    [[nodiscard]] bool operator==(const CallAxes&) const noexcept = default;
};

/// Фабрики ортогональных осей формы вызова ([call.single-entity-and-axes]): именованные комбинации вместо ручных литералов.
[[nodiscard]] constexpr CallAxes directFunctionAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kFunction};
}
[[nodiscard]] constexpr CallAxes dotFunctionAxes() noexcept {
    return {CallSyntax::kDot, CallCalleeKind::kFunction};
}
[[nodiscard]] constexpr CallAxes explicitInstanceAxes() noexcept {
    return {CallSyntax::kExplicitInstance, CallCalleeKind::kFunction};
}
[[nodiscard]] constexpr CallAxes qualifiedStaticAxes() noexcept {
    return {CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction};
}
[[nodiscard]] constexpr CallAxes explicitTemplateAxes() noexcept {
    return {CallSyntax::kExplicitTemplate, CallCalleeKind::kFunction};
}
[[nodiscard]] constexpr CallAxes operatorCallAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kOperator};
}
[[nodiscard]] constexpr CallAxes conversionCallAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kConversion};
}
[[nodiscard]] constexpr CallAxes constructorCallAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kConstructor};
}
[[nodiscard]] constexpr CallAxes aggregateCallAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kAggregate};
}
[[nodiscard]] constexpr CallAxes indirectCallAxes() noexcept {
    return {CallSyntax::kDirect, CallCalleeKind::kIndirect};
}

/// Допустимая комбинация осей ([call.single-entity-and-axes]): не-именуемые формы (оператор/конверсия/конструктор/агрегат/
/// значение) существуют только в прямой синтаксической форме; `kFunction` допускает все syntax.
[[nodiscard]] constexpr bool isValidCallAxes(const CallAxes& axes) noexcept {
    return axes.calleeKind == CallCalleeKind::kFunction || axes.syntax == CallSyntax::kDirect;
}

[[nodiscard]] inline bool isOperatorCall(const CallAxes& axes) noexcept {
    return axes.calleeKind == CallCalleeKind::kOperator;
}

/// Вызов через значение (call-operator при валидном callee либо косвенный при невалидном):
/// кодоген печатает callee-выражение.
[[nodiscard]] inline bool isValueCalleeCall(const CallAxes& axes) noexcept {
    return axes.calleeKind == CallCalleeKind::kIndirect;
}

/// Объявленная конверсия (`:T(x)` / `!x` → `Bool()`): вызов члена-конверсии по его `DeclId`.
[[nodiscard]] inline bool isMemberConversionCall(const CallAxes& axes) noexcept {
    return axes.calleeKind == CallCalleeKind::kConversion;
}

/// Агрегатная инициализация типа без объявленного конструктора.
[[nodiscard]] inline bool isAggregateInitCall(const CallAxes& axes) noexcept {
    return axes.calleeKind == CallCalleeKind::kAggregate;
}

[[nodiscard]] inline bool isExplicitTemplateCall(const CallAxes& axes) noexcept {
    return axes.syntax == CallSyntax::kExplicitTemplate;
}

[[nodiscard]] inline bool isExplicitInstanceCall(const CallAxes& axes) noexcept {
    return axes.syntax == CallSyntax::kExplicitInstance;
}

[[nodiscard]] inline bool isQualifiedStaticCall(const CallAxes& axes) noexcept {
    return axes.syntax == CallSyntax::kQualifiedStatic;
}

/// Type-scope расширение через `.`: синтаксис точки, получатель-слот (не member: `methodOwner` пуст).
[[nodiscard]] inline bool isFreeExtensionCall(const CallAxes& axes, TypeId methodOwner) noexcept {
    return axes.syntax == CallSyntax::kDot && axes.calleeKind == CallCalleeKind::kFunction && methodOwner == INVALID_TYPE_ID;
}

/// ЕДИНЫЙ результат выбора вызова ([call.single-resolver]/[call.single-entity-and-axes]) на узле вызова: выбранная сущность (`CallableId`=`DeclId`),
/// эффективная сигнатура, владелец метода и ортогональные оси формы вызова.
/// Данные ЗАКРЫТЫ (как приватные члены `CallExpr` в Clang): чтение — только аксессоры, запись —
/// писательский API (`makeCallSelection`/`applyCallSelection`, [fact.owner]).
class CallSelection {
  public:
    CallSelection() = default;

    [[nodiscard]] DeclId callee() const noexcept { return m_callee; }
    [[nodiscard]] TypeId effectiveSignature() const noexcept { return m_effectiveSignature; }
    /// Тип-владелец объявления метода (`MethodRef::owner`); INVALID — не метод/владелец не определён.
    [[nodiscard]] TypeId methodOwner() const noexcept { return m_methodOwner; }
    [[nodiscard]] CallAxes axes() const noexcept { return m_axes; }

  private:
    friend CallSelection makeCallSelection(DeclId callee, TypeId effectiveSignature, CallAxes axes, TypeId methodOwner);
    friend constexpr CallSelection rawCallSelection(DeclId callee, TypeId effectiveSignature, CallAxes axes, TypeId methodOwner) noexcept;
    friend constexpr CallSelection aggregateCallSelection() noexcept;
    friend constexpr CallSelection indirectCallSelection() noexcept;

    constexpr CallSelection(DeclId callee, TypeId effectiveSignature, TypeId methodOwner, CallAxes axes) noexcept
    : m_callee(callee)
    , m_effectiveSignature(effectiveSignature)
    , m_methodOwner(methodOwner)
    , m_axes(axes) {}

    DeclId m_callee{};
    TypeId m_effectiveSignature{INVALID_TYPE_ID};
    TypeId m_methodOwner{INVALID_TYPE_ID};
    CallAxes m_axes = directFunctionAxes();
};

[[nodiscard]] inline bool isFreeExtensionCall(const CallSelection& selection) noexcept {
    return isFreeExtensionCall(selection.axes(), selection.methodOwner());
}

/// Неявный вызов метода своего типа в теле типа (`m(args)`): синтаксис direct, получатель —
/// член типа (`methodOwner` задан).
[[nodiscard]] inline bool isImplicitMemberCall(const CallSelection& selection) noexcept {
    return selection.axes().syntax == CallSyntax::kDirect && selection.methodOwner() != INVALID_TYPE_ID;
}

/// Оператор-член (получатель неявный: `methodOwner` задан) vs свободный оператор-функция.
[[nodiscard]] inline bool isMemberOperatorCall(const CallSelection& selection) noexcept {
    return isOperatorCall(selection.axes()) && selection.methodOwner() != INVALID_TYPE_ID;
}

[[nodiscard]] inline bool isFreeOperatorCall(const CallSelection& selection) noexcept {
    return isOperatorCall(selection.axes()) && selection.methodOwner() == INVALID_TYPE_ID;
}

/// ЕДИНЫЙ писатель факта выбора вызова (значение `CallSelection`, [fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]):
/// оси формы, идентичность и сигнатура пишутся вместе; валидность `DeclId` — инвариант писателя.
[[nodiscard]] inline CallSelection makeCallSelection(DeclId callee, TypeId effectiveSignature, CallAxes axes, TypeId methodOwner = INVALID_TYPE_ID) {
    EXPECT(callee.isValid() && "makeCallSelection: chosen callable has no DeclId ([call.single-entity-and-axes])");
    return CallSelection{callee, effectiveSignature, methodOwner, axes};
}

/// Низкоуровневый конструктор НАМЕРЕННО НЕВАЛИДНЫХ состояний выбора: нужен контрольным
/// проверкам верификатора типизированной AST (они обязаны отвергать такие состояния).
/// Вне контрольных проверок не используется: писательский API семантики — `makeCallSelection`/
/// `applyCallSelection` (валидность `DeclId` — инвариант писателя, [call.single-entity-and-axes]).
[[nodiscard]] constexpr CallSelection rawCallSelection(DeclId callee, TypeId effectiveSignature, CallAxes axes, TypeId methodOwner = INVALID_TYPE_ID) noexcept {
    return CallSelection{callee, effectiveSignature, methodOwner, axes};
}

/// Агрегатная конструкция без callable ([call.single-entity-and-axes]: `kAggregate`, `callee` невалиден).
[[nodiscard]] constexpr CallSelection aggregateCallSelection() noexcept {
    return CallSelection{DeclId{}, INVALID_TYPE_ID, INVALID_TYPE_ID, aggregateCallAxes()};
}

/// Вызов через значение без объявленного call-operator'а ([call.single-entity-and-axes]: `kIndirect`, `callee` невалиден).
[[nodiscard]] constexpr CallSelection indirectCallSelection() noexcept {
    return CallSelection{DeclId{}, INVALID_TYPE_ID, INVALID_TYPE_ID, indirectCallAxes()};
}

/// ЕДИНЫЙ писатель факта выбора вызова на узле ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): оси формы, идентичность, сигнатура и
/// владелец метода пишутся вместе; валидность `DeclId` — инвариант писателя.
template <typename Node>
inline void applyCallSelection(Node& node, DeclId callee, TypeId effectiveSignature, CallAxes axes, TypeId methodOwner = INVALID_TYPE_ID) {
    node.selection = makeCallSelection(callee, effectiveSignature, axes, methodOwner);
}

/// Агрегатная конструкция без callable ([call.single-entity-and-axes]: `kAggregate`, `callee` невалиден).
template <typename Node>
inline void applyAggregateSelection(Node& node) {
    node.selection = aggregateCallSelection();
}

/// Вызов через значение без объявленного call-operator'а ([call.single-entity-and-axes]: `kIndirect`, `callee` невалиден).
template <typename Node>
inline void applyIndirectSelection(Node& node) {
    node.selection = indirectCallSelection();
}

/// Форма логического приведения операнда унарного `!` (семантика — единственный писатель, кодоген
/// только читает). `!x` = инверсия логического значения `x`; `!!x` — само логическое значение (Bool).
enum class LogicalConversion : std::uint8_t {
    None,           ///< узел не является `!` (или операнд не разрешён)
    Identity,       ///< операнд уже `Bool` — `!x`
    NotZero,        ///< число/символ → `x != 0` (C++ built-in `!x`)
    NonEmpty,       ///< строка → непустота (`!x.empty()`)
    HasValue,       ///< `Optional` → наличие значения (`!x.has_value()`)
    RuntimeAny,     ///< `:Any` → runtime `trust::anyToBool(x)`
    UserConversion, ///< пользовательский тип → объявленная конверсия `Bool()`
};

class Literal : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_Literal)
    using WithText<AstNodeAttr>::WithText;
    Literal() = default;

    /// Класс литерала: IntLiteral | FloatLiteral | StrChar ("…", байтовая) | StrChar8/16/32 (u8/u/U) |
    /// StrWChar (L"…", широкая) | StrTChar ('…', выбираемое семейство TChar).
    /// Семейство строки задаётся Kind (вариант выбирается Kind), поле-флаг не нужен.

    /// Тип литерала (QualType), вычисленный семантикой (NameResolutionPass::typeExpr → единый
    /// решатель annotatedLiteralType / literalType) и кешированный на узле, чтобы транспилятор
    /// (литерал словаря → Any{kind, значение}) не пересчитывал тип и не дублировал логику
    /// диапазонов литералов. Из identity получается kind (getTypeKind) и C++-имя (TypeSystem).
    /// Invalid QualType - тип не выведен.
    QualType typeState{};

    /// Элемент-символ, в который литерал коэрцирован в месте использования (`c : Char := " "`);
    /// INVALID — литерал остаётся строкой (по умолчанию). Единственный владелец решения «печатать
    /// литерал символьным C++-литералом своей семьи»: семантика пишет, кодоген читает.
    TypeId convertedCharType{INVALID_TYPE_ID};

    /// Символическое происхождение целочисленного значения (рефлексия `value_of` по перечислителю
    /// enum): `enumValueOrigin` — тип enum, `enumValueOriginMember` — имя члена. Кодоген печатает
    /// `<Enum>::<MEMBER>.value` (число с символьным именем члена) для целочисленного типа значений.
    /// INVALID/пусто — обычный литерал (пишет только reflect_expander).
    TypeId enumValueOrigin{INVALID_TYPE_ID};
    std::string enumValueOriginMember;

    /// Постфиксная аннотация типа литерала `literal :Type` (напр. `0 :Bool`, `5 :Rational`,
    /// `5 :BigInteger`, `256 :Int16`). Переносится из term->m_type (грамматика
    /// `digits_literal type_item`) в term_to_ast; семантика задаёт литералу аннотированный
    /// тип (статическая типизация литералов). nullptr - аннотации нет.
    AstNodePtr typeAnnotation = nullptr;

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// ArgRefExpr - синтаксическая ссылка на системный/позиционный аргумент `$N`.
/// `$0` НЕ классифицируется лексером/парсером: роль (`self` метода, другой контекст
/// main/static и т.п.) определяет семантика. Текст — исходное `$N`; `argIndex` — N.
/// kind = ArgRefExpr.
class ArgRefExpr : public WithText<AstNodeAttr> {
  public:
    using WithText<AstNodeAttr>::WithText;
    ArgRefExpr() = default;
    ArgRefExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx);

    uint32_t argIndex = 0; ///< Номер аргумента (N в `$N`)
    QualType resultType{}; ///< Тип значения (материализует семантика)
};

/// SelfExpr - текущий объект `$0` (приёмник метода): лист-значение без детей.
/// Синтаксис НЕ создаёт SelfExpr: узел синтезирует семантика после разрешения роли `$0`;
/// кодоген эмитит приёмник `(*this)`.
/// kind = SelfExpr.
class SelfExpr : public WithText<AstNodeAttr> {
  public:
    using WithText<AstNodeAttr>::WithText;
    SelfExpr() = default;

    QualType resultType{}; ///< Разрешённый тип приёмника (ставит семантика)
};

/// ContextMacro - контекстный макрос (@_NAMESPACE_, @::, @_FUNCTION_, @_FUNCSIG_,
/// @_FUNCDNAME_). Лист: хранит только text() - имя макроса, с возможными ведущими
/// маркерами стрингификации (@#/@#'/@#"), которых может быть несколько (см. семантику
/// контекст-макросов). kind = ContextMacro.
/// Раскрывается анализатором (заменяется на Literal(StrChar) или имя), поэтому
/// транспилятор НЕ обрабатывает такие узлы.
class ContextMacro : public WithText<AstNodeAttr> {
  public:
    using WithText<AstNodeAttr>::WithText;
    ContextMacro() = default;

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// CheckAreaStmt - встроенный контекст-маркер `@_CHECK_AREA_(<area> [, <behavior>]
/// [, <attr>...])`, встречающийся в теле макроса (на сайте раскрытия). Лист-маркер:
/// НЕ генерирует код; проверяется анализатором (NameResolutionPass) по текущей области,
/// выводимой из единого скоуп-стека (создатели скоупов), и затем УДАЛЯЕТСЯ
/// (заменяется пустым узлом). kind = CheckAreaStmt.
/// area - требуемая область; behavior - переопределение severity (empty/\"default\" ->
/// брать из -W<опции>); requiredAttrs - имена атрибутов, которыми должна обладать текущая область.
class CheckAreaStmt : public WithText<AstNodeAttr> {
  public:
    using WithText<AstNodeAttr>::WithText;
    CheckAreaStmt() = default;

    /// Требуемая область применения (первый аргумент макроса); nullopt - не задана.
    std::optional<AreaKind> area;
    /// Переопределение severity (второй аргумент). nullopt (Default) - дефолт из -W-опции
    /// (semantic::DiagId::CheckArea). Значение Severity (вкл. Severity::Ignore) - явный override:
    /// напр. Severity::Error ужесточает, Severity::Ignore подавляет независимо от -W.
    std::optional<Severity> behavior;
    // Требуемые атрибуты текущей области НЕ хранятся отдельным полем: они кладутся в собственный
    // список атрибутов узла (AstNodeAttr::addAttr / attrs()) - AttrId уже известны на момент
    // анализа (AttrPool). Семантика читает required-список как st->attrs() узла-маркера.

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// Режим встроенного системного макроса отладочного вывода (DebugStmt).
enum class DebugMode {
    Filter, ///< @_DEBUG_(<masks>) / @_DEBUG_() - установить (пустой => сбросить) фильтр вывода
    Scope,  ///< @_DEBUG_SCOPE_(<keywords> [, <spec>]) - дамп состояния скоупа анализатора
};

/// DebugStmt - встроенный системный маркер отладочного вывода (УРОВЕНЬ 1): `@_DEBUG_` /
/// `@_DEBUG_SCOPE_`. Лист-маркер: НЕ генерирует код; анализатор применяет эффект
/// (устанавливает фильтр / печатает дамп скоупа) и УДАЛЯЕТ узел. kind = DebugStmt.
/// args: Filter - 0/1 элемент (маски); Scope - [keywords] или [keywords, spec].
class DebugStmt : public WithText<AstNodeAttr> {
  public:
    using WithText<AstNodeAttr>::WithText;
    DebugStmt() = default;

    DebugMode mode = DebugMode::Filter;
    /// Аргументы макроса (маски/опции) - интернированные view в пул строк компиляции:
    /// копий текста в узле нет (см. conversion в term_to_ast.cpp).
    std::vector<std::string_view> args;

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// Binary - бинарная операция, member access или array access.
/// kind = TypeDecl | NameDecl | AssignOp | MathOp | BitwiseOp | CompareOp |
///        LogicalOp | MemberAccess | ArrayAccess | IncDecOp.
/// IncDecOp (`++`/`--`) унарный: операнд в m_left (постфикс) ИЛИ m_right (префикс);
/// конкретика в m_op (PreIncrement/PostIncrement/PreDecrement/PostDecrement).
/// Текст НЕ хранится: глиф оператора материализован в `m_op` (единственный источник для
/// потребителей: семантика/кодоген/дамп; для диагностики - `binaryOpSpelling(m_op)`).
/// Результат проверки типа для оператора (`~`/`~~`/`~~~`/`<~`/`<~~`): ОДИН факт сайта.
/// `kFolded` — статический ответ в `value`; `kRuntimeNominal` — рантайм-проверка `~`
/// (`pattern` — TypeId образца); `kUnclassified` — семантика не классифицировала (внутренняя ошибка).
enum class TypeCheckKind : std::uint8_t {
    kUnclassified = 0,
    kFolded = 1,
    kRuntimeNominal = 2,
    kRuntimeInterface = 3,
    kRuntimeName = 4,
};

/// Runtime-стратегия номинальной проверки. Ровно один режим на сайт; кодоген не выводит его
/// повторно из группы типа/вида операнда.
enum class NominalRuntimeMode : std::uint8_t {
    kNone = 0,
    kDynamicCast,        ///< нестёртое полиморфное/native значение: `trust::typeMatches<T>`
    kDynamicPtr,         ///< нестёртый `ptr<Base>`: `trust::pointerTypeMatches<T>(ptr)` (null-safe `dynamic_cast`)
    kDynamicShared,      ///< нестёртый `shared<Base>`: `std::dynamic_pointer_cast<T>(value) != nullptr`
    kAnyExact,           ///< `:Any` + цель без подтипов: `trust::anyTypeMatches<T>`
    kAnyDescriptor,      ///< `:Any` + номинальная цель: `trust::nominalMatches(value, TypeId)`
    kAnyPresent,         ///< цель `:Any`: проверка наличия значения
    kVariantAlternative, ///< набор-значение: проверка АЛЬТЕРНАТИВЫ (индекс) без RTTI `std::holds_alternative<T>`
    kVariantMemberIndex, ///< значение-вариант `:Variant`: сравнение ИНДЕКСА активной альтернативы `value.index() == I`
};

struct TypeCheckPlan {
    TypeCheckKind kind{TypeCheckKind::kUnclassified};
    NominalRuntimeMode nominal{NominalRuntimeMode::kNone}; ///< стратегия (kRuntimeNominal)
    bool value{false};                                     ///< статический ответ (kFolded)
    bool strict{false};                                    ///< строгая интерфейсная форма (kRuntimeInterface/kRuntimeName)
    bool interface{false};                                 ///< `kRuntimeName`: интерфейсная семья (иначе номинал)
    TypeId pattern{INVALID_TYPE_ID};                       ///< канонический образец рантайм-проверки
    bool patternConst{false};                              ///< образец с pointee-const (`shared<const T>`: шаблон даункаста `const T`)
    int64_t variantIndex{-1};                              ///< kVariantMemberIndex: индекс альтернативы значения-варианта

    [[nodiscard]] constexpr bool isClassified() const noexcept { return kind != TypeCheckKind::kUnclassified; }

    [[nodiscard]] static constexpr TypeCheckPlan folded(bool result) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kFolded;
        p.value = result;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominal(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kDynamicCast;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalPtr(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kDynamicPtr;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalShared(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kDynamicShared;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalAnyExact(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kAnyExact;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalAnyDescriptor(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kAnyDescriptor;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalAnyPresent(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kAnyPresent;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalVariantAlternative(TypeId target) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kVariantAlternative;
        p.pattern = target;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeNominalVariantMemberIndex(int64_t index) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeNominal;
        p.nominal = NominalRuntimeMode::kVariantMemberIndex;
        p.variantIndex = index;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeInterface(TypeId target, bool strict) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeInterface;
        p.pattern = target;
        p.strict = strict;
        return p;
    }
    [[nodiscard]] static constexpr TypeCheckPlan runtimeName(bool interface, bool strict) noexcept {
        TypeCheckPlan p;
        p.kind = TypeCheckKind::kRuntimeName;
        p.interface = interface;
        p.strict = strict;
        return p;
    }
};

class Binary : public AstNodeAttr {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_Binary)
    Binary() = default;

    /// Терм-конструктор: `m_op` заполняется из глифа term (конструктор требует валидный Term).
    /// При `ctx != nullptr` сам строит детей: m_left = TermToAstConverter(term->m_left),
    /// m_right = TermToAstConverter(term->m_right). Объявлен здесь, определён в ast_expr.cpp.
    Binary(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);

    /// Manual-конструктор с детьми (без TermPtr; range() вернёт invalid range).
    Binary(ParserToken::Kind k, AstNodePtr left, AstNodePtr right)
    : AstNodeAttr(k)
    , m_left(std::move(left))
    , m_right(std::move(right)) {}

    explicit Binary(ParserToken::Kind k)
    : AstNodeAttr(k) {}

    /// true для TypeDecl, построенного из `Name = <class_def>` (TermID::TYPE_DEFINE):
    /// определение ранее объявленного типа, а не создание нового (`::=`).
    [[nodiscard]] bool isTypeDefine() const noexcept { return m_isTypeDefine; }

    bool m_isTypeDefine = false; ///< cached TermID::TYPE_DEFINE (Term освобождается)

    /// true для TypeDecl, построенного из `::-` (TermID::ALIAS_TYPE): ВТОРОЕ имя существующего
    /// типа (тот же TypeId). Семантика различает создание (`::=`), определение (`=`) и алиас.
    [[nodiscard]] bool isTypeAlias() const noexcept { return m_isTypeAlias; }

    bool m_isTypeAlias = false; ///< cached TermID::ALIAS_TYPE (Term освобождается)

    /// Идентичность объявления-обёртки `TypeDecl` ([identity.declaration-determinism]): `TypeDecl` без объявления-ребёнка
    /// (alias/`::= <RHS без тела>`) — это само объявление, id живёт на обёртке. Для типа с телом
    /// (`:Class{...}`) id остаётся у `ClassDecl`/`RecordDecl` (одна идентичность на объявление).
    /// Назначает и пишет только `assignDeclarationIds` (владелец, [identity.declaration-determinism]); читается через `declId()`.
    [[nodiscard]] DeclId declId() const noexcept { return m_declId; }

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_left;
    AstNodePtr m_right;

    /// Индексы `a[i,j,...]` (INDEX-терм с m_args). Для обычного Binary пусто; для
    /// ArrayAccess по тензору хранит ВСЕ индексы (m_right дублирует первый для совместимости).
    std::vector<AstNodePtr> m_indices;

    /// Конкретный оператор узла (enum-opcode; аналог BinaryOperatorKind). Заполняется
    /// при Term->AST (Binary::Binary) из текста оператора (parseBinaryOp); None - вне
    /// покрытия (сравнение/логика/битовые). Потребители различают операцию только по m_op.
    BinaryOp m_op{BinaryOp::None};

    /// Семантические типы операндов и результата (заполняет NameResolutionPass::typeExpr;
    /// invalid QualType - не выведено). Используются транспилятором для тип-зависимой
    /// кодогенерации операторов (напр. извлечение значения из носителя Any).
    QualType lhsType{};
    QualType rhsType{};
    QualType resultType{};
    /// Общий тип операндов для any_cast: для арифметики = resultType; для Compare/Logical
    /// (результат Bool) - продвинутый тип конкретного операнда, если один из них `:Any`.
    QualType commonType{};
    /// Для MemberAccess/ArrayAccess по кортежу `t.name`/`t.0`: индекс элемента в TupleTypeData
    /// (резолвит семантика в resolveTupleAccess). -1 - не кортежный доступ (словарь/прочее).
    int64_t tupleIndex{-1};

    /// Узел декларации ТИПА (TypeDecl) для присваивания в переменную доверенного типа
    /// (`x = ...`, где `x :MyInt`). Ставит NameResolutionPass (typeBinaryResult, AssignOp) для
    /// isTrustedType-целей; условия типа читаются из него как `m_typeDecl->m_trust`. Не владеющая
    /// ссылка в AST модуля - переживает таблицу символов. nullptr - нет/нетрастовый/не-AssignOp.
    const AstNodeBase* m_typeDecl = nullptr;
    /// Оператор сравнения типов (`~`/`~~`/`~~~`/`<~`/`<~~`): результат проверки (статический или
    /// рантайм-план). Семантика — единственный писатель; кодоген только читает.
    TypeCheckPlan m_typeCheck;
    /// Динамический (`~>`/`~>?`) и точный (`~~>`/`~~>?`) каст: целевой тип и признак СТАТИЧЕСКОЙ
    /// элизии (исход доказуем — проверка не нужна; identity). Семантика — единственный писатель;
    /// кодоген только читает.
    TypeId m_castTarget{INVALID_TYPE_ID};
    bool m_castStatic{false};
    /// Каст требует РАНТАЙМ-проверки downcast-возможности по ссылочному источнику (`ptr`/ref):
    /// `~>` — подтип (`dynamic_cast`), `~~>` — ровно тип (`typeid`-identity). Результат сохраняет
    /// вид ссылки источника (`B*` для `ptr`). Отличает downcast от `:Any`-пути (источник стёрт).
    /// Семантика — единственный писатель; C++-примитив (`dynamic_cast`/`typeid`) по `m_op` выбирает кодоген.
    bool m_castDowncast{false};
    /// Решённый СЕМАНТИКОЙ признак контролируемой арифметики для -foverflow-check:
    /// `nullopt` — узел вне класса (сравнение/логика/битовые/swap/append, `isOverflowCheckableOp`
    /// == false); `true` — знаковая машинная арифметика (+,-,* и +=,-=,*=) над знаковыми
    /// машинными целыми, проверяемая на переполнение; `false` — арифметика контролируемого класса,
    /// но проверка не ставится (unsigned wrap, BigInteger/Rational, не-целые операнды).
    /// Кодоген признак только читает и комбинирует с поведенческим флагом -foverflow-check.
    std::optional<bool> m_overflowCheck;

    /// Форма логического приведения операнда унарного `!` (см. `LogicalConversion`). Ставит
    /// семантика (`typeLogicalNot`); кодоген (`emitBinaryOpRaw`) читает и печатает РОВНО эту форму.
    LogicalConversion m_logicalConversion{LogicalConversion::None};

    /// Выбранный СЕМАНТИКОЙ пользовательский оператор — единый факт выбора ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]):
    /// callee (`DeclId`), эффективная сигнатура и оси (`axes.calleeKind=kOperator`; member/free — по `methodOwner`).
    /// Форма не оператора (`kNormal`/пустой callee) — оператор на узле не выбирался.
    CallSelection selection;

    /// Аргументные факты разрешения оператора/индексации (`argumentCasts`, `boundArguments`, `templateArguments`)
    /// — единое хранилище ([fact.owner]/[call.single-entity-and-axes]); чтение — только через аксессоры `CallResolution`.
    CallResolution callResolution;

  private:
    friend void assignDeclarationIds(const std::vector<AstNodePtr>& roots, std::string_view moduleLogicalName, DeclCppFacts* declFacts,
                                     DeclNodeIndex* declIndex);

    DeclId m_declId{};
};

/// ЕДИНЫЙ предикат «единственный индекс — диапазон» (`a[i..j]`): срез Array/строка (view) / тензора.
/// Читают семантика и кодоген ([fact.owner]: одно решение — один предикат).
[[nodiscard]] inline bool isRangeIndexAccess(const Binary& n) {
    if (n.m_indices.size() > 1u) {
        return false;
    }
    const AstNodeBase* first = n.m_indices.empty() ? n.m_right.get() : n.m_indices.front().get();
    return first != nullptr && first->kind() == ParserToken::Kind::RangeExpr;
}

/// Классификация одного элемента РАСШИРЕННОГО тензорного индекса (`t[...]`).
enum class TensorIndexKind { Select, NewAxis, Keep };
struct TensorIndexSpec {
    TensorIndexKind kind = TensorIndexKind::Select;
    const AstNodeBase* value = nullptr; ///< Select: выражение индекса-целого; иначе nullptr
};

/// Индекс РАСШИРЕННЫЙ (содержит `...` или `:None` `_`), т.е. обслуживается `expandTensorIndex`, а не
/// поэлементным доступом/срезом. ЕДИНЫЙ предикат классификации (семантика + кодоген).
[[nodiscard]] inline bool isExtendedTensorIndex(const Binary& n) {
    for (const auto& p : n.m_indices) {
        const AstNodeBase* idx = p.get();
        if (idx == nullptr) {
            continue;
        }
        const auto k = idx->kind();
        if (k == ParserToken::Kind::Ellipsis || k == ParserToken::Kind::Filling || isNoneMarker(idx)) {
            return true;
        }
    }
    return false;
}

/// ЕДИНЫЙ разбор расширенного тензорного индекса (`...`/`:None`/целые) в плоский список осей для
/// известного ранга (общий для семантики и кодогена; [fact.owner]/[fact.single-derivation]). Возвращает true, если индекс
/// РАСШИРЕННЫЙ (содержит `...` или `_`). `...` раскрывается в `rank - <select>` осей Keep; `_`
/// (`:None`) вставляет новую ось; `nullptr`-узел пропускается. Не более одного `...`; при ошибке
/// заполняется `error` (текст причины). Не расширенный индекс → false (разбор не заполняется).
[[nodiscard]] inline bool expandTensorIndex(const Binary& n, std::size_t rank, std::vector<TensorIndexSpec>& out, std::string& error) {
    out.clear();
    error.clear();
    if (!isExtendedTensorIndex(n)) {
        return false;
    }
    std::vector<const AstNodeBase*> raw;
    for (const auto& p : n.m_indices) {
        raw.push_back(p.get());
    }
    if (raw.empty() && n.m_right) {
        raw.push_back(n.m_right.get());
    }
    bool hasEllipsis = false;
    std::size_t selectCount = 0;
    for (const AstNodeBase* idx : raw) {
        if (idx == nullptr) {
            continue;
        }
        const auto k = idx->kind();
        if (k == ParserToken::Kind::Ellipsis || k == ParserToken::Kind::Filling) {
            hasEllipsis = true;
            continue;
        }
        if (isNoneMarker(idx)) {
            continue;
        }
        ++selectCount;
    }
    if (selectCount > rank) {
        error = "too many indices for the tensor rank";
        return true;
    }
    const std::size_t ellipsisKeep = hasEllipsis ? rank - selectCount : 0;
    bool ellipsisSeen = false;
    for (const AstNodeBase* idx : raw) {
        if (idx == nullptr) {
            continue;
        }
        const auto k = idx->kind();
        if (k == ParserToken::Kind::Ellipsis || k == ParserToken::Kind::Filling) {
            if (ellipsisSeen) {
                error = "only one '...' is allowed in a tensor index";
                return true;
            }
            ellipsisSeen = true;
            for (std::size_t i = 0; i < ellipsisKeep; ++i) {
                out.push_back({TensorIndexKind::Keep, nullptr});
            }
            continue;
        }
        if (isNoneMarker(idx)) {
            out.push_back({TensorIndexKind::NewAxis, nullptr});
            continue;
        }
        out.push_back({TensorIndexKind::Select, idx});
    }
    return true;
}

/// Является ли kind «блочным» узлом (имеет собственный обход тела с отступами:
/// ScopeBlock / sequence / ModuleDecl). Используется в транспиляторе для решения,
/// выставлять ли отступ перед дочерним оператором (блочные узлы делают это сами).
/// Генерируется из PARSER_TOKEN_KINDS по node_type: ScopeBlock/ModuleNode, либо
/// kind==sequence (node_type Sequence; Attr - НЕ блочный, исключён явно).
[[nodiscard]] inline bool is_block_kind(ParserToken::Kind k) noexcept {
    switch (k) {
#define IS_BLOCK_KIND_CASE(name, node_type, category)                                            \
    case ParserToken::Kind::name:                                                                \
        return std::is_same_v<node_type, ScopeBlock> || std::is_same_v<node_type, ModuleNode> || \
               (std::is_same_v<node_type, Sequence> && ParserToken::Kind::name == ParserToken::Kind::sequence);
        PARSER_TOKEN_KINDS(IS_BLOCK_KIND_CASE)
#undef IS_BLOCK_KIND_CASE
    case ParserToken::Kind::END:
        return false;
    }
}

/// Является ли kind «типизируемым бинарным выражением» (результат типа выводится
/// пост-порядково анализатором). Единый источник набора Binary-kinds, участвующих в
/// типизации: MathOp | BitwiseOp | CompareOp | LogicalOp | NameDecl | AssignOp.
/// Используется в ExprFacts::exprType и NameResolutionPass::typeExpr.
[[nodiscard]] constexpr bool is_binary_expr_kind(ParserToken::Kind k) noexcept {
    return k == ParserToken::Kind::MathOp || k == ParserToken::Kind::BitwiseOp || k == ParserToken::Kind::CompareOp || k == ParserToken::Kind::LogicalOp ||
           k == ParserToken::Kind::CoalesceOp || k == ParserToken::Kind::CastOp || k == ParserToken::Kind::NameDecl || k == ParserToken::Kind::AssignOp ||
           k == ParserToken::Kind::AppendStmt || k == ParserToken::Kind::IncDecOp;
}

/// Является ли kind «statement-выражением» (в позиции оператора требует завершающей `;`).
/// Единый источник для lowering (оборачивание в SemicolonStmt) и capture-прохода `$^`.
[[nodiscard]] constexpr bool isExprStatement(ParserToken::Kind k) noexcept {
    return k == ParserToken::Kind::NameDecl || k == ParserToken::Kind::AssignOp || k == ParserToken::Kind::AppendStmt || k == ParserToken::Kind::MathOp ||
           k == ParserToken::Kind::IncDecOp || k == ParserToken::Kind::BitwiseOp || k == ParserToken::Kind::CompareOp || k == ParserToken::Kind::LogicalOp ||
           k == ParserToken::Kind::CoalesceOp || k == ParserToken::Kind::CastOp || k == ParserToken::Kind::MemberAccess || k == ParserToken::Kind::SafeField ||
           k == ParserToken::Kind::ArrayAccess || k == ParserToken::Kind::CallExpr || k == ParserToken::Kind::IntLiteral ||
           k == ParserToken::Kind::FloatLiteral || k == ParserToken::Kind::StrChar || k == ParserToken::Kind::StrChar8 || k == ParserToken::Kind::StrChar16 ||
           k == ParserToken::Kind::StrChar32 || k == ParserToken::Kind::StrWChar || k == ParserToken::Kind::StrTChar ||
           k == ParserToken::Kind::RationalLiteral || k == ParserToken::Kind::AwaitExpr;
}

/// Является ли kind литералом (константным значением). Единый источник набора литеральных
/// kinds: IntLiteral | FloatLiteral | StrChar | StrChar8 | StrChar16 | StrChar32 | StrWChar |
/// RationalLiteral. Используется типизацией литералов (type_inference.hpp), exprType/dictElementType
/// (семантика) и кодогенерацией (обёртка значения точным C++-типом в trust::Any), чтобы
/// классификация литералов жила в одном месте, а не дублировалась switch/условиями в потребителях.
[[nodiscard]] constexpr bool is_literal_kind(ParserToken::Kind k) noexcept {
    return k == ParserToken::Kind::IntLiteral || k == ParserToken::Kind::FloatLiteral || k == ParserToken::Kind::StrChar || k == ParserToken::Kind::StrChar8 ||
           k == ParserToken::Kind::StrChar16 || k == ParserToken::Kind::StrChar32 || k == ParserToken::Kind::StrWChar || k == ParserToken::Kind::StrTChar ||
           k == ParserToken::Kind::RationalLiteral;
}

/// Является ли kind строковым литералом (StrChar | StrChar8 | StrChar16 | StrChar32 | StrWChar | StrTChar).
/// Единый источник набора: кодоген (обёртка строковых операндов) и семантика (NR2: pointee строкового
/// литерала имеет статическую длительность хранения, поэтому указатель на него безопасен в static).
[[nodiscard]] constexpr bool is_string_literal_kind(ParserToken::Kind k) noexcept {
    return k == ParserToken::Kind::StrChar || k == ParserToken::Kind::StrChar8 || k == ParserToken::Kind::StrChar16 || k == ParserToken::Kind::StrChar32 ||
           k == ParserToken::Kind::StrWChar || k == ParserToken::Kind::StrTChar;
}

/// Является ли kind литералом коллекции (набор элементов, хранящийся в m_body). Единая
/// классификация коллекций для унификации нормализации элементов и кодогенерации: элементы
/// любой коллекции нормализуются к ОДНОЙ форме Binary(AssignOp) (left=метка/пусто,
/// right=значение), см. term_to_ast (visit_DICT). DictLiteral - реализован (trust::Dict);
/// Tuple - структурный кортеж (kind==Tuple выставляется анализатором из DictLiteral по типу
/// из реестра; элементы те же Binary(AssignOp)); ArrayInit - структура та же, кодогенерация -
/// отдельной задачей (нужен рантайм-тип контейнера).
[[nodiscard]] constexpr bool is_collection_literal_kind(ParserToken::Kind k) noexcept {
    return k == ParserToken::Kind::DictLiteral || k == ParserToken::Kind::Tuple || k == ParserToken::Kind::ArrayInit;
}

/// Вид рантайм-выбора по типу получателя ([call.runtime-dispatch]): закрытое множество альтернатив. Диспетчер не
/// является сущностью языка — это факт плана на узле вызова (писатель — семантика, кодоген читает).
enum class RuntimeDispatchKind : std::uint8_t {
    kNone,
    kVariant, ///< значение-`Variant` (выбор по индексу альтернативы)
    kTypeSet, ///< набор-значение (std::variant, выбор по индексу ветки)
};

/// Одна альтернатива плана: динамический тип получателя и выбранная реализация (метод типа или
/// свободная функция/расширение) с приведениями явных аргументов (без получателя).
/// Форма выбора — тот же единый факт `CallSelection` ([call.single-entity-and-axes]/[fact.no-ordinal-coupling]):
/// идентичность (`callee`), эффективная сигнатура, оси и владелец метода; отдельного представления нет.
struct RuntimeDispatchAlternative {
    TypeId alternative{INVALID_TYPE_ID};
    /// Индекс альтернативы в носителе (позиция в `std::variant`: член `:Variant`/ветка набора).
    std::uint32_t alternativeIndex{0};
    /// Выбранная реализация альтернативы (та же `CallSelection`, что и у статического вызова).
    CallSelection selection;
    /// Аргументные факты альтернативы (`argumentCasts`/`templateArguments`/`isExplicitTemplateArgsRequired`)
    /// — тот же единый носитель `CallResolution` ([fact.owner]/[call.single-entity-and-axes]).
    CallResolution resolution;
};

/// План рантайм-выбора вызова `x.f(args)` при статической неопределённости типа получателя ([call.runtime-dispatch]).
struct RuntimeDispatchPlan {
    RuntimeDispatchKind kind{RuntimeDispatchKind::kNone};
    std::vector<RuntimeDispatchAlternative> alternatives;

    [[nodiscard]] bool active() const noexcept { return kind != RuntimeDispatchKind::kNone; }
};

class CallExpr : public AstNodeAttr {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_CallExpr)
    CallExpr() = default;

    /// CallExpr текста не хранит (нет WithText в базе): callee-имя - в m_callee.
    CallExpr(ParserToken::Kind k, TermPtr term)
    : AstNodeAttr(k, term) {}

    /// Uniform терм-конструктор генерируемой фабрики (kind = CallExpr).
    /// При ctx != nullptr строит детей: m_callee=IdentName(term), m_args=convertChildren(term).
    /// Объявлен здесь, определён в ast_expr.cpp.
    CallExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx);

    /// Manual-конструктор с callee (без TermPtr; range() вернёт invalid range).
    CallExpr(ParserToken::Kind k, AstNodePtr callee)
    : AstNodeAttr(k)
    , m_callee(std::move(callee)) {}

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_callee;                           ///< Вызываемое выражение
    std::optional<std::vector<AstNodePtr>> m_args; ///< Аргументы вызова

    /// Разрешённый тип результата конструктора record-шаблона (`Box(...)` → инстаннциация
    /// `Box<Int32>`): устанавливает СЕМАНТИКА по типу-цели контекста (объявление/присваивание/
    /// возврат/аргумент). INVALID_TYPE_ID - не конструктор шаблона/тип-цель неизвестен.
    TypeId resultType{INVALID_TYPE_ID};

    /// Type-state результата ВЫЗОВА (identity + const/inferred). Материализует семантика;
    /// авторитет для `exprState`. Не путать с `resultType` (тип-цель конструктора шаблона).
    QualType resultState{};

    /// ЕДИНЫЙ результат выбора вызова ([call.single-resolver]/[call.single-entity-and-axes]): выбранная сущность (`CallableId`), эффективная
    /// сигнатура, форма вызова и владелец метода. Писатель — семантика, кодоген только читает.
    CallSelection selection;

    /// Аргументные факты разрешения вызова (`boundArguments`, `argumentCasts`, `templateArguments`,
    /// `isExplicitTemplateArgsRequired`, `isNativeOverloadResolved`) — единое хранилище ([fact.owner]/[call.single-entity-and-axes]);
    /// чтение — только через аксессоры `CallResolution`.
    CallResolution callResolution;

    /// План рантайм-выбора по типу получателя ([call.runtime-dispatch]): закрытое множество (Variant/набор/закрытая
    /// иерархия). Пустой kind — обычный вызов (статическое разрешение). Писатель — семантика;
    /// альтернатива ссылается на ту же `CallableId` (`RuntimeDispatchAlternative::decl`), что и `selection`.
    RuntimeDispatchPlan runtimeDispatch;
};

/// Parameter - параметр функции/метода (FuncDecl::m_params). Имя в text(); тип в m_type; дефолт в
/// m_value; `isTypePack` — pack-параметр `xs: T...`; вариативный маркер `...` — text()=="...".
/// kind = Parameter.
class Parameter : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_Parameter)
    Parameter() = default;
    Parameter(TermPtr term, AstNodePtr type = nullptr, AstNodePtr value = nullptr, AttrPool* pool = nullptr);
    Parameter(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    Parameter(std::string name, AstNodePtr type = nullptr, AstNodePtr value = nullptr, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_type{nullptr};  ///< Явный тип (name:Type; nullptr - нет)
    AstNodePtr m_value{nullptr}; ///< Дефолт-выражение (после '='; nullptr - нет)
    QualType resultType{};       ///< Разрешённый тип параметра (ставит семантика)
    bool isTypePack{false};      ///< pack-параметр `xs: T...`
    /// Индексы слотов ПРЕДЫДУЩИХ параметров, на которые ссылается default-выражение
    /// (`CallableParamInfo::slots`). Материализует семантика (`validateFuncDefaults`);
    /// кодоген использует для параметризованного default-аксессора. Пусто — зависимостей нет.
    std::vector<std::uint32_t> defaultParamRefs;
};

/// TemplateParam - типовой параметр/биндер объявления (`<T:Bound, N:Int32, T = Default>`).
/// kind = TemplateParam.
class TemplateParam : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_TemplateParam)
    TemplateParam() = default;
    TemplateParam(TermPtr term, AstNodePtr type = nullptr, AttrPool* pool = nullptr);
    TemplateParam(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    TemplateParam(std::string name, AstNodePtr type = nullptr, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_type{nullptr};       ///< Граница (`T:Bound`) либо дефолт-паттерн (`T = Default`)
    bool isTypePack{false};           ///< Типовой пакет `<T...>`
    bool isValueTemplateParam{false}; ///< Value-параметр (`<N:Int32>`): m_type — ТИП значения
    bool isTemplateDefault{false};    ///< m_type несёт тип-паттерн дефолта (не границу)
};

/// Capture - захват лямбды (`[name]`/`[&name]`). Единственный владелец вида захвата.
/// kind = Capture.
class Capture : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_Capture)
    Capture() = default;
    Capture(TermPtr term, AttrPool* pool = nullptr);
    Capture(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    Capture(std::string name, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    QualType resultType{};                     ///< Тип источника захвата (ставит семантика)
    const AstNodeBase* resolvedDecl = nullptr; ///< Владелец внешней переменной (невладеющая)
    bool m_refCapture{false};                  ///< Захват по ссылке (`[&name]`)
    [[nodiscard]] bool isReferenceCapture() const noexcept { return m_refCapture; }
};

/// CallArgument - аргумент вызова (`arg`/`.name = value`). kind = PositionalArgument | NamedArgument
/// (имя в text(); пусто — позиционный). Значение — в m_value.
class CallArgument : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_CallArgument)
    CallArgument() = default;
    CallArgument(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    CallArgument(std::string name, AstNodePtr value = nullptr, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_type{nullptr};  ///< Явная аннотация типа аргумента (`name:Type = value`)
    AstNodePtr m_value{nullptr}; ///< Значение аргумента
    QualType resultType{};       ///< Разрешённый тип значения (ставит семантика)
};

/// ElementMember - элемент коллекционного литерала/объявления члена (`:Enum`/`:Variant`/словарь/
/// массив). kind = DictElement | EnumMember | VariantMember (роль — kind). Имя в text();
/// явный тип в m_type; значение в m_value. Безнарный член enum/variant: имя в value-Ident, m_value=nullptr.
class ElementMember : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_ElementMember)
    ElementMember() = default;
    ElementMember(TermPtr term, AstNodePtr type = nullptr, AstNodePtr value = nullptr, AttrPool* pool = nullptr);
    ElementMember(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    ElementMember(std::string name, AstNodePtr type = nullptr, AstNodePtr value = nullptr, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_type{nullptr};  ///< Явный тип члена (name:Type; nullptr - нет)
    AstNodePtr m_value{nullptr}; ///< Значение (после '='; nullptr - безнарный)
    QualType resultType{};       ///< Разрешённый тип значения (ставит семантика)
};

/// TypeSetMember - член набора допустимых типов (`:A + :B`): знак в text() (`+`/`-`), тип в m_type.
class TypeSetMember : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_TypeSetMember)
    TypeSetMember() = default;
    TypeSetMember(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    TypeSetMember(std::string sign, AstNodePtr type = nullptr, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    AstNodePtr m_type{nullptr}; ///< Тип-член (или структурная ветка-требование)
};

/// TypeInfoExpr - значение `:TypeInfo` отражаемого типа (kind = TypeInfoRef): статика типового
/// рефлектора. Лист: идентичность типа — referentTypeId; тип значения — resultType.
class TypeInfoExpr : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, AST_NO_SLOTS)
    TypeInfoExpr() = default;
    TypeInfoExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);
    /// Manual-конструктор отражаемого типа: каноническое имя (таблица) + identity типа.
    TypeInfoExpr(std::string name, TypeId refType, AttrPool* pool = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    QualType resultType{};
    TypeId referentTypeId{INVALID_TYPE_ID};
};

/// ContextTypeValue - `:$0` (значение рантайм-дескриптора текущего объекта, аналог typeid(*this)).
class ContextTypeValue : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, AST_NO_SLOTS)
    ContextTypeValue() = default;
    ContextTypeValue(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    QualType resultType{};
};

/// SystemRefExpr - типизированные системные ссылки: `$^` (результат последней операции,
/// kind LastResultRef), `$$` (родитель, kind ParentRef), `$*` (словарь аргументов, kind ArgsDictRef).
/// Роль различается kind; текст исходной записи сохраняется.
class SystemRefExpr : public WithText<AstNodeAttr> {
  public:
    AST_SLOT_METHOD(AstNodeAttr, AST_NO_SLOTS)
    SystemRefExpr() = default;
    SystemRefExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    QualType resultType{};
};

/// Безнарный член enum/variant (`HIGH` без `=`): имя хранится в значении-Ident, значения нет.
[[nodiscard]] inline bool isBareEnumVariantMember(const ElementMember& a) {
    return a.text().empty() && a.m_value && a.m_value->kind() == ParserToken::Kind::Ident;
}

/// Имя члена enum/variant из элемента: у безнарного члена (`HIGH` без `=`) имя лежит в
/// значении-Ident. ЕДИНЫЙ владелец проекции (анализатор членов и кодоген читают одно правило).
[[nodiscard]] inline std::string enumVariantMemberName(const ElementMember& a) {
    return isBareEnumVariantMember(a) ? std::string(requiredText(*a.m_value)) : std::string(a.text());
}

/// Sequence - узел с телом (последовательностью дочерних токенов) - ВЕРХНИЙ уровень файла
/// (kind = sequence | Attr). Области имён здесь НЕТ: текст у Sequence отсутствует; именованные
/// области (`Block` = ScopeBlock, ModuleNode) несут имя через собственный `WithText<Sequence>`.
class Sequence : public AstNodeAttr {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_Sequence)
    Sequence() = default;

    /// Терм-конструктор: при `ctx != nullptr` сам строит m_body через TermToAstConverter.
    /// Объявлен здесь, определён в ast_base.cpp.
    Sequence(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);

    /// Kind-only (контейнер без имени, manual/synthetic).
    explicit Sequence(ParserToken::Kind k)
    : AstNodeAttr(k) {}

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

    /// Утилита для дампа содержимого списка узлов (переиспользуется в ScopeBlock, ModuleNode)
    static void dumpBody(std::string& result, const std::vector<AstNodePtr>& body, size_t indent, size_t child_indent);

    [[nodiscard]] Sequence* as_sequence() noexcept override { return this; }
    [[nodiscard]] const Sequence* as_sequence() const noexcept override { return this; }

    std::vector<AstNodePtr> m_body; ///< Тело/содержимое узла

    /// ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)` (терм-маркер `Term::m_isConjunctGroup`): m_body — КОНЪЮНКТЫ
    /// одной ветки-проверки (обязан предоставить ВСЕ), а не ветки-объединения. Ставится при
    /// конвертации TYPE_SET-терма; читает анализатор наборов/границ.
    bool isConjunctGroup = false;
};

/// RefTakeExpr - узел оператора `*` (разыменование/доступ к данным). kind = RefTakeExpr.
/// Двойная роль по позиции:
///   - сигл ТИПА `x : *Int32` (unique_ptr) - грамматика `COLON STAR NAME` → TAKE; операнд - pointee-тип;
///   - ВЫРАЖЕНИЕ `*ref` - разыменование ссылочного операнда: прямой доступ к данным (semantic
///     std::reference_wrapper / std::unique_ptr::operator*), для shared/weak - через lock().
/// Наследует Sequence: m_body = [pointee-тип] в позиции типа или [операнд] в выражении.
/// Вид ссылки операнда (m_opRefKind) ставит семантика (typeExpr) для кодогенерации: транспилятору
/// локальные символы недоступны (скоуп-стек сброшен), поэтому он не может сам различить
/// `*(trust::lock(c_x))` (shared/weak) от `*c_u` (unique/ptr).
class RefTakeExpr : public Sequence {
  public:
    using Sequence::Sequence;

    /// Вид ссылки операнда `*ref` в выражении (для кодогенерации): kShared/kWeak → `*(trust::lock(op))`,
    /// kUnique/kPtr → прямой доступ. Для сигла ТИПА — `std::nullopt` (вид не задан).
    std::optional<RefType> m_opRefKind{};

    /// Lowering доступа `*ref`, РЕШЁННЫЙ АНАЛИЗАТОРОМ (кодоген — буквальный перевод, без обращения
    /// к таблице символов): вид владельца определяет форму доступа.
    enum class TakeLowering : std::uint8_t {
        Direct,         ///< ptr: `trust::checked_deref(op)`
        UniqueDirect,   ///< unique (std::unique_ptr<T[,D]>): `trust::checked_deref(op.get())`
        SharedLocked,   ///< shared: `*(trust::lock(op))` / `*(trust::lock_const(op))`
        WeakUpgrade,    ///< weak: `trust::weak_upgrade(op)` — upgrade во владеющую ссылку
        UserOperator,   ///< record/native/native-template: `(*op)` (объявленный operator*)
        OptionalUnwrap, ///< `Optional<T>`: `(op).value()` — проверенное снятие (пусто → исключение, не UB)
    };
    TakeLowering m_lowering = TakeLowering::Direct;

    /// Выбранный пользовательский `operator*` — единый факт выбора ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): callee (`DeclId`),
    /// эффективная сигнатура и оси (`axes.calleeKind=kOperator`; member/free — по `methodOwner`). Форма не оператора —
    /// обычный вывод `(*op)`.
    CallSelection selection;

    /// Аргументные факты разрешения `operator*` (цели приведения операнда и пр.) — единое
    /// хранилище `CallResolution` ([fact.owner]/[call.single-entity-and-axes]).
    CallResolution callResolution;

    /// Type-state результата `*ref` (тип pointee); материализует семантика.
    QualType m_resultType{};
};

/// RefMakeExpr - узел ссылочного маркера `&`/`&?`/`&*`/`&!` (вид в позиции ТИПА `x : &Int32`/
/// `&?Int32` ИЛИ оператор в выражении: `& expr` — заём lvalue (`dependent`), `&? expr` — weak из
/// shared). kind = RefMakeExpr.
/// Наследует Sequence: m_body = [pointee-тип] в позиции типа (грамматика `COLON ptr NAME`,
/// `ptr` привязывает тип справа) или [операнд] в выражении. Вид сигла - `m_sigilKind`.
/// В выражении тип результата резолвит семантика (typeExpr) и сохраняет в m_resultType для
/// кодогенерации (локальные символы в транспиляторе недоступны - скоуп-стек сброшен к глобальному).
/// `& u` у `unique` — заём хендла (`std::unique_ptr<T>&`).
class RefMakeExpr : public Sequence {
  public:
    AST_SLOT_METHOD(Sequence, SLOTS_RefMakeExpr)
    using Sequence::Sequence;

    /// Вид ссылки из СИМВОЛЬНОГО маркера аннотации типа (`&!`/`&*`/`&?`/`&`).
    /// `std::nullopt` — вид не задан. Заполняет конвертер Term->AST.
    std::optional<RefType> m_sigilKind{};

    /// Маркер имел `^`-суффикс (`&!^`/`&*^`/`&?^`): const-привязка — резолв типа применяет
    /// `const` к результатирующему ссылочному типу (см. resolveRefAnnotation). Только позиция типа.
    bool m_sigilConst{false};

    /// Тип результата `& expr`/`&? expr` (заём/borrow либо weak из shared; либо указатель на функцию),
    /// вычисленный семантикой. Для позиции типа (сигл в аннотации) - INVALID.
    QualType m_resultType{};

    /// Узел — маркер в позиции ТИПА аннотации (разрешён `resolveRefAnnotation`, lowering не материализован).
    [[nodiscard]] bool isTypeAnnotation() const noexcept { return m_lowering == MakeLowering::kUnset && m_resultType.isValid(); }

    /// Явные шаблонные аргументы формы `&:f<...>` (исходный AST-список, включая value-аргументы).
    /// Заполняет семантика при нормализации операнда-`IdentType` в ссылку на функцию; кодоген
    /// печатает список как есть. Для выведенной из целевого типа формы — nullopt.
    std::optional<std::vector<TemplateArg>> m_explicitTemplateArgs;

    /// Выведенные/инстанцированные типовые аргументы адреса функции (`&f`) — единое хранилище
    /// `CallResolution` (`templateArguments`), отдельно от исходного `m_explicitTemplateArgs`.
    CallResolution callResolution;

    /// Lowering `& expr`/`&? expr`, РЕШЁННЫЙ АНАЛИЗАТОРОМ (кодоген — буквальный перевод, без ветвления
    /// по виду ссылки): таблица `RefType × операция` (`kAddressOfLvalue`/`kObserveWeak`) + отдельный
    /// случай адреса функции.
    enum class MakeLowering : std::uint8_t {
        kUnset,           ///< не материализован (позиция типа/ошибка; в emitter не допускается)
        kReference,       ///< заём `&` (C++ `T&`): операнд как есть
        kWeak,            ///< `weak` из `shared` (`&?`): `std::weak_ptr<...>(операнд)`
        kFunctionPointer, ///< `& f`: `&<C++-имя объявления>`
    };
    /// Адрес выбран из набора перегрузок: C++-имя нужно квалифицировать `static_cast` к типу
    /// указателя, иначе `&name` в C++ неоднозначно.
    bool m_overloadCast = false;
    MakeLowering m_lowering = MakeLowering::kUnset;
};

/// AwaitExpr — `|*| v |*|` как ВЫРАЖЕНИЕ (в отличие от yield — оператора): тип результата
/// материализует семантика; ожидаемость операнда — факт типа (capability `awaitable` frame-типы
/// либо `@[awaitable@]`), а не производная от `@[coroutine@]`.
class AwaitExpr : public AstNodeAttr {
  public:
    AST_SLOT_METHOD(AstNodeAttr, SLOTS_AwaitExpr)
    AwaitExpr() { setKind(ParserToken::Kind::AwaitExpr); }

    AwaitExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx = nullptr);

    /// Тип результата ожидания (identity), вычисленный семантикой (INVALID — не выведен).
    QualType resultType{};

    /// Операнд ожидания; nullptr — формы без значения (диагностирует семантика).
    AstNodePtr m_value{};

    /// frame-тип потребляется при ожидании (Task awaitable только как rvalue) — кодоген эмитит
    /// `co_await std::move(...)`; правило материализует семантика.
    bool m_moveOperand = false;

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// DictLiteral - литерал словаря/набора элементов (и типизированная конструкция/кортеж).
/// kind = DictLiteral (механический, ставит term_to_ast) | Tuple (уточняется анализатором).
/// Наследует Sequence: m_body = элементы, нормализованные к Binary(AssignOp)
/// (left=имя или пусто, right=значение), см. term_to_ast (visit_DICT).
/// Поле m_type - аннотация типа литерала/конструкции (`(args):Type` / `:Type(args)`),
/// резолвится анализатором через TypeSystem. По резолвленному типу анализатор решает
/// класс узла: если тип - Tuple (type_category::Tuple) - kind меняется на Tuple, а тип
/// выражения - на интернированный структурный кортеж (getOrCreateTupleType). Для любого
/// другого типа это типизированная конструкция/каст (решение в кодогенерации). m_type==nullptr
/// - обычный словарь (trust::Dict). Никаких строковых дискриминаторов ("Tuple") нет.
class DictLiteralNode : public Sequence {
  public:
    /// ОБРАЗЕЦ (`~~`/`~~~`): тело перечисляет ТРЕБОВАНИЯ к членам, а не значения. Факт ставит name
    /// resolution (узел `CompareOp` в выражении ИЛИ член `TypeSet` в наборе/границе) ДО обхода детей:
    /// пока факт стоит, узел НЕ отдаёт value-детей generic-обходу — проверки не видят элементы как
    /// выражения, а построитель требования читает `m_body` напрямую.
    bool isRequirement = false;

    /// РЕШЁННЫЙ TypeId требования (`RequirementTypeData`), если образец стоит в позиции ГРАНИЦЫ/набора
    /// (`<T ~~ ( n: Int32, )>`, `Name ::= ~~ ( … )`). Ставит валидатор набора/границы; кодоген читает
    /// его для C++-constraint. В выражениях (`x ~~ ( … )`) остаётся INVALID.
    TypeId requirementType{INVALID_TYPE_ID};

    void forEachSlot(AstSlotVisitor& v) override {
        if (isRequirement) {
            return; // тело образца — не значения
        }
        Sequence::forEachSlot(v);
        SLOTS_DictLiteralNode(AST_SLOT_ROW)
    }
    using Sequence::Sequence;

    /// Аннотация типа литерала/конструкции (см. комментарий класса). nullptr - нет аннотации.
    AstNodePtr m_type;

    /// true - префиксная форма `:Type(args)` (type-call/конструкция; голые аргументы - значения).
    /// false - постфиксная форма `(args):Type` (типизированный литерал). Различает объявление
    /// enum/variant (постфикс) от type-call (префикс) в analyzeTypeDecl/analyzeDictLiteral.
    bool prefix = false;

    /// Для kind==ArrayInit (литерал `[...]`): интернированный структурный массив `Array<Elem>`
    /// (тип выражения), вычисленный семантикой (analyzeArrayInit). Для DictLiteral/Tuple - INVALID.
    QualType arrayType{};

    /// Для kind==ArrayInit/DictLiteral, когда цель/аннотация - тензор: интернированный
    /// структурный `Tensor<Elem, shape>`; кодогенерация эмитит `trust::Tensor<Elem>`.
    QualType tensorType{};

    /// Для конструкции массива `:Array^(...):Elem` - аннотация типа ЭЛЕМЕНТА (хвостовая `:Elem`).
    /// В литерале `[1,2,3,]:Elem` элементная аннотация лежит в m_type (visit_TENSOR). Здесь -
    /// префиксная форма `:Type(...):Elem`, где m_type занят контейнером (`:Array`).
    AstNodePtr arrayElementAnnotation;

    /// Для одиночной типизированной конструкции/каста (`:T(x)` / `(x):T`): тип ОПЕРАНДА,
    /// вычисленный семантикой. Кодогенерация по нему выбирает runtime-конверсию:
    /// Any (носитель Any) -> `trust::any_to<T>`, иначе `trust::checked_cast<T>`.
    /// INVALID - не одиночная конструкция либо тип операнда неизвестен.
    QualType castSourceType{};

    /// Объявленная конверсия источника (`T(): T`): `:T(x)` вызывает член-конверсию — `selection`
    /// (`axes.calleeKind=kConversion`, `callee` = член-конверсия). Кодоген: нативный источник → `static_cast<CppTarget>(x)`,
    /// record → `(x).<member>()` (имя из `DeclId`).

    /// ЕДИНЫЙ факт выбора конструктора record-класса (`:T(args)` — вызов конструктора, а не каст):
    /// callee (`DeclId` конструктора), эффективная сигнатура, владелец. Пустой `callee` —
    /// конструкция не является вызовом объявленного конструктора (числовой/Any-каст, агрегатная
    /// инициализация и т.п.).
    CallSelection selection;

    /// Аргументные факты конструкции (`boundArguments`, `argumentCasts`) — единое хранилище
    /// `CallResolution` ([fact.owner]/[call.single-entity-and-axes]); чтение только через аксессоры.
    CallResolution callResolution;

    /// Type-state ВСЕГО выражения литерала/конструкции (identity + const/inferred).
    /// Материализует семантика; авторитет для `exprState` (для ArrayInit/Tensor
    /// конкретный контейнерный тип берётся из `arrayType`/`tensorType`).
    QualType resultState{};
};

/// RangeExpr - литерал диапазона `start..stop` / `start..stop..step`.
/// kind = RangeExpr.
/// Наследует Sequence: m_body = [start, stop, (step)] (операнды в порядке появления из
/// терма `range` - грамматика `range: range_val RANGE range_val [RANGE range_val]` кладёт
/// детей в m_args с именами start/stop/step, конвертер читает их в этом порядке).
/// Тип элемента (elementType) - join типов start/stop/step - ставит семантика
/// (NameResolutionPass::analyzeRangeExpr) и читает кодогенерация (visit_RangeExpr), которая
/// эмитит `trust::Range<elementType>`.
class RangeExpr : public Sequence {
  public:
    AST_SLOT_METHOD(Sequence, SLOTS_RangeExpr)
    using Sequence::Sequence;

    /// Manual-конструктор для тестов/codegen: 2 операнда (start, stop), без шага.
    RangeExpr(ParserToken::Kind k, AstNodePtr start, AstNodePtr stop)
    : Sequence(k) {
        m_body.push_back(std::move(start));
        m_body.push_back(std::move(stop));
    }

    /// Manual-конструктор: 3 операнда (start, stop, step).
    RangeExpr(ParserToken::Kind k, AstNodePtr start, AstNodePtr stop, AstNodePtr step)
    : Sequence(k) {
        m_body.push_back(std::move(start));
        m_body.push_back(std::move(stop));
        m_body.push_back(std::move(step));
    }

    /// Тип элемента диапазона (join start/stop/step), INVALID_TYPE_ID - не выведен.
    QualType elementType{};

    /// Type-state ВСЕГО выражения диапазона (`Range<Elem>`); материализует семантика.
    QualType resultState{};

    /// Явные аннотации типа операндов (`start:Type`, `stop:Type`, `step:Type`), по одной на
    /// каждый элемент m_body (nullptr - аннотации нет). Грамматика `digits_literal type_item`
    /// кладёт тип в m_type терма-операнда; конвертер переносит его сюда (см. visit_RANGE),
    /// чтобы семантика (analyzeRangeExpr) учитывала явную аннотацию при join элементного типа
    /// (напр. `0..100:Rational` → Rational). Заполняет терм-конструктор; пуст для manual-узлов.
    std::vector<AstNodePtr> operandTypes;

    /// Начало диапазона (первый операнд). INVARIANT: m_body.size() >= 2.
    [[nodiscard]] const AstNodePtr& start() const { return m_body.at(0); }
    /// Конец диапазона (второй операнд).
    [[nodiscard]] const AstNodePtr& stop() const { return m_body.at(1); }
    /// true - задан явный шаг (3 операнда).
    [[nodiscard]] bool hasStep() const { return m_body.size() >= 3; }
    /// Шаг (третий операнд); EXPECT, если шаг не задан.
    [[nodiscard]] const AstNodePtr& step() const {
        EXPECT(hasStep() && "RangeExpr::step(): range has no explicit step");
        return m_body.at(2);
    }

    [[nodiscard]] std::string dump(size_t indent = 0) const override;
};

/// ScopeBlock - Block с меткой/именем области (ЕДИНСТВЕННЫЙ носитель имени среди контейнеров,
/// вместе с именованным модульным блоком ModuleNode).
/// kind = ScopeBlock.
/// Наследует Sequence (+m_body) и WithText (имя области).
/// Имя блока хранится в text():
///   ""       - блок без метки { ... } (анонимный)
///   "_"      - скрытая область реализации (имена из нее не эспортируются) _ { ... }
///   "name"   - именованная область name { ... }
///   "::" - глобальная область имен :: { ... }
///   "::ns::name" - глобальная именованная область имен ::ns::name { ... }
///   "ns::name::" - именованная область имен ns::name:: { ... }
class ScopeBlock : public WithText<Sequence> {
  public:
    ScopeBlock() = default;

    /// Терм-конструктор: метка блока (имя области) читается из Term.
    /// При `ctx != nullptr` сам строит m_body (делегирует Sequence-конструктору).
    /// Объявлен здесь, определён в ast_base.cpp.
    ScopeBlock(TermPtr term, ConvertServices* ctx = nullptr);

    /// Uniform терм-конструктор генерируемой фабрики (kind всегда ScopeBlock).
    ScopeBlock(ParserToken::Kind /*k*/, TermPtr term, ConvertServices* ctx = nullptr)
    : ScopeBlock(term, ctx) {}

    /// Manual-конструктор: метка задана явно, без TermPtr.
    explicit ScopeBlock(std::string name)
    : WithText<Sequence>(ParserToken::Kind::ScopeBlock, std::string_view(name)) {}

    /// Блок без пользовательской метки (анонимный `{ ... }`). Парсер хранит text() = "{"
    /// (терм LBRACE), а не пустую строку (см. документированный инвариант «пустой text =
    /// анонимный»), поэтому анонимным считается пустой text или ровно "{". Именованные
    /// области ("name::", "::ns::name") и скрытая "_" - не анонимные.
    [[nodiscard]] bool is_anonymous() const noexcept { return text().empty() || text() == "{"; }
    /// Namespace-область (`ns:: { ... }`, `:: { ... }`, `a::b:: { ... }`): текст содержит `::`.
    /// Единственный синтаксический предикат для места размещения интеграционных атрибутов
    /// (`@[include@]`/`@[link@]`); label-блок (`ns { ... }`) и код-блок (`{ ... }`) — не namespace.
    [[nodiscard]] bool isNamespaceScope() const noexcept { return text().find("::") != std::string_view::npos; }
    /// `__::`/`__` — private: только текущий файл.
    [[nodiscard]] bool is_private() const noexcept { return visibilityOf(text()) == Visibility::Private; }
    /// `_::`/`_` — protected: файлы той же группы/пакета.
    [[nodiscard]] bool is_protected() const noexcept { return visibilityOf(text()) == Visibility::Protected; }
    /// Любая непубличная область (`_`/`__`); для проверок, где конкретный уровень не важен.
    [[nodiscard]] bool is_hidden() const noexcept { return is_private() || is_protected(); }
    /// Блок интерфейса файла (`\path { ... };`): container уровня модуля. Объявления внутри
    /// регистрируются в корневом скоупе и экспортируются (как `::`), но namespace-сегментом не
    /// являются. Флаг ставит загрузчик после разбора заголовка.
    [[nodiscard]] bool isModuleInterface() const noexcept { return m_isModuleInterface; }
    void setModuleInterface() noexcept { m_isModuleInterface = true; }
    [[nodiscard]] std::string_view name() const noexcept { return text(); }

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

  private:
    bool m_isModuleInterface{false}; ///< Блок интерфейса файла (см. isModuleInterface)
};

/// ModuleNode - узел AST, представляющий загруженный модуль.
/// Проекция сайта импорта на одну файловую часть модуля: отфильтрованный масками экспорт и
/// несовпавшие маски. Один объект на пару `(модуль, маски)`, разделяется всеми сайтами с теми же
/// масками (владелец — кэш загрузчика).
struct SiteProjection {
    std::shared_ptr<const std::vector<AstNodePtr>> exports;
    /// Маски, не совпавшие ни с одним публичным именем части (диагностика `-Wunmatched-mask`).
    std::vector<std::string> unmatchedMasks;
    /// Отдельно — protected-набор (`_::`): его имена связываются только импортёром той же
    /// группы/пакета, поэтому непопадание считается по ДОСТУПНЫМ частям.
    std::vector<std::string> protectedUnmatchedMasks;
    bool hasProtectedExports = false;
};

/// Именованная модульная область: наследует Sequence (m_body) и WithText (module id).
/// Хранит индекс записи в ModuleRegistry.
/// Имя модуля доступно через text()/importSpelling().
/// kind = ModuleDecl.
class ModuleNode : public WithText<Sequence> {
  public:
    /// Одна файловая часть сайта импорта: индекс модуля + РАЗДЕЛЯЕМОЕ тело (владелец — реестр;
    /// `shared_ptr` даёт lifetime-независимость AST от `Pipeline`) + проекция сайта.
    struct ModulePart {
        ModuleIndex index{};
        /// Тело модуля: тот же вектор узлов, что у реестра (копий списка нет). Элементы может
        /// заменять ТОЛЬКО семантика (маркеры раскрытия; тело анализируется один раз на модуль).
        std::shared_ptr<std::vector<AstNodePtr>> body;
        /// Всё, что видно с этого сайта в этой части (владелец — кэш загрузчика).
        std::shared_ptr<const SiteProjection> projection;
    };

    ModuleNode() = default;

    /// Терм-конструктор: имя модуля читается из Term. `isImport` — сайт импорта
    /// (`\module(...)`), а не корневой модуль главного файла.
    ModuleNode(std::vector<ModuleIndex> moduleIndices, TermPtr term, bool isImport = false)
    : WithText<Sequence>(ParserToken::Kind::ModuleDecl, term)
    , m_moduleIndices(std::move(moduleIndices))
    , m_isImport(isImport) {}

    /// Manual-конструктор: имя задано явно, без TermPtr (range() вернёт invalid range).
    ModuleNode(std::vector<ModuleIndex> moduleIndices, std::string name)
    : WithText<Sequence>(ParserToken::Kind::ModuleDecl, std::string_view(name))
    , m_moduleIndices(std::move(moduleIndices)) {}

    /// Удобные конструкторы для одиночного модуля.
    ModuleNode(ModuleIndex moduleIndex, TermPtr term, bool isImport = false)
    : ModuleNode(std::vector<ModuleIndex>{moduleIndex}, std::move(term), isImport) {}

    ModuleNode(ModuleIndex moduleIndex, std::string name)
    : ModuleNode(std::vector<ModuleIndex>{moduleIndex}, std::move(name)) {}

    [[nodiscard]] const std::vector<ModuleIndex>& moduleIndices() const noexcept { return m_moduleIndices; }
    /// Первый индекс (для одиночного импорта/корневого модуля).
    [[nodiscard]] ModuleIndex moduleIndex() const {
        EXPECT(!m_moduleIndices.empty() && "ModuleNode has no module indices");
        return m_moduleIndices.front();
    }
    /// Spelling сайта импорта (`\dir\mod`): домен ИМЕНИ, а не идентичности (`moduleIndex`)
    /// и не пути ФС (`ModuleLoader::modulePath`).
    [[nodiscard]] std::string_view importSpelling() const noexcept { return text(); }

    /// Файловые части сайта: индекс + диапазон тела + экспорт/алиасы. Для одиночного
    /// импорта одна часть, для группового — несколько.
    [[nodiscard]] std::vector<ModulePart>& parts() noexcept { return m_parts; }
    [[nodiscard]] const std::vector<ModulePart>& parts() const noexcept { return m_parts; }

    /// Сайт импорта (`\module(mod, masks)`), а не корневой модуль главного файла.
    /// Устанавливается в терм-конструкторе (visit_MODULE). Для корня - false.
    [[nodiscard]] bool isImport() const noexcept { return m_isImport; }

    /// Сайт импорта внутри БЛОКА ИНТЕРФЕЙСА файла: его (отфильтрованный масками) набор имён
    /// входит в экспорт-набор ЭТОГО файла — реэкспорт. Ставит загрузчик
    /// (`installFileInterface`); владелец имён не меняется (`node->module`).
    [[nodiscard]] bool isReExport() const noexcept { return m_isReExport; }
    void setReExport() noexcept { m_isReExport = true; }

    /// Разобранные маски сайта: `utils::ImportMasks` - единственный парсер, поэтому
    /// строка разбирается ОДИН раз (при установке), а потребители читают готовый набор.
    /// Пустой набор = импортировать все экспорты.
    [[nodiscard]] const utils::ImportMasks& importMaskSet() const noexcept { return m_importMaskSet; }
    void setImportMasks(std::string masks) { m_importMaskSet = utils::ImportMasks::parse(std::move(masks)); }

    [[nodiscard]] std::string dump(size_t indent = 0) const override;

  private:
    std::vector<ModuleIndex> m_moduleIndices; ///< Индексы записей в ModuleRegistry (1 для обычного импорта)
    std::vector<ModulePart> m_parts;          ///< Файловые части сайта (разделяемое тело/экспорт/алиасы)
    bool m_isImport{false};                   ///< true - сайт импорта `\module(...)`, а не корень
    bool m_isReExport{false};                 ///< сайт импорта внутри блока интерфейса (реэкспорт)
    utils::ImportMasks m_importMaskSet;       ///< Разобранные маски (единственный парсер)
};

/// ТИПИЗИРОВАННЫЕ классы для kinds группы AstNodeAttr/Sequence.
/// Каждый kind получает детерминированный класс (one kind → one class). Все - наследники
/// Sequence, чтобы нести дочерние узлы (поля/тело) в унаследованном m_body.
/// Правило конструкторов: терм-конструктор (Kind, TermPtr) + manual (Kind, text) без TermPtr.

} // namespace trust
