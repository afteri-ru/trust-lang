#pragma once

// Типизатор вызовов функций: формат-строки, выбор сигнатуры (перегрузки/шаблоны),
// привязка аргументов и многоточие. Выделен из ExprTyper как отдельная зона ответственности.

#include "semantic/typer/typer_base.hpp"

namespace trust {

struct FunctionTypeData;
class ContainerTyper;

class CallTyper : public TyperBase {
  public:
    CallTyper(AnalysisContext& actx, NameResolutionPass& core, ContainerTyper& container)
    : TyperBase(actx, core)
    , m_container(container) {}

    void typeCallNode(CallExpr& call);
    /// Конструктор record-класса (`C(args)`): разрешается ЕДИНЫМ резолвером перегрузок, включая
    /// односимвольные литералы (`C("Z")` → ctor-`Char`) и ковариантность ссылок; выбранная
    /// сигнатура задаёт приведение аргументов (`materializeArgCasts`). Нет подходящего
    /// конструктора — решение остаётся за C++.
    void resolveConstructorCall(CallExpr& call, const Symbol& symbol, TypeId denotedCanonical);
    /// Печатаемое C++-имя ВЫБРАННОЙ перегрузки: если объявление живёт в namespace-области,
    /// текст ссылки нормализуется на `path::name` (+ `moduleRef` для чужого модуля). Нужно для
    /// слияния `using` из разных областей и для алиасов: spelling ссылки не содержит пути.
    void materializeQualifiedCallee(CallExpr& call, const Symbol& symbol, std::size_t chosenIndex);

  private:
    /// Ленивый условный выбор значения (`_iif_`): 3 позиционных аргумента, условие по общим
    /// правилам логического значения, совместимый общий тип ветвей. true — вызов обработан.
    bool typeIifCall(CallExpr& call);
    /// Самоадресация (`shared_from_this()`/`weak_from_this()`): только в методе класса с
    /// `@[enable_shared_from_this@]`; результат — `shared<Self>` / `weak<Self>`.
    void typeSharedFromThisCall(CallExpr& call, std::string_view name, bool weak);
    /// Единый отказ вызова: тип результата INVALID (диагностика уже выдана вызывающим).
    void failCall(CallExpr& call) const;
    /// Вызов TrustLang-функции по имени: набор перегрузок, named/default binding, многоточие,
    /// generic-унификация и метаданные узла. true - вызов обработан (успех или диагностика),
    /// вызывающему нужно вернуться; false - это не вызов TrustLang-функции.
    bool typeTrustFunctionCall(CallExpr& call, const Symbol& symbol, const FuncDecl* decl);
    /// Вызов значения record/native-класса с объявленным `()` (арность/многоточие как у метода).
    /// true - обработка прервана диагностикой; false - оператора нет либо типизация успешна
    /// (общие проверки аргументов выполняются ниже).
    bool typeCallOperator(CallExpr& call);
    /// Вызов статического члена нативного класса: именованные аргументы запрещены,
    /// перегрузка/арность/типы проверяются анализатором, C++-имя не манглируется.
    void typeStaticMemberCall(CallExpr& call, const Symbol& s);
    /// Вызов нативной функции: именованные/default-аргументы запрещены, перегрузки
    /// разрешаются для типа результата (имя символа остаётся нативным).
    /// true — вызов обработан (или диагностирован); false — нет перегрузки, вызывающий
    /// продолжает общий путь типизации.
    bool typeNativeCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl);
    /// Проверка формат-вызова по @[format("<archetype>", [strIdx], [firstToCheck])@]:
    /// архетип printf/format (явный контракт объявления; индексы 1-based, дефолты 1/2).
    void checkFormatArgs(CallExpr& call);
    /// `@print` (runtime-символ _print_): форматная строка std::format — только StrChar/StrWChar;
    /// аргументы проверяются статически (единый format_check).
    void checkPrintFormatFamily(CallExpr& call);
    /// Строковый литерал-вызов (`"..."(args)`): способ printf/format — явный атрибут на литерале
    /// либо по содержимому; авто-атрибут на CallExpr; named→позиционные индексы (`formatString`).
    void checkFormatStringArgs(CallExpr& call);
    /// Вызов ЗНАЧЕНИЯ функционального типа (`f(...)` где `f` — переменная/параметр
    /// `std::function`): арность/типы/`...` проверяются анализатором по FunctionTypeData.
    /// `directLambda` — немедленный inline-вызов `( lambda )(args)`: его default-значения
    /// доступны (в отличие от `std::function`, где они стёрты).
    void checkFunctionValueCall(CallExpr& call, const FunctionTypeData& fd, const FuncDecl* directLambda = nullptr);
    /// Вызов GENERIC-значения (generic-лямбда / значение generic-функционального типа): вывод
    /// типовых параметров унификацией, инстанцирование эффективной сигнатуры. Именованные/default/
    /// многоточие не поддержаны. true — вызов обработан (успех либо диагностика).
    bool typeGenericCallable(CallExpr& call, TypeId signature, const FuncDecl* directLambda);
    void analyzeCallFilling(CallExpr& call);

    ContainerTyper& m_container;
};

} // namespace trust
