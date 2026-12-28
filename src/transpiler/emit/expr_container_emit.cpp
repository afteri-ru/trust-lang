// ExprEmitter: Контейнерные литералы (массив/словарь/кортеж/тензор), доступ по индексу и
// типизированные конструкции.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ast/value_state.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "target/target.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"
#include "types/type/ref_operation.hpp"
#include "types/names.hpp"
#include "types/tensor_source.hpp"
#include "types/types.hpp"
#include "transpiler/emit/diag.hpp"
#include "sourcemap/mapper.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

// Динамический доступ по индексу: d[expr].
void ExprEmitter::visit_ArrayAccess(const Binary& n) {
    if (n.tupleIndex >= 0) {
        emitTupleElementAccess(n);
        return;
    }
    // Срез Array/строка `a[i..j]` → view `std::span<Elem>`: `trust::seq_slice((obj), start, stop)`
    // (проверяемый, не владеет буфером; view-семантика Rust/Go).
    if (n.lhsType.getTypeId() != INVALID_TYPE_ID &&
        (m_ectx.m_services.readTypes().store().isArrayType(n.lhsType.getTypeId()) ||
         m_ectx.m_services.readTypes().store().isStringType(n.lhsType.getTypeId())) &&
        isRangeIndexAccess(n)) {
        const AstNodeBase* idxNode = !n.m_indices.empty() ? n.m_indices.front().get() : n.m_right.get();
        const auto& range = static_cast<const RangeExpr&>(*idxNode);
        m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kSeqSlice);
        m_ectx.append(std::string(runtimeSymbolName(RuntimeSymbolId::kSeqSlice)) + "(");
        if (n.m_left) {
            m_driver.emitExpr(n.m_left.get());
        }
        m_ectx.append(", ");
        m_driver.emitExpr(range.start().get());
        m_ectx.append(", ");
        m_driver.emitExpr(range.stop().get());
        m_ectx.append(")");
        return;
    }
    // Срез тензора `t[a..b]` (rank-1): `(obj).slice(a, b[, step])` — полуоткрытый `[a, b)` (тип
    // результата зависит от shape). Элементный доступ `t[i]`/`t[i,j]` идёт единым оператором `[]`
    // (объявленный `_getitem_`; форма из привязки `%at` → `(t).at(i, j, …)`).
    if (n.lhsType.getTypeId() != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isTensorType(n.lhsType.getTypeId()) && isRangeIndexAccess(n)) {
        const AstNodeBase* idxNode = !n.m_indices.empty() ? n.m_indices.front().get() : n.m_right.get();
        EXPECT(idxNode != nullptr && "tensor slice index node must be present");
        const auto& range = static_cast<const RangeExpr&>(*idxNode);
        if (n.m_left) {
            m_ectx.append("(");
            m_driver.emitExpr(n.m_left.get());
            m_ectx.append(").slice(");
        }
        m_driver.emitExpr(range.start().get());
        m_ectx.append(", ");
        m_driver.emitExpr(range.stop().get());
        if (range.hasStep()) {
            m_ectx.append(", ");
            m_driver.emitExpr(range.step().get());
        }
        m_ectx.append(")");
        return;
    }
    // Расширенный тензорный индекс `t[..., i]`/`t[_, i]`: цепочка базовых шагов (`select`/`unsqueeze`).
    // Разбор осей — ЕДИНЫЙ помощник `expandTensorIndex` (общий с семантикой); здесь только эмиссия
    // C++-формы для каждой оси (Select → `.select`, NewAxis → `.unsqueeze`, Keep → no-op).
    if (n.lhsType.getTypeId() != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isTensorType(n.lhsType.getTypeId())) {
        const auto& dims = m_ectx.m_services.readTypes().store().tensorDimensions(n.lhsType.getTypeId());
        std::vector<TensorIndexSpec> specs;
        std::string idxErr;
        if (!dims.empty() && expandTensorIndex(n, dims.size(), specs, idxErr) && idxErr.empty()) {
            m_ectx.append("(");
            if (n.m_left) {
                m_driver.emitExpr(n.m_left.get());
            }
            m_ectx.append(")");
            std::size_t cur = 0;
            for (const TensorIndexSpec& s : specs) {
                if (s.kind == TensorIndexKind::Select) {
                    m_ectx.append(".select(" + std::to_string(cur) + ", static_cast<int64_t>(");
                    if (s.value != nullptr) {
                        m_driver.emitExpr(s.value);
                    }
                    m_ectx.append("))");
                } else if (s.kind == TensorIndexKind::NewAxis) {
                    m_ectx.append(".unsqueeze(" + std::to_string(cur) + ")");
                    ++cur;
                } else { // Keep
                    ++cur;
                }
            }
            return;
        }
    }
    // Единый оператор индексации `[]`: наличие ВЫБРАННОГО оператора решено семантикой ([fact.owner]/[backend.no-reanalysis]) —
    // кодоген читает `selection.axes` (calleeKind=kOperator; member/free — по `methodOwner`) и НЕ перезапрашивает таблицу методов. Форму целевого
    // C++-доступа задаёт native-привязка ([target.facts-owner]). Dict `[]` — названное исключение: `selection`
    // не устанавливается, идёт словарный путь ниже.
    const TypeId subscriptLhs = n.lhsType.getTypeId();
    // Raw-pointer element access p[i] (C semantics): direct (p)[i] (NOT dict .at()).
    // A raw pointer carries no _getitem_ delegate, so the subscript form (kSubscript) applies.
    if (subscriptLhs != INVALID_TYPE_ID) {
        const std::optional<RefType> refKind = typeRefOf(subscriptLhs);
        if (refOpAllowed(refKind, RefOperation::kSubscript)) {
            emitSubscriptAccess(n, subscriptLhs);
            return;
        }
    }
    if (isOperatorCall(ast::callSiteOf(n).axes())) {
        EXPECT(ast::callSiteOf(n).callee().isValid() && "subscript operator: operator selection has no DeclId ([call.single-entity-and-axes])");
        EXPECT(subscriptLhs != INVALID_TYPE_ID && "operator '[]' emission requires the object type");
        emitSubscriptAccess(n, subscriptLhs);
        return;
    }
    // Тип-контейнер без зарегистрированного `_getitem_` (реализация не загружена) — семантика
    // уже диагностировала ошибку (тихого `.at()`-фоллбэка нет): сюда такой узел не доходит.
    emitDictElementAccess(n);
}

// Единая эмиссия `[]`: `(obj)` + целевая форма. Форма берётся из привязки `_getitem_` ([target.facts-owner]):
// member-method → `(obj).<member>(args)`, subscript → `(obj)[args]`, call → `(obj)(args)`.
// Пользовательский `operator[]` привязки не имеет → подписочная форма по умолчанию.
void ExprEmitter::emitSubscriptAccess(const Binary& n, TypeId objectType) {
    if (emitSubscriptWithMaterializedDeps(n, objectType)) {
        return;
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId canonical = reg.store().desugaredTypeId(objectType);
    const MethodDelegates& delegates = m_ectx.m_services.target().methodDelegates();
    TypeId owner = canonical;
    const std::string* delegate = delegates.findByOwner(owner, op::indexFunctionName());
    if (delegate == nullptr) {
        // Структурный builtin (Array<Elem>/std::basic_string<Elem>/Tensor<...>) не несёт собственной привязки:
        // реализация объявлена на абстрактном типе (`BuiltinRegistry::abstractBuiltinOf`).
        const TypeId abstractId = reg.builtins().abstractBuiltinOf(canonical);
        if (abstractId != INVALID_TYPE_ID) {
            owner = abstractId;
            delegate = delegates.findByOwner(owner, op::indexFunctionName());
        }
    }
    if (delegate == nullptr && reg.store().isNativeTemplateType(canonical)) {
        // Нативный ШАБЛОН (`::- %Cpp<T>`): привязка `_getitem_` объявлена на
        // шаблоне-владельце, а запрос идёт по инстансу — ищем на владельце.
        const TypeId tmpl = reg.store().nativeTemplateOwner(canonical);
        if (tmpl != INVALID_TYPE_ID) {
            owner = tmpl;
            delegate = delegates.findByOwner(owner, op::indexFunctionName());
        }
    }
    // Индексы: мульти-индекс `m_indices` (первый дублируется в `m_right`) либо одиночный `m_right`.
    std::vector<const AstNodeBase*> indices;
    if (!n.m_indices.empty()) {
        indices.reserve(n.m_indices.size());
        for (const auto& idx : n.m_indices) {
            if (idx) {
                indices.push_back(idx.get());
            }
        }
    }
    if (indices.empty() && n.m_right) {
        indices.push_back(n.m_right.get());
    }
    // Приведение индексов к типам параметров выбранной перегрузки: цели материализованы СЕМАНТИКОЙ
    // в `CallResolution::argumentCasts` (единый владелец, как у call/deref); INVALID в слоте = без приведения.
    std::string defaultScope;
    if (ast::callSiteOf(n).hasBoundArguments()) {
        const TypeId canonicalObj = reg.store().desugaredTypeId(objectType);
        if (auto cpp = m_driver.m_names.emitTypeName(canonicalObj)) {
            defaultScope = std::move(*cpp);
        }
    }
    const auto emitIndices = [&]() {
        if (ast::callSiteOf(n).hasBoundArguments()) {
            const BoundArgumentSite site{ast::callSiteOf(n).boundArguments(), ast::callSiteOf(n).argumentCasts(), ast::callSiteOf(n).templateArguments(),
                                         defaultScope};
            for (std::size_t i = 0; i < site.bound.size(); ++i) {
                if (i > 0) {
                    m_ectx.append(", ");
                }
                const BoundArgument& rec = site.bound[i];
                if (rec.isDefault()) {
                    emitBoundDefaultSlot(site, i);
                    continue;
                }
                const std::span<const TypeId> casts = ast::callSiteOf(n).argumentCasts();
                const TypeId castTarget = i < casts.size() ? casts[i] : INVALID_TYPE_ID;
                emitCastBoundValue(rec.value, castTarget);
            }
            return;
        }
        for (size_t i = 0; i < indices.size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            const std::span<const TypeId> casts = ast::callSiteOf(n).argumentCasts();
            if (i < casts.size() && casts[i] != INVALID_TYPE_ID) {
                emitCastOperand(indices[i], casts[i]);
            } else {
                m_driver.emitExpr(indices[i]);
            }
        }
    };
    const SubscriptForm form = delegate != nullptr ? delegates.subscriptFormOf(owner, op::indexFunctionName()) : SubscriptForm::kSubscript;
    // @[inbounds@] на индексаторе - opt-out проверяемой формы: вместо `trust::seq_at((obj), idx)`
    // эмитится прямой непроверяемый доступ `(obj)[idx]` (см. ветку kFreeFunction ниже).
    const bool inboundsIndex = n.has_attr(m_ectx.m_services.attrs(), attr::Inbounds);
    // На нативном типе `[]` с сырым `operator[]` (kSubscript) не проверяет границы; `@[inbounds@]` — явный opt-out.
    const bool nativeOwnerType = reg.store().isNativeClassType(owner) || reg.store().isNativeTemplateType(owner);
    if (nativeOwnerType && form == SubscriptForm::kSubscript && !inboundsIndex) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::IndexUnchecked,
                                 "'[]' lowers to the native unchecked C++ 'operator[]'; bind '_getitem_' to a checked accessor (e.g. '%at ...' or "
                                 "'%seq_at ...') or acknowledge it with '@[inbounds@]'");
    }
    if (form == SubscriptForm::kFreeFunction && !inboundsIndex) {
        // Свободная рантайм-функция индексации (проверяемая, отрицательный отсчёт от конца):
        // `trust::seq_at((obj), idx...)`. Заголовок символа — целевой факт рантайма ([target.facts-owner]).
        m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kSeqAt);
        m_ectx.append(std::string(runtimeSymbolName(RuntimeSymbolId::kSeqAt)) + "(");
        if (n.m_left) {
            m_driver.emitExpr(n.m_left.get());
        }
        m_ectx.append(", ");
        emitIndices();
        m_ectx.append(")");
        return;
    }
    if (n.m_left) {
        m_ectx.append("(");
        m_driver.emitExpr(n.m_left.get());
        m_ectx.append(")");
    }
    switch (form) {
    case SubscriptForm::kMemberMethod:
        m_ectx.append("." + *delegate + "(");
        emitIndices();
        m_ectx.append(")");
        break;
    case SubscriptForm::kSubscript:
    case SubscriptForm::kMultidimSubscript:
        m_ectx.append("[");
        emitIndices();
        m_ectx.append("]");
        break;
    case SubscriptForm::kCall:
        m_ectx.append("(");
        emitIndices();
        m_ectx.append(")");
        break;
    case SubscriptForm::kFreeFunction:
        // Достижимо ТОЛЬКО при @[inbounds@] (иначе - ранний return в ветке seq_at):
        // прямой непроверяемый доступ `(obj)[idx]` (без проверки границ и отрицательного отсчёта).
        m_ectx.append("[");
        emitIndices();
        m_ectx.append("]");
        break;
    }
}
// `X[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_` (insert-on-write): member-вызов по выбранной
// идентичности ([call.single-entity-and-axes]/[target.facts-owner]): C++-имя проецирует `projectMethodTarget` по `CallSelection.callee`
// (trust-метод `_setitem_` и native-делегат `%put` — один путь; поиска привязки по владельцу нет).
// Приведения индексов/значения берём из `CallResolution::argumentCasts` (материализованы семантикой).
void ExprEmitter::emitDeclaredSetItem(const Binary& n) {
    const auto& sub = static_cast<const Binary&>(*n.m_left);
    const TypeId canonical = m_ectx.m_services.readTypes().store().desugaredTypeId(sub.lhsType.getTypeId());
    EXPECT(canonical != INVALID_TYPE_ID && "assignment by subscript: object type must be materialized ([call.single-entity-and-axes])");
    EXPECT(ast::callSiteOf(n).callee().isValid() && "assignment by subscript: resolved operator '_setitem_' has no DeclId ([call.single-entity-and-axes])");
    const MethodTargetProjection target = projectMethodTarget(canonical, ast::callSiteOf(n).callee(), ast::callSiteOf(n).methodOwner());
    EXPECT(!target.freeForm && "assignment by subscript: declared operator '_setitem_' must be a member call");
    const std::string& member = target.callee;
    std::vector<const AstNodeBase*> indices;
    if (!sub.m_indices.empty()) {
        for (const auto& idx : sub.m_indices) {
            if (idx) {
                indices.push_back(idx.get());
            }
        }
    }
    if (indices.empty() && sub.m_right) {
        indices.push_back(sub.m_right.get());
    }
    m_ectx.append("(");
    if (sub.m_left) {
        m_driver.emitExpr(sub.m_left.get());
    }
    m_ectx.append(")." + member + "(");
    bool first = true;
    for (size_t i = 0; i < indices.size(); ++i) {
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        const std::span<const TypeId> casts = ast::callSiteOf(n).argumentCasts();
        if (i < casts.size() && casts[i] != INVALID_TYPE_ID) {
            emitCastOperand(indices[i], casts[i]);
        } else {
            m_driver.emitExpr(indices[i]);
        }
    }
    if (!first) {
        m_ectx.append(", ");
    }
    const size_t valueCastIndex = indices.size();
    const std::span<const TypeId> casts = ast::callSiteOf(n).argumentCasts();
    if (valueCastIndex < casts.size() && casts[valueCastIndex] != INVALID_TYPE_ID) {
        emitCastOperand(n.m_right.get(), casts[valueCastIndex]);
    } else {
        m_driver.emitExpr(n.m_right.get());
    }
    m_ectx.append(")");
}

// Кортеж: `t.name` / `t.0` / `t[idx]` → `std::get<index>(obj)`. Индекс резолвит семантика
// (Binary::tupleIndex). std::get возвращает ссылку на конкретный элемент std::tuple.
void ExprEmitter::emitTupleElementAccess(const Binary& n) {
    m_driver.m_includes.recordRequiredInclude("#include <tuple>");
    m_ectx.append("std::get<");
    m_ectx.append(std::to_string(n.tupleIndex));
    m_ectx.append(">(");
    if (n.m_left) {
        m_driver.emitExpr(n.m_left.get());
    }
    m_ectx.append(")");
}

// namespace
// Литерал массива `[1,2:Int8,3,]` / `[1,2,3,]:Int32` → `std::vector<Elem>{...}` (mut)
// или `std::array<Elem,N>{...}` (константная/фиксированная форма). Тип элемента - единый
// источник семантики: результат анализа ArrayInit (структурный Array<Elem>, resolveCppTypeId).
void ExprEmitter::visit_ArrayInit(const DictLiteralNode& n) {
    if (n.tensorType.getTypeId() != INVALID_TYPE_ID) {
        emitTensorLiteral(n, n.tensorType);
        return;
    }
    if (n.arrayType.getTypeId() == INVALID_TYPE_ID) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    emitArrayLiteral(n, n.arrayType);
}

// Эмитит литерал/конструкцию массива: `std::vector<Elem>{v1, v2, ...}` (mutable) либо
// `std::array<Elem,N>{v1, ...}` (константная форма). Тип контейнера берётся из структурного
// Array<Elem> через resolveCppTypeId (записывает инклуды <vector>/<array>). Элементы - ElementMember
// (значение в m_value); именованные/пустые отбрасываются.
void ExprEmitter::emitArrayLiteral(const DictLiteralNode& n, QualType arrayType) {
    const TypeId arrayId = arrayType.getTypeId();
    // Многомерный массив (несколько размерностей или вложенные литералы): генерация тензора
    // не реализована → диагностика (анализ/регистрация типа при этом работают).
    if (isMultiDimArray(arrayId, m_ectx.m_services.readTypes())) {
        FAULT("multi-dimensional arrays are not implemented yet: they are translated as tensors (LibTorch)");
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    auto container = m_driver.m_names.emitTypeName(arrayType);
    if (!container) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    // Элементы: семейство многоточия уже раскрыто (МАТЕРИАЛИЗОВАНО) семантикой - обычный список.
    m_ectx.append(*container + "{");
    // Значение в слот контейнера: при ОТКРЫТОМ элементном типе (`Elem = Any`) конкретный элемент проходит
    // через единую точку решения «ставить тег» (emitValueForTarget), элемент-носитель не переоборачивается;
    // для конкретного `Elem` - обычная эмиссия (поведение не меняется).
    const TypeId elemType = m_ectx.m_services.readTypes().store().arrayElementType(arrayId);
    bool first = true;
    for (const auto& el : dictElements(n)) {
        if (!el.value) {
            continue;
        }
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        m_driver.emitValueForTarget(el.value, elemType);
    }
    m_ectx.append("}");
}

// Тензорный литерал/конструкция: `trust::Tensor<Elem>({d1,d2}, {v1,v2,...})`.
// Вложенные литералы `[[...],[...]]` разворачиваются row-major в плоский список значений.
void ExprEmitter::emitTensorLiteral(const DictLiteralNode& n, QualType tensorType) {
    auto typeName = m_driver.m_names.emitTypeName(tensorType);
    if (!typeName) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    const auto& dims = m_ectx.m_services.readTypes().store().tensorDimensions(tensorType.getTypeId());
    m_ectx.append(*typeName + "({");
    for (size_t i = 0; i < dims.size(); ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        m_ectx.append(std::to_string(dims[i]));
    }
    m_ectx.append("}, {");
    std::vector<const AstNodeBase*> values;
    const auto collectLeaves = [&](const auto& self, const DictLiteralNode& node) -> void {
        for (const auto& el : dictElements(node)) {
            if (!el.value) {
                continue;
            }
            if (el.value->kind() == ParserToken::Kind::ArrayInit || el.value->kind() == ParserToken::Kind::DictLiteral) {
                self(self, static_cast<const DictLiteralNode&>(*el.value));
                continue;
            }
            values.push_back(el.value);
        }
    };
    collectLeaves(collectLeaves, n);
    emitCommaSeparatedExprs(values);
    m_ectx.append("})");
    // A sparse-target literal is built densely, then converted to sparse (COO) storage; the element
    // type/shape are unchanged (the dense/sparse variant is a compiler-side type identity).
    if (m_ectx.m_services.readTypes().store().isSparseTensorType(tensorType.getTypeId())) {
        m_ectx.append(".toSparse()");
    }
}

// Литерал словаря/кортежа: `(1, two="2", name=3,)` → trust::Dict{ {"", expr}, {"two", expr}, ... }.
// Контракт: все элементы m_body - Binary(AssignOp) (left=Ident-метка или пустой, right=значение),
// строятся из канонических пар грамматики `args` (term_to_ast::visit_DICT). Тип значения -
// единый источник семантики: Binary::resultType (из exprType), см. emitTypedDictValue.
// Литерал словаря/конструкция/каст и кортеж. kind==Tuple → visit_Tuple (std::tuple);
// типизированный `:Type(...)`/`(...):Type` (не Tuple) → emitTypedConstruction (каст/конструктор);
// голый `(...)` → emitDictLiteralBody (trust::Dict). Контракт элементов - Binary(AssignOp)
// (term_to_ast::visit_DICT); тип значения - единый источник Binary::resultType.
bool ExprEmitter::emitSubscriptWithMaterializedDeps(const Binary& n, TypeId objectType) {
    const std::vector<BoundArgument>* bound = ast::callSiteOf(n).boundArgumentList();
    if (bound == nullptr || m_wrapSkipNode == &n) {
        return false;
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    std::string scope;
    if (auto cpp = m_driver.m_names.emitTypeName(reg.store().desugaredTypeId(objectType)); cpp.has_value()) {
        scope = std::move(*cpp);
    }
    const BoundArgumentSite site{ast::callSiteOf(n).boundArguments(), ast::callSiteOf(n).argumentCasts(), ast::callSiteOf(n).templateArguments(), scope};
    return emitMaterializedBoundDeps(*bound, n, [&]() { emitSubscriptAccess(n, objectType); }, [&](std::size_t slot) { emitBoundDefaultSlot(site, slot); });
}

void ExprEmitter::visit_DictLiteral(const DictLiteralNode& n) {
    if (n.tensorType.getTypeId() != INVALID_TYPE_ID) {
        // `:Tensor(expr)` с одиночным операндом-источником — объявленная конверсия
        // (fromString/fromDict) либо reshape, а НЕ литерал значений.
        if (const AstNodeBase* operand = tensorConversionOperand(n)) {
            emitTensorConversion(n, operand);
            return;
        }
        emitTensorLiteral(n, n.tensorType);
        return;
    }
    // Тип-цель конструкции/каста: `:T(args)` — единый `emitTypedConstruction` (агрегат/конструктор/
    // каст); default-аргументы конструктора материализуются внутри его ветки (там известен `typeCpp`).
    if (n.m_type) {
        emitTypedConstruction(n);
        return;
    }
    emitDictLiteralBody(n);
}

// Единый операнд-источник тензорной конверсии: ровно один ElementMember, чей тип классифицируется
// tensorSourceKindOf (общий владелец решения с семантикой) как строка/Dict/Tensor. Список значений
// (`:Tensor[2,2](1,2,3,4)`, `:Tensor(5)`) под условие не попадает.
const AstNodeBase* ExprEmitter::tensorConversionOperand(const DictLiteralNode& n) const {
    if (n.m_body.size() != 1 || !n.m_body.front() || !n.m_body.front()->is<ElementMember>()) {
        return nullptr;
    }
    const auto& arg = static_cast<const ElementMember&>(*n.m_body.front());
    if (!arg.m_value) {
        return nullptr;
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId source = ast::materializedValueType(*arg.m_value).getTypeId();
    return tensorSourceKindOf(reg, source) != TensorSourceKind::Other ? arg.m_value.get() : nullptr;
}

// `:Tensor(expr)`: строка/Dict -> именованная фабрика провайдера (единый путь emitValueForTarget),
// источник-тензор -> значение как есть + reshape под статическую форму цели (dtype не меняется).
void ExprEmitter::emitTensorConversion(const DictLiteralNode& n, const AstNodeBase* operand) {
    const TypeId target = n.tensorType.getTypeId();
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId source = ast::materializedValueType(*operand).getTypeId();
    if (tensorSourceKindOf(reg, source) != TensorSourceKind::Tensor) {
        m_driver.emitValueForTarget(operand, target);
        return;
    }
    m_driver.emitExpr(operand);
    const std::vector<uint64_t> dims = reg.store().tensorDimensions(target);
    if (reg.store().tensorDimensions(source) != dims) {
        m_driver.emitTensorReshape(dims);
    }
}

// Кортеж `:Tuple(...)` / `(...):Tuple` (kind==Tuple, выставлен анализатором по типу из реестра)
// → std::tuple (именованные элементы конвертируются в индексы по порядку; имена в C++ не попадают).
void ExprEmitter::visit_Tuple(const DictLiteralNode& n) {
    m_driver.m_includes.recordRequiredInclude("#include <tuple>");
    m_ectx.append("std::make_tuple(");
    std::vector<const AstNodeBase*> values;
    for (const auto& el : dictElements(n)) {
        if (el.value) {
            values.push_back(el.value);
        }
    }
    emitCommaSeparatedExprs(values);
    m_ectx.append(")");
}

// Литерал диапазона `start..stop` / `start..stop..step` → `trust::Range<Elem>(start, stop[, step])`.
// Универсальный тип `:Range` (как `:Dict`): элементный тип Elem - join типов start/stop/step,
// вычисленный семантикой (RangeExpr::elementType из analyzeRangeExpr) и параметризующий шаблон
// trust::Range<T> при кодогенерации. Рациональные значения оборачиваются trust::Rational(...)
// самим visit_RationalLiteral. Записывает @stdlib/builtin/range.hpp (механизм как у visit_Tuple/<tuple>).
void ExprEmitter::visit_RangeExpr(const RangeExpr& node) {
    // range.hpp самодостаточен, но для toDict/элементов нужны dict.hpp и rational.hpp - их
    // пайплайн извлекает из рантайма ТОЛЬКО по прямому запросу (транзитивные инклуды не
    // отслеживаются), поэтому перечисляем весь транзитивный набор (как у Dict-типа).
    m_driver.m_includes.recordRequiredInclude("@stdlib/builtin/range.hpp");
    m_driver.m_includes.recordRequiredInclude("@stdlib/builtin/dict.hpp");
    m_driver.m_includes.recordRequiredInclude("@stdlib/builtin/rational.hpp");
    // C++-имя `trust::Range<T>` — из ОБЪЯВЛЕННОГО cppTemplate маркера `:Range` (`range.src`) через
    // единый `emitTypeName` (как `Vector`/`Array`/строка): хардкода имени C++-шаблона в кодогене нет.
    // Тип ВСЕГО выражения `Range<Elem>` материализует семантика (`resultState`); невалиден — внутренняя
    // ошибка (семантика обязана была отклонить диапазон, fail-closed).
    const TypeId rangeTid = node.resultState.getTypeId();
    EXPECT(rangeTid != INVALID_TYPE_ID && "visit_RangeExpr: range type must be resolved by the analyzer");
    std::string rangeCpp;
    if (auto n = m_driver.m_names.emitTypeName(rangeTid)) {
        rangeCpp = std::move(*n);
    } else {
        rangeCpp = m_driver.m_names.anyTypeName();
    }
    m_ectx.append(rangeCpp + "(");
    m_driver.emitExpr(node.start().get());
    m_ectx.append(", ");
    m_driver.emitExpr(node.stop().get());
    if (node.hasStep()) {
        m_ectx.append(", ");
        m_driver.emitExpr(node.step().get());
    }
    m_ectx.append(")");
}

// Тело словаря trust::Dict{ {"name", Any}, ... } - для голого `(...)` и для типизированного
// с аннотацией, резолвящейся в сам Dict.
void ExprEmitter::emitDictLiteralBody(const DictLiteralNode& n) {
    // Имя и заголовки Dict-типа - через emitTypeName (единая точка сбора; без хардкода пути).
    auto dictId = m_ectx.m_services.readTypes().findType(type::Dict);
    if (!dictId) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    auto dictName = m_driver.m_names.emitTypeName(*dictId);
    if (!dictName) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    m_ectx.append(*dictName + "{");
    bool first = true;
    for (const auto& el : dictElements(n)) {
        if (!el.value) {
            continue;
        }
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        // Имя поля (у безымянного - пустая строка). Экранируем для C++-строки.
        m_ectx.append("{\"" + utils::escapeCppString(el.name) + "\", ");
        // Элемент: Any{kind, значение} - конструктор размещает в быструю ветку variant.
        emitTypedDictValue(el.value, el.resultType);
        m_ectx.append("}");
    }
    m_ectx.append("}");
}

// Именованная агрегатная конструкция `Type{.field = value, ...}` (C++20 designated initializers):
// поля печатаются в порядке объявления; пропущенные (value=nullptr) не печатаются.
void ExprEmitter::emitAggregateInit(std::string_view typeCpp, std::span<const BoundArgument> boundArguments, TypeId typeId) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId canonical = reg.store().desugaredTypeId(typeId);
    const std::vector<TupleElementData>* fields = reg.store().fieldsOf(canonical);
    EXPECT(fields != nullptr && fields->size() == boundArguments.size() && "aggregate init: field form must match bound args");
    m_ectx.append(typeCpp);
    m_ectx.append("{");
    bool first = true;
    for (std::size_t i = 0; i < boundArguments.size(); ++i) {
        const AstNodeBase* value = boundArguments[i].value;
        if (value == nullptr) {
            continue;
        }
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        m_ectx.append("." + utils::cppIdent((*fields)[i].name) + " = ");
        m_driver.emitExpr(value);
    }
    m_ectx.append("}");
}

// Типизированная конструкция/каст `:Type(...)`/`(...):Type` (не Tuple). Решение по типу из реестра:
//   - если аннотация резолвится в сам универсальный Dict → обычный словарь (emitDictLiteralBody);
//   - один элемент → каст trust::checked_cast<Type>(v) / trust::any_to<Type>(v);
//   - несколько элементов → конструктор Type(v1, ..., vN).
void ExprEmitter::emitTypedConstruction(const DictLiteralNode& n) {
    const AstNodeBase* typeNode = n.m_type.get();
    if (!typeNode || typeNode->kind() != ParserToken::Kind::TypeName) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    // Конструкция массива `:Array(...)` / `:Array^(...)`: семантика интернировала структурный
    // Array<Elem> (DictLiteralNode::arrayType) → эмитим std::vector<Elem>{...}/std::array<Elem,N>{...}.
    if (n.arrayType.getTypeId() != INVALID_TYPE_ID) {
        emitArrayLiteral(n, n.arrayType);
        return;
    }
    // Аннотация = сам Dict → словарь (не конструктор). Решение — материализованный анализом
    // тип узла аннотации (имя типа в кодогене не резолвится).
    const auto* typeIdent = typeNode->as<IdentType>();
    const TypeId annotationId = typeIdent != nullptr ? typeIdent->resolvedTypeId : INVALID_TYPE_ID;
    // Обратные объявленные конверсии из тензора (тензор — ИСТОЧНИК): Tensor→строка (rank-1, коды) и
    // Tensor→Dict (форма задаёт вложенность). Распознавание — тензорный источник + группа цели.
    if (annotationId != INVALID_TYPE_ID) {
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        const AstNodeBase* operand = nullptr;
        int operandCount = 0;
        for (const auto& el : dictElements(n)) {
            if (el.value) {
                operand = el.value;
                ++operandCount;
            }
        }
        if (operandCount == 1 && operand != nullptr) {
            const TypeId opType = ast::materializedValueType(*operand).getTypeId();
            const TensorReverseKind reverse = tensorReverseKindOf(reg, opType, annotationId);
            if (reverse == TensorReverseKind::ToDict) {
                m_ectx.append("trust::tensorToDict(");
                m_driver.emitExpr(operand);
                m_ectx.append(")");
                return;
            }
            if (reverse == TensorReverseKind::ToString) {
                const TypeId targetId = reg.store().desugaredTypeId(annotationId);
                const std::optional<std::string> strCpp = m_driver.m_names.emitTypeName(annotationId);
                const std::optional<std::string> charCpp = m_driver.m_names.emitTypeName(reg.store().stringElementType(targetId));
                if (strCpp && charCpp) {
                    m_ectx.append(*strCpp + "(trust::tensorToBasicString<" + *charCpp + ">(");
                    m_driver.emitExpr(operand);
                    m_ectx.append("))");
                    return;
                }
            }
        }
    }
    if (annotationId != INVALID_TYPE_ID) {
        if (auto dictId = m_ectx.m_services.readTypes().findType(type::Dict);
            dictId && m_ectx.m_services.readTypes().store().desugaredTypeId(annotationId) == m_ectx.m_services.readTypes().store().desugaredTypeId(*dictId)) {
            emitDictLiteralBody(n);
            return;
        }
    }
    // Операнды (значения элементов) в порядке m_body.
    std::vector<const AstNodeBase*> values;
    for (const auto& el : dictElements(n)) {
        if (el.value) {
            values.push_back(el.value);
        }
    }
    // Явный вызов generic-функции с типовыми аргументами `:f<:T>(args)`: семантика пометила выбор
    // (`selection`, `axes.syntax=kExplicitTemplate`, `callee` — выбранная перегрузка). Эмитим
    // `f<targs>(args)`; имя/список типовых параметров — из объявления выбранной перегрузки (`DeclId`).
    // ВАЖНО: до резолва m_type как ТИПА (ниже), иначе `id` рендерится как C++-тип и падает.
    if (isExplicitTemplateCall(ast::callSiteOf(n).axes())) {
        const auto* typeIdent2 = typeNode->as<IdentType>();
        const AstNodeBase* calleeNode = m_ectx.m_services.declNodes().find(ast::callSiteOf(n).callee());
        const FuncDecl* calleeDecl = (calleeNode != nullptr && calleeNode->is<FuncDecl>()) ? calleeNode->as<FuncDecl>() : nullptr;
        EXPECT(typeIdent2 != nullptr && typeIdent2->isTemplate() && calleeDecl != nullptr &&
               "explicit template call: template arguments and chosen function declaration are required");
        if (typeIdent2 == nullptr || calleeDecl == nullptr) {
            return;
        }
        if (typeIdent2->isTemplate()) {
            m_ectx.append(std::string(requiredText(*typeNode)));
            if (!emitExplicitTemplateArgList(*typeIdent2->templateArgs(), *calleeDecl)) {
                return;
            }
            m_ectx.append("(");
            emitCommaSeparatedExprs(values);
            m_ectx.append(")");
            return;
        }
    }
    // Тип-цель → C++ имя (и запись инклудов типа через emitTypeNameForNode). None/Void → "void".
    std::string typeCpp;
    const std::string_view tt = requiredText(*typeNode);
    if (tt == type::Void || tt == type::None) {
        typeCpp = "void";
    } else {
        const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(typeNode);
        if (!resolved) {
            m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
            return; // имени нет: диагностику уже вывел TypeNameResolver
        }
        typeCpp = *resolved;
    }
    if (isAggregateInitCall(ast::callSiteOf(n).axes()) && ast::callSiteOf(n).boundArgumentList() != nullptr && annotationId != INVALID_TYPE_ID) {
        emitAggregateInit(typeCpp, ast::callSiteOf(n).boundArguments(), annotationId);
        return;
    }
    // Явная конструкция record-шаблона `:Box<Int32>(...)` без разрешённого конструктора: эмитим
    // `typeCpp(args...)` напрямую (в т.ч. ПУСТОЙ список), а не каст/placeholder. С объявленным
    // конструктором (selection.effectiveSignature) идёт общий bound-путь ниже (приведения/default).
    if (ast::callSiteOf(n).effectiveSignature() == INVALID_TYPE_ID && m_driver.m_names.isRecordTemplateAnnotation(typeNode)) {
        m_ectx.append(typeCpp + "(");
        emitCommaSeparatedExprs(values);
        m_ectx.append(")");
        return;
    }
    // Типизированная конструкция record-класса с выбранным семантикой конструктором — вызов
    // конструктора (НЕ каст): аргументы приводятся по `argumentCasts` (как у CallExpr). Объявленная
    // конверсия `:T(x)` (`kConversion`) идёт своим путём ниже.
    if (ast::callSiteOf(n).effectiveSignature() != INVALID_TYPE_ID && !isMemberConversionCall(ast::callSiteOf(n).axes())) {
        const std::span<const BoundArgument> boundSpan = ast::callSiteOf(n).boundArguments();
        const std::span<const TypeId> constructorCasts = ast::callSiteOf(n).argumentCasts();
        const BoundArgumentSite site{boundSpan, constructorCasts, std::span<const TypeId>{}, typeCpp};
        const auto emitBody = [&]() {
            m_ectx.append(typeCpp + "(");
            if (ast::callSiteOf(n).hasBoundArguments()) {
                for (std::size_t i = 0; i < site.bound.size(); ++i) {
                    if (i > 0) {
                        m_ectx.append(", ");
                    }
                    const BoundArgument& rec = site.bound[i];
                    if (rec.isDefault()) {
                        emitBoundDefaultSlot(site, i);
                        continue;
                    }
                    EXPECT(rec.value != nullptr && "constructor bound argument has no value");
                    const TypeId castTarget = i < constructorCasts.size() ? constructorCasts[i] : INVALID_TYPE_ID;
                    emitCastBoundValue(rec.value, castTarget);
                }
            } else {
                bool first = true;
                for (std::size_t i = 0; i < values.size(); ++i) {
                    if (!first) {
                        m_ectx.append(", ");
                    }
                    first = false;
                    const TypeId castTarget = i < constructorCasts.size() ? constructorCasts[i] : INVALID_TYPE_ID;
                    emitCastBoundValue(values[i], castTarget);
                }
            }
            m_ectx.append(")");
        };
        const std::vector<BoundArgument>* bound = ast::callSiteOf(n).boundArgumentList();
        if (bound != nullptr && emitMaterializedBoundDeps(*bound, n, emitBody, [&](std::size_t slot) { emitBoundDefaultSlot(site, slot); })) {
            return;
        }
        emitBody();
        return;
    }
    if (values.empty()) {
        // Пустая типизированная конструкция значения `:T()` → `T{}` (value-init): конкретный тип
        // нужен в позиции аргумента/возврата владеющей ссылки (`trust::ref_from_value<Owner>(T{})`, `return T{}`) —
        // placeholder `{}` там неоднозначен либо теряет тип (TL-0101/TL-0103).
        m_ectx.append(typeCpp + "{}");
        return;
    }
    if (values.size() == 1) {
        // Явная типизированная конверсия одного значения:
        //   - источник Any (значение `:Any` или элемент словаря) → `trust::any_to<T>`
        //     (runtime-проверка, без silent fallback; `:Any(expr)` — identity/toAny);
        //   - иначе → `trust::checked_cast<T>` (numeric range check / static_cast).
        const AstNodeBase* operand = values[0];
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        // Char → string: `checked_cast<std::basic_string<…>>(char)` несобираем (у string нет конструктора из
        // одиночного char). Материализуем one-element string через std::basic_string(count, ch):
        // `std::basic_string<CharT>(1, c)`. Семейство элемента источника и цели обязано совпадать (иначе — семант. ошибка).
        if (annotationId != INVALID_TYPE_ID && operand != nullptr) {
            const TypeId targetId = reg.store().desugaredTypeId(annotationId);
            const TypeId opId = n.castSourceType.getTypeId();
            if (reg.groupOf(targetId) == Group::kStrings && opId != INVALID_TYPE_ID && reg.groupOf(opId) == Group::kChars) {
                const TypeId elemId = reg.store().stringElementType(targetId);
                if (elemId != INVALID_TYPE_ID && reg.store().stringFamilyCodeOf(opId) == reg.store().stringFamilyCodeOf(elemId)) {
                    m_ectx.append(typeCpp + "(1, ");
                    m_driver.emitExpr(operand);
                    m_ectx.append(")");
                    return;
                }
            }
        }
        // Enum (`:Enum`) в числовую цель: у Wrapped (нецелый тип значений) нет conversion-оператора,
        // поэтому `checked_cast<int32_t>(k)` несобираем; значение члена — публичное поле `.value`.
        // CPlain — обычный C++ enum: static_cast работает, ветку не применяем ([target.executability]).
        if (annotationId != INVALID_TYPE_ID && operand != nullptr && n.castSourceType.getTypeId() != INVALID_TYPE_ID) {
            const TypeId srcEnumD = reg.store().desugaredTypeId(n.castSourceType.getTypeId());
            const TypeId tgtEnumD = reg.store().desugaredTypeId(annotationId);
            const auto* srcEnumData = reg.store().getTypeDataAs<EnumTypeData>(srcEnumD);
            if (srcEnumData != nullptr && !isCRepresentationEnum(srcEnumD, reg) && isNumericGroup(reg.groupOf(tgtEnumD))) {
                m_ectx.append("static_cast<" + typeCpp + ">(");
                m_driver.emitExpr(operand);
                m_ectx.append(".value)");
                return;
            }
        }
        // Конструктор view-типа (`std::span<Elem>(container)`, `std::string_view(s)`): view не владеет
        // буфером; `checked_cast` принимает аргумент ПО ЗНАЧЕНИЮ (копия источника → висячий view),
        // поэтому прямой `static_cast` над самим выражением-аргументом (ссылка на источник).
        if (annotationId != INVALID_TYPE_ID && operand != nullptr && reg.store().isStaticViewType(reg.store().desugaredTypeId(annotationId))) {
            m_ectx.append("static_cast<" + typeCpp + ">(");
            m_driver.emitExpr(operand);
            m_ectx.append(")");
            return;
        }
        bool operandIsAny = false;
        if (n.castSourceType.getTypeId() != INVALID_TYPE_ID) {
            // Тип операнда вычислила семантика (analyzeDictLiteral) - единственный надёжный путь
            // для переменной/параметра/результата вызова типа Any.
            operandIsAny = isAnyType(n.castSourceType.getTypeId(), reg);
        } else if (operand && (operand->kind() == ParserToken::Kind::MemberAccess || operand->kind() == ParserToken::Kind::ArrayAccess)) {
            const auto& b = static_cast<const Binary&>(*operand);
            // Вызов метода (obj.m(...)) возвращает КОНКРЕТНОЕ C++-значение нативного члена
            // (напр. Range.at(i) → int64), а НЕ trust::Any: для него any_to неприменим.
            const bool isMethodCall = (b.kind() == ParserToken::Kind::MemberAccess && b.m_right && b.m_right->kind() == ParserToken::Kind::CallExpr);
            if (!isMethodCall) {
                operandIsAny = (b.resultType.getTypeId() == INVALID_TYPE_ID || isAnyType(b.resultType.getTypeId(), reg));
            }
        }
        if (operandIsAny) {
            m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kAnyTo);
            m_ectx.append("trust::any_to<" + typeCpp + ">(");
            m_driver.emitExpr(operand);
            m_ectx.append(")");
            return;
        }
        if (isMemberConversionCall(ast::callSiteOf(n).axes()) && operand != nullptr) {
            const TypeReadModel& convReg = m_ectx.m_services.readTypes();
            const TypeId srcId =
                n.castSourceType.getTypeId() != INVALID_TYPE_ID ? convReg.store().desugaredTypeId(n.castSourceType.getTypeId()) : INVALID_TYPE_ID;
            const bool nativeSource = srcId != INVALID_TYPE_ID && (convReg.store().isNativeClassType(srcId) || convReg.store().isNativeTemplateType(srcId));
            if (nativeSource) {
                m_ectx.append("static_cast<" + typeCpp + ">(");
                m_driver.emitExpr(operand);
                m_ectx.append(")");
                return;
            }
            // [call.single-entity-and-axes]: имя члена-конверсии проецируется по `DeclId` выбранного члена (без разбора имени типа).
            EXPECT(ast::callSiteOf(n).callee().isValid() && "declared conversion: selection has no DeclId ([call.single-entity-and-axes])");
            const MethodTargetProjection target = projectMethodTarget(srcId, ast::callSiteOf(n).callee(), ast::callSiteOf(n).methodOwner());
            EXPECT(!target.freeForm && !target.callee.empty() && "declared conversion: member name is not projected");
            if (target.freeForm || target.callee.empty()) {
                return;
            }
            m_ectx.append("(");
            m_driver.emitExpr(operand);
            m_ectx.append(")." + target.callee + "()");
            return;
        }
        m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kCheckedCast);
        const SourceLocation castLoc = sourceLocation(m_ectx.m_services.source(), n.range());
        m_ectx.append("trust::checked_cast<" + typeCpp + ">(");
        m_driver.emitExpr(operand);
        if (castLoc.line > 0 && !castLoc.file.empty()) {
            m_ectx.append(", \"" + utils::escapeCppString(castLoc.file) + "\", " + std::to_string(castLoc.line));
        }
        m_ectx.append(")");
        return;
    }
    // Конструктор нескольких значений: Type(v1, ..., vN).
    m_ectx.append(typeCpp + "(");
    emitCommaSeparatedExprs(values);
    m_ectx.append(")");
}

// Элемент словаря: значение как носитель `:Any` с ТОЧНЫМ trust-тегом (тип значения вычислен
// семантикой и сохранён на элементе). Имя носителя — тип контракта представления, а не имя языкового `:Any`:
// тип элемента `trust::Dict` фиксирован рантаймом и не зависит от загруженного провайдера.
void ExprEmitter::emitTypedDictValue(const AstNodeBase* valueNode, QualType state) {
    m_driver.emitAnyValue(valueNode, state, CppTranspiler::AnyCarrier::kRuntimeCarrier);
}

} // namespace trust
