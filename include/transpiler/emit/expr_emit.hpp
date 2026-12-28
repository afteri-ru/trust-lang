#pragma once

// Компонент кодогенерации: ExprEmitter. Разделяет CppEmitContext с драйвером CppTranspiler;
// рекурсия/вызовы других компонентов идут через драйвер (friend).

#include "transpiler/emit/emit_ctx.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/type_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace trust {

class CppTranspiler;

/// Один операнд вызова выбранного пользовательского оператора: узел + цель приведения
/// (INVALID — без приведения). Единый вход `emitUserOperatorCall` ([fact.owner]/[fact.single-derivation]).
struct OperatorCallOperand {
    const AstNodeBase* node = nullptr;
    TypeId castTarget = INVALID_TYPE_ID;
};

class ExprEmitter {
  public:
    explicit ExprEmitter(CppEmitContext& ectx, CppTranspiler& driver)
    : m_ectx(ectx)
    , m_driver(driver) {}
    /// Подставить материализованное значение вместо повторного выражения узла.
    bool emitSubstitutedExpr(const AstNodeBase* node);
    void emitBinaryOpRaw(const Binary& binary_node);
    void emitBinaryOperand(const AstNodeBase* operand, TypeId operandType, TypeId castType);
    void emitBinaryStmtOrExpr(const Binary& binary_node);
    /// Оператор сравнения типов (<~ / ~~ / ~~~): статическая свёртка → true/false.
    void emitTypeCheckOp(const Binary& n);
    /// Динамический номинальный каст `~>`: static (элизия) или runtime `:Any` (провал → std::bad_cast).
    void emitCastOp(const Binary& n);
    /// `a ?? b` — coalescing `Optional<T>`: вычисление левого один раз, значение либо правый операнд.
    void emitCoalesce(const Binary& n);
    /// ЕДИНАЯ форма однократного вычисления левого операнда во IIFE — coalescing `??`, безопасный
    /// доступ `?.` и динамический каст `~>`/`~>?`: `([&]{ ->RET } { auto&& TMP = (LEFT); MIDDLE }())`.
    /// `middle` дописывает тело (обращается к временной по имени `tmp`); пустой `retType` — без явного
    /// типа возврата. Гарантирует вычисление операнда РОВНО один раз (временная вместо повторной
    /// генерации выражения). Тип возврата/имя временной задаёт вызывающий.
    void emitSingleEval(const AstNodeBase* left, std::string_view tmp, std::string_view retType, const std::function<void()>& middle);
    void visit_Attr(const Sequence&);
    void visit_Parameter(const Parameter&);
    void visit_TemplateParam(const TemplateParam&);
    void visit_Capture(const Capture&);
    void visit_PositionalArgument(const CallArgument&);
    void visit_NamedArgument(const CallArgument&);
    void visit_DictElement(const ElementMember&);
    void visit_VariantMember(const ElementMember&);
    void visit_EnumMember(const ElementMember&);
    void visit_EnumMemberList(const Sequence&);
    void visit_TypeSetMember(const TypeSetMember&);
    void visit_LastResultRef(const SystemRefExpr&);
    void visit_ParentRef(const SystemRefExpr&);
    void visit_ArgsDictRef(const SystemRefExpr&);
    /// `$0` — текущий объект: эмитит выражение приёмника (`(*this)`).
    void visit_SelfExpr(const SelfExpr&);
    /// Синтаксическая ссылка `$N` обязана быть разрешена семантикой до кодогена.
    void visit_ArgRefExpr(const ArgRefExpr&);
    /// `:$0` — значение рантайм-дескриптора текущего объекта (`typeid(*this)`).
    void visit_ContextTypeValue(const ContextTypeValue&);
    /// Значение `:MetaInfo` отражаемого типа (`trust::MetaInfo{ TypeId, "Name" }`).
    void visit_TypeInfoRef(const TypeInfoExpr&);
    void visit_AssignOp(const Binary& n);
    void visit_AppendStmt(const Binary& n);
    void visit_MathOp(const Binary& n);
    void visit_IncDecOp(const Binary& n);
    void visit_BitwiseOp(const Binary& n);
    void visit_CompareOp(const Binary& n);
    void visit_LogicalOp(const Binary& n);
    /// `a ?? b` — coalescing `Optional<T>`: значение левого (если есть) либо правый операнд.
    void visit_CoalesceOp(const Binary& n);
    /// Динамический номинальный каст `~>`/`~>?`: static-элизия либо runtime `:Any`-каст.
    void visit_CastOp(const Binary& n);
    bool emitDictElementAccess(const Binary& n);
    void visit_MemberAccess(const Binary& n);
    void visit_SafeField(const Binary& n);
    /// `<typeCpp>::<memberCpp>` (+ `(args)` при вызове): единая точка тип-уровневого доступа
    /// к члену (enum/variant/статический член нативного класса).
    void emitTypeQualifiedMember(const std::string& typeCpp, std::string memberCpp, const CallExpr* call);
    /// Статический член нативного класса: C++-имя владельца (с типовыми аргументами) и его
    /// `@[include@]` (on-use) по факту `m_nativeOwner` объявления-цели.
    void emitNativeStaticMember(TypeId owner, std::string_view trustName);
    void visit_ArrayAccess(const Binary& n);
    /// Единая эмиссия оператора индексации `[]`: тип объявил `_getitem_`; форму целевого
    /// C++-доступа (`(obj).at(...)` / `(obj)[...]` / `(obj)(...)`) задаёт native-привязка ([target.facts-owner]).
    void emitSubscriptAccess(const Binary& n, TypeId objectType);
    void emitTupleElementAccess(const Binary& n);
    void visit_IntLiteral(const Literal& n);
    void visit_RationalLiteral(const Literal& n);
    void visit_StrChar(const Literal& n);
    void visit_StrWChar(const Literal& n);
    void visit_StrTChar(const Literal& n);
    void visit_StrChar8(const Literal& n);
    void visit_StrChar16(const Literal& n);
    void visit_StrChar32(const Literal& n);
    /// C++-литерал строки семейства с префиксом (пустой — std::string) и экранированием тела.
    void emitStringLiteral(std::string_view prefix, const Literal& n);
    void visit_FloatLiteral(const Literal& n);
    void visit_ContextMacro(const ContextMacro&);
    void visit_EmbedExpr(const RawText& n);
    void visit_Document(const RawText& n);
    void visit_Ident(const IdentName& n);
    void visit_AwaitExpr(const AwaitExpr& n);
    void visit_TypeName(const IdentType& n);
    void visit_CallExpr(const CallExpr& n);
    /// Единый вход понижения аргумента печати: языковой тип (enum/variant/record) отдаёт текстовую
    /// форму через `trust::printArg` (член `toString()` по статической рефлексии); прочие типы —
    /// без изменений (свой std::formatter). Зависит только от статического типа аргумента, поэтому
    /// применим и к вложенному типу шаблон-владельца (без C++-имени).
    void emitPrintArg(const AstNodeBase* value);
    /// Печать ЗНАЧЕНИЯ записи единым входом БЕЗ члена класса: публичные поля рендерятся по
    /// статической рефлексии в точке печати (доступ к публичным полям на сайте печати разрешён);
    /// приватные — `_` (недоступны в рантайме) + предупреждение. Тело класса НЕ меняется.
    void emitRecordPrintValue(const AstNodeBase* value, TypeId recId);
    /// Печать ЗНАЧЕНИЯ контейнера записей (`Array<Rec>`/`Vector<Rec>`/`Optional<Rec>`): элементы
    /// рендерятся тем же инлайн-входом, что и прямой аргумент-запись, по статической рефлексии
    /// (нативный range-форматтер невозможен — нет `std::formatter<запись>`).
    void emitRecordContainerPrintValue(const AstNodeBase* value, TypeId elemType, bool isOptional);
    /// Единое предупреждение: запись печатается только по публичным полям (приватные → `_`).
    void reportPrivateFieldsWarning(MapperRange range, TypeId recId);
    /// Выражение `std::string` `{f=value, ...}` для значения `var` типа `recId` (рекурсия по вложенным
    /// записям); `depth` — уникальность имён временных замыканий. true — есть приватные поля.
    bool emitRecordStringExpr(TypeId recId, const std::string& var, int depth);
    /// Аргументы вызова печати (`_print_`/`_eprint_`): первый аргумент — форматная строка (без понижения),
    /// остальные — через `emitPrintArg`. Включает закрывающую ')'.
    void emitPrintCallArgs(const CallExpr& call);
    void visit_VarRef(const AstNodeAttr&);
    void visit_ArrayInit(const DictLiteralNode& n);
    void emitArrayLiteral(const DictLiteralNode& n, QualType arrayType);
    void emitTensorLiteral(const DictLiteralNode& n, QualType tensorType);
    /// Одиночный операнд-источник объявленной конверсии в тензор (строка/Dict/Tensor) в
    /// `:Tensor(expr)`-конструкции; nullptr — не конструкция-конверсия (список значений).
    [[nodiscard]] const AstNodeBase* tensorConversionOperand(const DictLiteralNode& n) const;
    /// Эмиссия `:Tensor(expr)`-конверсии: строка/Dict -> фабрика провайдера, Tensor -> as-is + reshape.
    void emitTensorConversion(const DictLiteralNode& n, const AstNodeBase* operand);
    void visit_DictLiteral(const DictLiteralNode& n);
    void visit_Tuple(const DictLiteralNode& n);
    void visit_RangeExpr(const RangeExpr& node);
    void emitDictLiteralBody(const DictLiteralNode& n);
    void emitTypedConstruction(const DictLiteralNode& n);
    void emitTypedDictValue(const AstNodeBase* valueNode, QualType state);
    void visit_RefMakeExpr(const RefMakeExpr&);
    void visit_RefTakeExpr(const RefTakeExpr&);

    /// Печать `<T1, T2, ...>` по инстанцированным типовым аргументам — единый рендер для `CallExpr`
    /// и адреса generic-функции `&name<targs>`. Пустой список — ничего не печатает.
    void emitTemplateTypeArgList(std::span<const TypeId> args);

    /// Печать `<...>` по ЯВНОМУ AST-списку шаблонных аргументов (`:f<...>`): value-аргументы —
    /// выражения, типовые — имена типов. false — имя типа не отрендерено (placeholder уже выведен).
    [[nodiscard]] bool emitExplicitTemplateArgList(const std::vector<TemplateArg>& args, const FuncDecl& callee);
    void visit_RefLockExpr(const Sequence&);
    void visit_RefLockDeref(const Sequence&);
    void visit_Ellipsis(const Sequence&);
    void visit_Filling(const Sequence&);
    /// ЕДИНАЯ эмиссия аргументов вызова (функции И метода) - включая закрывающую ')'. Семейство
    /// многоточия (`... expr ...`/`...`) раскрыто (МАТЕРИАЛИЗОВАНО) семантикой, поэтому кодоген
    /// видит обычный список аргументов. Одна реализация для visit_CallExpr и вызовов методов.
    void emitCallArgs(const CallExpr& call, std::string_view defaultScope = {}, std::size_t startSlot = 0);
    /// Значения аргументов вызова через ", " (без открывающей/закрывающей скобок).
    /// Единая точка для обычных вызовов и конструкторов (native/record template).
    void emitCallArgValues(const CallExpr& call, std::string_view defaultScope = {}, std::size_t startSlot = 0);
    /// Вызов `callee(args)` с опциональной защитой стека: `(guard(), callee(args))`.
    void emitGuardedCall(const std::optional<std::string>& guard, std::string_view callee, const CallExpr& n);
    /// Значения-элементы контейнера через ", " (пустые пропускаются).
    void emitCommaSeparatedExprs(const std::vector<const AstNodeBase*>& values);
    void emitIntrinsic(IntrinsicId id, const CallExpr& call);

    /// Перегруженный пользовательский оператор: explicit-форма с приведением операндов к
    /// объявленным типам параметров. Выбор сделан СЕМАНТИКОЙ; кодоген только связывает сигнатуру.
    void emitOperatorDispatch(const Binary& binary_node);
    /// Единая эмиссия вызова оператора ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): member -> `((receiver).op(args))`, free ->
    /// `(ns::op(args))`. Приведения берутся из материализованных `CallResolution::argumentCasts`.
    void emitUserOperatorCall(std::string_view symbol, const CallSelection& selection, std::span<const OperatorCallOperand> args);
    /// Trust-namespace объявления выбранного оператора (по `DeclId`).
    [[nodiscard]] std::string_view operatorNamespacePath(const CallSelection& selection) const;
    /// Выбранный свободный оператор — нативный импорт (эмитится инфиксом).
    [[nodiscard]] bool operatorIsNativeImport(const CallSelection& selection) const;

    /// `X []= v` с ОБЪЯВЛЕННЫМ оператором `_appenditem_`: member-вызов `X.<binding>(v)` по привязке
    /// объявления ([target.facts-owner]) — без выбора по виду контейнера.
    void emitDeclaredAppend(const Binary& n);

    /// `X[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_`: member-вызов `(X).<member>(k…, v)`, где
    /// `<member>` проецируется `projectMethodTarget` по `CallSelection.callee` (trust-метод или
    /// native-делегат — один путь; привязка по владельцу не ищется).
    /// привязке объявления ([target.facts-owner]) — insert-on-write без возврата ссылки во внутреннее хранилище.
    void emitDeclaredSetItem(const Binary& n);
    void emitCastOperand(const AstNodeBase* operand, TypeId paramType);
    /// Печатает аргументы вызова с приведениями, материализованными СЕМАНТИКОЙ
    /// (`CallResolution::argumentCasts`); сигнатура здесь не читается.
    void emitCastCallArgs(const CallExpr& call, std::string_view defaultScope = {}, std::size_t startSlot = 0);
    /// Аргументы вызова с приведениями по `argumentCasts` (если семантика их материализовала для всех
    /// аргументов), иначе — простые значения.
    void emitCallArgsWithCasts(const CallExpr& call, std::string_view defaultScope = {}, std::size_t startSlot = 0);

    /// [call.runtime-dispatch]: эмиссия плана закрытого рантайм-выбора (`x.f(args)` при статической неопределённости
    /// типа получателя): генерируемое ветвление по индексу/динамическому типу с вызовами
    /// выбранных реализаций; при статической определённости не вызывается.
    void emitRuntimeDispatch(const Binary& n, const CallExpr& call);

    /// Именованная агрегатная конструкция `Type{.field = value, ...}` (C++20 designated
    /// initializers); пропущенные поля (value=nullptr) не печатаются (default-инициализатор поля).
    void emitAggregateInit(std::string_view typeCpp, std::span<const BoundArgument> boundArguments, TypeId typeId);

  private:
    /// Подставленный default-аргумент: вызов аксессора объявления (`scope::<accessor><T...>()`).
    void emitDefaultAccessorArg(const BoundArgument& arg, const CallExpr& call, std::uint32_t parameterIndex, std::string_view defaultScope);
    /// True, если для этого бинарного узла активна детекция целочисленного переполнения:
    /// поведенческий флаг -foverflow-check включён И семантика пометила узел как контролируемую
    /// знаковую машинную арифметику (Binary::m_overflowCheck == true). Узел вне класса
    /// (isOverflowCheckableOp == false) или признак false (unsigned wrap, BigInteger/Rational,
    /// не-целые) - проверка не ставится. Классификацию владеет СЕМАНТИКА;
    /// кодоген группы типов не определяет. Диапазон - тип ПРИЁМНИКА: value-позиция ->
    /// commonType, составное присваивание -> тип ячейки (``&lhs``).
    bool overflowCheckArith(const Binary& binary_node);

    /// Эмитит проверяемую арифметику (+,-,*,+=,-=,*=) с детекцией переполнения через
    /// встроенный __builtin_*_overflow: value-позиция (+,-,*) - лямбда-IIFE с локальной
    /// T __r; составное присваивание (приёмник-адрес = lhs) - __builtin_*_overflow(lhs,rhs,&lhs)
    /// ? throw : lhs (без лямбды/временных). На переполнение - throw std::overflow_error.
    void emitCheckedArith(const Binary& binary_node);

    /// Защищённое целочисленное деление (`//` / `//=`): проверки деления на ноль и INT64_MIN/-1.
    void emitCheckedDiv(const Binary& binary_node, bool compoundAssign);

    /// Эмитит инкремент/декремент (`++x`/`x++`/`--x`/`x--`): префикс -> новое значение
    /// (`x += 1`/`x -= 1`), постфикс -> старое (материализуется низкоуровневой C++-лямбдой).
    /// Контроль переполнения (±1) - как у +=/-= (Binary::m_overflowCheck).
    void emitIncDec(const Binary& binary_node);

    /// Эмитит встроенные строковые операторы `+` (конкатенация) и `*`/`*=` (повторение через
    /// рантайм-примитив `trust::str_repeat`). Строковый операнд и счётчик определяются по типам
    /// (порядок любой); строковые ЛИТЕРАЛЫ оборачиваются в свой C++-тип (иначе `"-" + "-"` —
    /// арифметика указателей, а `trust::str_repeat("-", n)` — вывод `char[N]`). `*=` —
    /// `s = trust::str_repeat(s, n)`. Семантику операторов владеет `BinaryTyper::typeStringBinary`.
    void emitStringBinary(const Binary& binary_node);

    /// Вставка проверки свободного места на стеке ПЕРЕД вызовом функции, помеченной атрибутом
    /// @[stack_check@] (режим --stack-check != off). Возвращает C++-вызов
    /// проверки (напр. "trust::stack_check::check_stack_limit()"); `std::nullopt` — функция не
    /// защищена либо режим off (пустая строка сентинелом отсутствия не является, [diag.fail-closed]).
    /// Вызов оборачивается в comma-выражение `(check(), call)` в visit_CallExpr. Резолвит callee
    /// по накопленному при эмиссии реестру объявлений (`CppEmitContext::m_declFacts.stackCheck`).
    std::optional<std::string> stackCheckExpr(const CallExpr& n);

    /// Обработка ОТДЕЛЬНЫХ функций контроля стека (`%stack_check`, `%stack_check_limit`, `%set_reserve`,
    /// `%set_reserve_functions`) - явных вызовов в коде (в отличие от атрибутов, которые вставляются
    /// автоматически перед каждым вызовом помеченной функции). Возвращает true, если вызов обработан.
    bool handleStackCheckNative(const CallExpr& n);

    /// trust_stack_check_set_limit(f1, f2, ...) -> set_limit({адреса}) для m_stack_limit.
    void emitSetLimitFunctions(const CallExpr& n);

    /// Единая форма bound-аргументов для кодогена (CallExpr, `:T(...)`, `[]`): аргументы в слотах
    /// параметров (с позиции 0 — неявный объект в `boundArguments` не входит), материализованные
    /// цели приведений и типовые аргументы аксессоров.
    struct BoundArgumentSite {
        std::span<const BoundArgument> bound;
        std::span<const TypeId> argumentCasts;
        std::span<const TypeId> templateArguments;
        std::string_view defaultScope;
    };
    /// Аргумент-значение с приведением к цели (Any/TypeSet — носителем, иначе cast).
    void emitCastBoundValue(const AstNodeBase* value, TypeId castTarget);
    /// Подставленный default-аргумент вызова: вызов аксессора объявления (либо уже вычисленный
    /// локальный `__def*`, если слот материализован в lambda-IIFE зависимых defaults).
    /// `parameterIndex` — индекс параметра объявления (без префикса-получателя явной формы).
    void emitBoundDefaultSlot(const BoundArgumentSite& site, std::size_t parameterIndex);
    /// Позиция default-аксессора вызова (область видимости аксессора по callee/получателю).
    std::string callDefaultScope(const CallExpr& n);
    /// Проекция C++-имени выбранной свободной функции по `DeclId` (native — target-факт
    /// объявления, trust — `DeclFacts::functionCppNameOf`); `native` управляет печатью template-args.
    struct FreeFunctionCalleeProjection {
        std::string cppName;
        std::string defaultScope;
        bool native = false;
    };
    [[nodiscard]] FreeFunctionCalleeProjection projectFreeFunctionCallee(DeclId decl);
    /// Целевая проекция member-вызова: C++-имя/форма (member или свободный делегат) по
    /// владельцу и целевому контракту (`MethodDelegates`), [target.facts-owner]/[call.single-entity-and-axes]. `methodDecl` — идентичность
    /// выбранного семантикой метода (`DeclId`, валидна и для синтетических/builtin-вызовов):
    /// имя-ключ берётся из объявления (`DeclNodeIndex`) либо из целевого факта `DeclCppFacts`;
    /// `methodOwner` — владелец объявления (`MethodRef::owner`), нужен для делегата унаследованного
    /// метода на базе.
    struct MethodTargetProjection {
        std::string callee;
        bool freeForm = false;
    };
    [[nodiscard]] MethodTargetProjection projectMethodTarget(TypeId objType, DeclId methodDecl, TypeId methodOwner = INVALID_TYPE_ID);
    /// ЕДИНАЯ целевая проекция вызова ([call.single-entity-and-axes]): C++-имя callee по выбору семантики (`CallSelection`):
    /// свободная функция/расширение (`DeclFacts`/target-факт), квалифицированный статический член
    /// (`<Type>::<member>` по `selection.methodOwner`), неявный вызов метода типа-тела.
    struct CalleeProjection {
        std::string cppName;
        bool native = false;
    };
    [[nodiscard]] CalleeProjection projectCallee(const CallSelection& selection);
    /// Однократное вычисление значений, на которые ссылаются default-выражения: явные аргументы
    /// и default-слоты, от которых зависят другие default (lambda-IIFE). true — тело уже эмитировано.
    bool emitMaterializedBoundDeps(const std::vector<BoundArgument>& bound, const AstNodeBase& node, const std::function<void()>& emitBody,
                                   const std::function<void(std::size_t)>& emitDefaultSlot);
    bool emitCallWithMaterializedDeps(const CallExpr& n);
    /// То же для вызова МЕТОДА (`obj.m(args)`): тело эмитирует `emitBody` с уже подставленными
    /// материализованными значениями (операнды `emitCallArgsWithCasts` читают overrides).
    bool emitMethodWithMaterializedDeps(const CallExpr& call, std::string_view defaultScope, const std::function<void()>& emitBody);
    bool emitSubscriptWithMaterializedDeps(const Binary& n, TypeId objectType);

    CppEmitContext& m_ectx;
    CppTranspiler& m_driver;
    /// Счётчик синтетических временных `x :=: _` (уникальные имена в пределах компиляции).
    uint32_t m_discardCounter = 0;
    /// Временные имена явных аргументов на время эмиссии тела IIFE зависимого default.
    std::unordered_map<const AstNodeBase*, std::string> m_argOverrides;
    /// Узел, для которого IIFE уже строится (внутренняя эмиссия тела не оборачивается повторно).
    const AstNodeBase* m_wrapSkipNode = nullptr;
    int m_wrapDepth = 0;
};

} // namespace trust
