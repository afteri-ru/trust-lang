#pragma once

// Типизатор вызовов функций: формат-строки, выбор сигнатуры (перегрузки/шаблоны),
// привязка аргументов и многоточие. Выделен из ExprTyper как отдельная зона ответственности.

#include "semantic/typer/typer_base.hpp"
#include "types/call/overload_resolve.hpp"

#include <cstdint>
#include <string_view>

namespace trust {

struct FunctionTypeData;
struct ExtensionReceiverRejection;
struct ExtensionCandidateSet;
struct CallOutcome;
class ContainerTyper;

class CallTyper : public TyperBase {
  public:
    CallTyper(AnalysisContext& actx, NameResolutionPass& core, ContainerTyper& container)
    : TyperBase(actx, core)
    , m_container(container) {}

    void typeCallNode(CallExpr& call, TypeId expectedReturn = INVALID_TYPE_ID);

    /// Результат попытки разрешить `x.f(y)` как вызов свободной функции/расширения (R65).
    enum class ExtensionCallState : std::uint8_t { kNoCandidate, kFailed, kResolved };
    /// Лексический поиск свободной функции `memberName` (включая namespace-суженное имя
    /// `<Type>::memberName`, если оно видимо) с получателем в первом параметре. При успехе
    /// материализует единственный факт формы вызова на `call` (freeExtension*) и факты
    /// сигнатуры/аргументов; при неуспехе либо не находит кандидата, либо выдаёт диагностику.
    /// `receiverRejection` (out): видимый кандидат, отклонённый только конверсией получателя —
    /// диагностируется вызывающим ПОСЛЕ fallback'ов (`_dot_`, рантайм-выбор R67).
    ExtensionCallState typeExtensionCall(Binary& memberCall, CallExpr& call, std::string_view memberName, TypeId receiverType, TypeId expectedReturn,
                                         ExtensionReceiverRejection* receiverRejection);
    /// Заполнить факт выбора свободного расширения (R65/R68): выбор уже сделан (identity/effective
    /// сигнатура/bindings). Единая точка заполнения для extension-only пути и единого резолва
    /// `x.f(y)` (member ∪ extension). Возвращает тип результата (INVALID — не материализован).
    TypeId finishCall(CallExpr& call, const CallOutcome& out, std::vector<BoundArgument> boundNodes);

    /// Конструктор record-класса (`C(args)`): разрешается ЕДИНЫМ резолвером перегрузок, включая
    /// односимвольные литералы (`C("Z")` → ctor-`Char`) и ковариантность ссылок; выбранная
    /// сигнатура задаёт приведение аргументов (`materializeArgCasts`). Нет подходящего
    /// конструктора — решение остаётся за C++.
    void resolveConstructorCall(CallExpr& call, const Symbol& symbol, TypeId denotedCanonical, TypeId targetType = INVALID_TYPE_ID);
    /// Вызов значения функционального типа (`f(...)` где `f` — переменная/параметр/результат
    /// перегружаемого `.`): арность/типы/`...` проверяются анализатором по FunctionTypeData.
    /// `directLambda` — немедленный inline-вызов `( lambda )(args)`: его default-значения
    /// доступны (в отличие от `std::function`, где они стёрты). `callOperator` — идентичность
    /// объявленного call-operator'а (lambda/closure `DeclId` либо builtin call-operator типа `:Function`).
    void typeFunctionValueCall(CallExpr& call, const FunctionTypeData& fd, const FuncDecl* directLambda = nullptr, DeclId callOperator = {},
                               TypeId callOperatorSignature = INVALID_TYPE_ID);

  private:
    /// Ленивый условный выбор значения (`_iif_`): 3 позиционных аргумента, условие по общим
    /// правилам логического значения, совместимый общий тип ветвей. true — вызов обработан.
    bool typeIifCall(CallExpr& call);
    /// Самоадресация (`shared_from_this()`/`weak_from_this()`): только в методе класса с
    /// `@[enable_shared_from_this@]`; результат — `shared<Self>` / `weak<Self>`.
    void typeSharedFromThisCall(CallExpr& call, std::string_view name, bool weak);
    /// Явная смена вида владения (`to_shared(u)` promote / `to_unique(s)` demote): один аргумент,
    /// правило допустимости — таблица `RefType × операция`; результат — ref-обёртка целевого вида
    /// (источник опустошается на рантайме; неявные конверсии между осями запрещены).
    void typeOwnershipConversionCall(CallExpr& call, std::string_view name, bool toShared);
    /// Единый отказ вызова: тип результата INVALID (диагностика уже выдана вызывающим).
    void failCall(CallExpr& call) const;
    /// `_iif_`/`_sizeof_`/`_alignof_`/`shared_from_this`/`to_shared`/... — встроенные компиляторные
    /// операции (категория callee — запись `Callable`, R68). true — вызов обработан.
    bool typeIntrinsicCall(CallExpr& call);
    /// Явная функциональная форма instance-метода `X::m(x, args)` (R65). true — обработан.
    bool typeQualifiedInstanceCall(CallExpr& call, TypeId expectedReturn);
    /// Неявный вызов метода своего типа из тела (`m(args)`) — член скрывает внешнее имя (R65).
    /// true — вызов обработан.
    bool typeImplicitMemberCallIfAny(CallExpr& call, TypeId expectedReturn);
    /// Вызов TrustLang-функции по имени: набор перегрузок, named/default binding, многоточие,
    /// generic-унификация и метаданные узла. true - вызов обработан (успех или диагностика),
    /// вызывающему нужно вернуться; false - это не вызов TrustLang-функции.
    bool typeTrustFunctionCall(CallExpr& call, const Symbol& symbol, const FuncDecl* decl, TypeId expectedReturn = INVALID_TYPE_ID);
    /// Вызов значения record/native-класса с объявленным `()` (арность/многоточие как у метода).
    /// true - обработка прервана диагностикой; false - оператора нет либо типизация успешна
    /// (общие проверки аргументов выполняются ниже).
    bool typeCallOperator(CallExpr& call, const Symbol* calleeSymbol);
    /// Вызов статического члена нативного класса: именованные аргументы запрещены,
    /// перегрузка/арность/типы проверяются анализатором, C++-имя не манглируется.
    void typeStaticMemberCall(CallExpr& call, const Symbol& s, TypeId expectedReturn = INVALID_TYPE_ID);
    /// Вызов нативной функции: именованные/default-аргументы запрещены, перегрузки
    /// разрешаются для типа результата (имя символа остаётся нативным).
    /// true — вызов обработан (или диагностирован); false — нет перегрузки, вызывающий
    /// продолжает общий путь типизации.
    bool typeNativeCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl, TypeId expectedReturn = INVALID_TYPE_ID);
    /// Проверка формат-вызова по @[format("<archetype>", [strIdx], [firstToCheck])@]:
    /// архетип printf/format (явный контракт объявления; индексы 1-based, дефолты 1/2).
    /// `sym` — уже разрешённый символ callee (однократный `resolveSimple`).
    void checkFormatArgs(CallExpr& call, const Symbol* sym);
    /// `@print` (runtime-символ _print_): форматная строка std::format — только StrChar/StrWChar;
    /// аргументы проверяются статически (единый format_check).
    void checkPrintFormatFamily(CallExpr& call);
    /// Строковый литерал-вызов (`"..."(args)`): способ printf/format — явный атрибут на литерале
    /// либо по содержимому; авто-атрибут на CallExpr; формат-строка материализуется аргументом 0
    /// (`boundArguments`, named→позиционные индексы переписывают текст литерала), callee — выбранная
    /// функция форматирования с валидной сигнатурой.
    void checkFormatStringArgs(CallExpr& call);
    /// Вызов GENERIC-значения (generic-лямбда / значение generic-функционального типа): вывод
    /// типовых параметров унификацией, инстанцирование эффективной сигнатуры. Именованные/default/
    /// многоточие не поддержаны. true — вызов обработан (успех либо диагностика).
    bool typeGenericCallable(CallExpr& call, TypeId signature, const FuncDecl* directLambda, TypeId expectedReturn = INVALID_TYPE_ID, DeclId callOperator = {});
    /// Многоточие в аргументах (`... expr ...`/`...`); `sym` — уже разрешённый символ callee.
    void analyzeCallFilling(CallExpr& call, const Symbol* sym);

    ContainerTyper& m_container;
};

} // namespace trust
