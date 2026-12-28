#pragma once

// Компонент семантики: AccessResolver. Разделяет AnalysisContext с драйвером NameResolutionPass;
// рекурсия/вызовы других компонентов и драйвера идут через NameResolutionPass (friend).

#include "semantic/core/pass.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace trust {

class NameResolutionPass;

class AccessResolver {
  public:
    explicit AccessResolver(AnalysisContext& actx, NameResolutionPass& core)
    : m_actx(actx)
    , m_core(core) {}
    void analyzeAccess(Binary& n);
    void resolveTupleAccess(Binary& n, TypeId tupleType);
    void resolveArrayAccess(Binary& n, TypeId arrayType);
    /// Срез тензора `t[a..b]` (rank-1): результат — Tensor<Elem, [size]>; полуоткрытый `[a, b)`,
    /// тип зависит от данных/shape. Элементный доступ `t[i]`/`t[i,j]` идёт оператором `[]`.
    void resolveTensorSlice(Binary& n, TypeId tensorType);
    /// Индексация пользовательского типа через объявленный оператор `[]`: `a[i]` → C++ `(obj)[idx]`.
    void resolveSubscriptOperatorAccess(Binary& n, TypeId objType);
    /// Индексация СЫРОГО указателя `p[i]` (C-семантика доступа к элементу): прямой непроверяемый
    /// доступ `(p)[i]` (не словарный `.at(i)`); результат — pointee. Сырой указатель (kPtr)
    /// не несёт объявленного `_getitem_`, поэтому словарный путь для него невалиден.
    void resolvePointerSubscriptAccess(Binary& n, TypeId pointerType);
    void handleMethodCall(Binary& n);

  private:
    bool resolveObjectAccess(Binary& n, TypeId leftT);
    /// Fallback перегружаемого `.`: `_dot_(name: std::string): T`, если обычное поле/метод не найдены.
    /// true — узел обработан (успех или диагностика); false — тип не объявляет `_dot_`.
    bool tryDotMemberAccess(Binary& n, TypeId objType, std::string_view memberName);
    /// `obj?.field` (SafeField): объект — `Optional<Record>`, результат — `Optional<тип поля>`.
    void resolveSafeFieldAccess(Binary& n, TypeId leftT);
    void resolveDictAccess(Binary& n);
    /// Срез Array/строка `a[i..j]` → view `std::span<Elem>` (native-шаблон `std::span`,
    /// НЕ владеет буфером; результат — проверяемое представление диапазона).
    void resolveContainerSlice(Binary& n, TypeId containerType);
    /// Валидация элементного доступа к тензору (`t[i]`/`t[i,j]`): ранг и постоянные границы.
    /// Единая тензорная зона; тип результата даёт объявленный `_getitem_`. true — ошибка выдана.
    bool checkTensorElementIndices(const Binary& n, TypeId tensorType);
    /// Статическая проверка ПОСТОЯННОГО индекса по известной размерности контейнера (массив/тензор):
    /// границы проверяются по умолчанию (языковое правило, единое для всех форм доступа `[]`).
    /// true — индекс вне диапазона (диагностика выдана). Динамический индекс — рантайм-проверка.
    bool reportStaticIndexOutOfRange(const Binary& n, TypeId containerType, const AstNodeBase* idxNode);

  private:
    AnalysisContext& m_actx;
    NameResolutionPass& m_core;
};

} // namespace trust
