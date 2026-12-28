#pragma once

// Компонент семантики: DeclAnalyzer — фасад анализа объявлений. Объявления переменных,
// функций и деструктуризации делегируются профильным анализаторам; типы (typedef/enum/
// variant/record/class) остаются зоной ответственности фасада и его type-файлов.

#include "semantic/core/pass.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/ast_nodes.hpp"
#include "types/inheritance.hpp"
#include "types/type_id.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class NameResolutionPass;
class VarDeclAnalyzer;
class FuncDeclAnalyzer;
class DestructureAnalyzer;

class DeclAnalyzer {
  public:
    explicit DeclAnalyzer(AnalysisContext& actx, NameResolutionPass& core);
    ~DeclAnalyzer();

    void analyzeVarDecl(VarDecl& var_node);
    void analyzeTypeDecl(Binary& binary_node);
    /// Определение ранее объявленного типа `Name = %cpp { ... };` (TermID::TYPE_DEFINE).
    void analyzeTypeDefine(Binary& binary_node);
    void analyzeEnumDecl(Binary& binary_node);
    void analyzeVariantDecl(Binary& binary_node);
    void analyzeRecordDecl(Binary& binary_node);
    void analyzeFuncDecl(FuncDecl& func_node);
    void validateFuncDefaults(const FuncDecl& func_node);
    /// Анализ/валидация default-выражений параметров интерфейсного объявления (native-метод/
    /// конструктор), которое не проходит общий `analyzeNode`: открывает временный function-скоуп
    /// с параметрами и типизирует default-выражения. No-op, если default-ов нет.
    void analyzeCallableDefaults(FuncDecl& func_node);
    /// Пост-телесная проверка потоковых атрибутов (`@[thread@]`/`@[thread_safe@]`, см.
    /// semantic/ref/thread_check.hpp): параметры-типы уже разрешены.
    void validateThreadAttrs(const FuncDecl& func_node);
    // Функции объявляются обычным путём; нативный шаблон-ТИП — оператор типа (`<T> Name ::= %cpp { };`).
    /// `ownerModule` — модуль-владелец объявления: для ГЕНЕРИРУЕМОГО класса (`::=`-обёртка) он
    /// публикует интерфейс, поэтому on-use include типа — заголовок этого модуля.
    void analyzeClassDecl(ClassDecl& ncd, ModuleIndex ownerModule, bool importAlias);
    /// Проверка БАЗИСОВ генерируемого/нативного класса (`Name = %cpp, %std::string {...}` / `... , :Base {...}`):
    /// нативное имя — готовый C++-базис, обычное — тип-база (резолвится). Допустимы record-класс,
    /// нативный класс/шаблон ИЛИ класс-исключение (`Group::kExceptions`) — C++-иерархия исключений
    /// объявляется в `.src`. ЕДИНАЯ точка для `=`-реализаций builtin, `::=` и `::-`; ошибки НЕ прерывают
    /// анализ. Возвращает разрешённые базы (для регистрации `setBaseClasses`).
    std::vector<BaseClass> validateClassBases(ClassDecl& ncd, std::string_view typeName);
    void declareFuncParams(FuncDecl& func_node);
    void analyzeLambdaCaptures(FuncDecl& func_node);
    void analyzeDestructure(DestructureDecl& node);

  private:
    AnalysisContext& m_actx;
    NameResolutionPass& m_core;

    /// RHS-имя типа (`T` / `:T`) → TypeId цели алиаса. ОБЩАЯ точка `::=` (новый номинальный
    /// тип) и `=` (второе имя существующего типа). INVALID_TYPE_ID - RHS не имя типа либо цель
    /// не разрешилась (диагностика выдана). `opSpelling` попадает в текст диагностики.
    TypeId resolveAliasTargetType(const AstNodeBase& right, std::string_view opSpelling);

    /// Регистрация нативного класса (`ClassDecl`) как trust-типа и материализация имени `left`
    /// (единственный путь для `::=`-импорта и `::-`-импорта нативного класса).
    void analyzeNativeClassDecl(Binary& binary_node, ClassDecl& ncd, std::string_view typeName, bool importAlias);

    std::unique_ptr<VarDeclAnalyzer> m_var;
    std::unique_ptr<FuncDeclAnalyzer> m_func;
    std::unique_ptr<DestructureAnalyzer> m_destructure;
};

} // namespace trust
