#pragma once

// Типизатор контейнерных литералов: Dict/Array/Tensor/Range, вывод элементного типа,
// формы/размерности и доступ к элементам. Выделен из ExprTyper как отдельная зона
// ответственности.

#include "semantic/typer/typer_base.hpp"
#include <cstdint>
#include <vector>

namespace trust {

class ContainerTyper : public TyperBase {
  public:
    ContainerTyper(AnalysisContext& actx, NameResolutionPass& core)
    : TyperBase(actx, core) {}

    void analyzeDictLiteral(Sequence& dict_node);
    void analyzeArrayInit(DictLiteralNode& node);
    void analyzeTensorInit(DictLiteralNode& node, TypeId target);
    /// ЕДИНСТВЕННЫЙ владелец сведения множества элементов к общему типу ([fact.single-derivation]): если множество
    /// сводится — общий тип, иначе INVALID (нет общего типа). Классификация — по Group.
    /// `literal` — узел ЛИТЕРАЛА коллекции (для диагностики смешения семейств; nullptr — контекст
    /// не литерала: enum/destructuring, где набор значений не является элементами коллекции).
    TypeId resolveUnionType(const std::vector<TypeId>& types, ScalarWidthPolicy policy, const AstNodeBase* literal) const;
    void analyzeRangeExpr(RangeExpr& range_node);
    void coerceArrayInitToTarget(DictLiteralNode& node, TypeId targetType);
    /// Target-directed материализация литералов-массивов в аргументах вызова к выбранной
    /// сигнатуре `funcSig` (позиционные или bound-аргументы): только для ArrayInit-узлов.
    void materializeCallArrayLiterals(const CallExpr& call, TypeId funcSig);
    int64_t dictSizeOf(const AstNodeBase* obj) const;
    QualType dictElementType(const AstNodeBase* valueNode) const;
    std::vector<QualType> dictElementTypes(const AstNodeBase* src) const;
    TypeId naturalRuntimeType(TypeId nominal) const;
    TypeId dictFieldTypeOf(const Binary& access) const;
};

} // namespace trust
