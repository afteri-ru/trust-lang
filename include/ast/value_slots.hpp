#pragma once

// ЕДИНАЯ проекция AST «значение аргумента вызова / параметр объявления по ПОЗИЦИИ». Потребители
// (стадия `optimize`, кодоген) не разворачивают `boundArguments`/`m_args`/`CallArgument::m_value` сами ([fact.owner]/[layer.owner-transfer]):
// канонический порядок и разворот обёртки `CallArgument` определены здесь один раз.
//
// ⚠ `CallResolution::boundArguments` — канонический аргумент в порядке ПАРАМЕТРОВ (материализует семантика);
// синтаксический `m_args` читается только при отсутствии binding — это проекция того же факта.

#include "ast/nodes/decl_nodes.hpp"
#include "ast/nodes/expr_nodes.hpp"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace trust::ast {

/// Базовый слот declared-аргументов вызова: всегда 0. Явная instance-форма `X::m(x, args)`
/// хранит получателя отдельно (`explicitInstanceReceiver`), а не в `boundArguments`/`m_args`-слоте
/// параметра; `argumentValueAt`/`boundArgumentAt` адресуют объявленные параметры с позиции 0.

/// Число аргументов вызова в каноническом порядке (binding либо синтаксис).
[[nodiscard]] inline std::size_t argumentCount(const CallExpr& call) noexcept {
    return call.callResolution.hasBoundArguments() ? call.callResolution.boundArgumentCount() : (call.m_args.has_value() ? call.m_args->size() : 0);
}

/// Значение слота аргумента без обёртки `CallArgument` (nullptr — слота/значения нет).
[[nodiscard]] inline const AstNodeBase* callArgumentValueOf(const AstNodeBase* node) noexcept {
    if (node == nullptr) {
        return nullptr;
    }
    if (node->is<CallArgument>()) {
        return static_cast<const CallArgument*>(node)->m_value.get();
    }
    return node;
}

/// Проекция синтаксического аргумента: значение + имя (`.name=` → имя, иначе пусто). ЕДИНЫЙ
/// разворот обёртки `CallArgument` для сбора аргументов ([fact.owner]/[layer.owner-transfer]).
struct SyntaxArgumentView {
    const AstNodeBase* value = nullptr;
    std::string_view name;
};

[[nodiscard]] inline SyntaxArgumentView syntaxArgumentViewOf(const AstNodePtr& node) noexcept {
    SyntaxArgumentView view;
    if (node == nullptr) {
        return view;
    }
    if (node->is<CallArgument>()) {
        const CallArgument& argument = static_cast<const CallArgument&>(*node);
        view.name = argument.text();
        view.value = argument.m_value.get();
        return view;
    }
    view.value = node.get();
    return view;
}

/// Есть именованные аргументы (`.name=`): синтаксическая проекция списка узлов (binding ещё не
/// применён). Единый владелец проверки; потребители не сканируют `CallArgument::text()` сами.
[[nodiscard]] inline bool hasNamedArguments(const std::vector<AstNodePtr>& args) noexcept {
    for (const AstNodePtr& a : args) {
        if (a && a->is<CallArgument>() && !static_cast<const CallArgument&>(*a).text().empty()) {
            return true;
        }
    }
    return false;
}

/// Есть именованные аргументы (`.name=`) в синтаксическом списке вызова.
[[nodiscard]] inline bool hasNamedArguments(const CallExpr& call) noexcept {
    static const std::vector<AstNodePtr> kEmpty;
    return hasNamedArguments(call.m_args ? *call.m_args : kEmpty);
}

/// Значение СИНТАКСИЧЕСКОГО аргумента `m_args[position]` (без подстановки binding'а; `CallArgument`
/// разворачивается в значение). nullptr — позиции нет/значение не задано.
[[nodiscard]] inline const AstNodeBase* syntaxArgumentValueAt(const CallExpr& call, std::size_t position) noexcept {
    if (!call.m_args.has_value() || position >= call.m_args->size()) {
        return nullptr;
    }
    const AstNodePtr& node = (*call.m_args)[position];
    if (node == nullptr) {
        return nullptr;
    }
    if (node->is<CallArgument>()) {
        const CallArgument* an = node->as<CallArgument>();
        return an->m_value != nullptr ? an->m_value.get() : nullptr;
    }
    return node.get();
}

/// Получатель явной instance-формы `X::m(x, args)` — синтаксический аргумент 0 (`m_args[0]`),
/// НЕ входящий в `boundArguments` (те идут с позиции 0 по объявленным параметрам). nullptr — не
/// эта форма либо получателя нет.
[[nodiscard]] inline const AstNodeBase* explicitInstanceReceiver(const CallExpr& call) noexcept {
    return call.selection.axes().syntax == CallSyntax::kExplicitInstance ? syntaxArgumentValueAt(call, 0) : nullptr;
}

/// Значение аргумента в ПОЗИЦИИ параметра; nullptr — позиции нет либо значение не задано.
[[nodiscard]] inline const AstNodeBase* argumentValueAt(const CallExpr& call, std::size_t position) noexcept {
    if (call.callResolution.hasBoundArguments()) {
        const BoundArgument* bound = call.callResolution.boundArgumentAt(position);
        return bound != nullptr ? bound->value : nullptr;
    }
    if (!call.m_args.has_value() || position >= call.m_args->size()) {
        return nullptr;
    }
    const AstNodePtr& node = (*call.m_args)[position];
    if (node == nullptr) {
        return nullptr;
    }
    if (node->is<CallArgument>()) {
        const CallArgument* an = node->as<CallArgument>();
        return an->m_value != nullptr ? an->m_value.get() : nullptr;
    }
    return node.get();
}

/// Запись привязанного аргумента по позиции; nullptr — позиции нет (binding не применялся).
[[nodiscard]] inline const BoundArgument* boundArgumentAt(const CallExpr& call, std::size_t position) noexcept {
    return call.callResolution.boundArgumentAt(position);
}

/// Биндеры-`TemplateParam` объявления в порядке позиций: не-`TemplateParam`/пустые узлы
/// `m_templateParams` пропускаются. ЕДИНЫЙ владелец соответствия «позиция явного шаблонного
/// аргумента → биндер» для семантики и кодогена.
[[nodiscard]] inline std::vector<const TemplateParam*> templateBindersOf(const FuncDecl& fn) noexcept {
    std::vector<const TemplateParam*> out;
    if (!fn.m_templateParams.has_value()) {
        return out;
    }
    out.reserve(fn.m_templateParams->size());
    for (const AstNodePtr& binder : *fn.m_templateParams) {
        if (binder != nullptr && binder->is<TemplateParam>()) {
            out.push_back(binder->as<TemplateParam>());
        }
    }
    return out;
}

/// Узел параметра объявления по позиции; nullptr — позиции нет либо это не `Parameter`.
[[nodiscard]] inline const Parameter* parameterAt(const FuncDecl& fn, std::size_t index) noexcept {
    if (!fn.m_params.has_value() || index >= fn.m_params->size()) {
        return nullptr;
    }
    const AstNodePtr& param = (*fn.m_params)[index];
    if (param == nullptr || !param->is<Parameter>()) {
        return nullptr;
    }
    return param->as<Parameter>();
}

/// Параметры-слоты вызываемого объявления в порядке слотов `CallableParamInfo`
/// (без вариативного маркера `...` и type-pack). ЕДИНЫЙ фильтр для семантики и кодогена.
[[nodiscard]] inline std::vector<const Parameter*> parameterSlotsOf(const FuncDecl& fn) noexcept {
    std::vector<const Parameter*> out;
    if (!fn.m_params.has_value()) {
        return out;
    }
    out.reserve(fn.m_params->size());
    for (const AstNodePtr& p : *fn.m_params) {
        if (!p || !p->is<Parameter>() || isVariadicParamMarker(p.get())) {
            continue;
        }
        const auto& a = static_cast<const Parameter&>(*p);
        if (a.isTypePack) {
            continue;
        }
        out.push_back(&a);
    }
    return out;
}

/// Bound-записи из синтаксического списка аргументов: обёртка `CallArgument` разворачивается в значение,
/// пустые значения пропускаются, `defaultDecl` пуст. ЕДИНЫЙ владелец проекции (формы не дублируют цикл).
[[nodiscard]] inline std::vector<BoundArgument> syntaxBoundArguments(const std::vector<AstNodePtr>& rawArgs) {
    std::vector<BoundArgument> bound;
    bound.reserve(rawArgs.size());
    for (const AstNodePtr& arg : rawArgs) {
        const AstNodeBase* value = syntaxArgumentViewOf(arg).value;
        if (value != nullptr) {
            bound.push_back(BoundArgument{value, DeclId{}});
        }
    }
    return bound;
}

/// Синтаксические аргументы member-формы: получатель первым (позиция 0 — объявленный параметр получателя).
[[nodiscard]] inline std::vector<AstNodePtr> receiverFirstArguments(const AstNodePtr& receiver, const std::vector<AstNodePtr>& args) {
    std::vector<AstNodePtr> out;
    out.reserve((receiver != nullptr ? 1u : 0u) + args.size());
    if (receiver != nullptr) {
        out.push_back(receiver);
    }
    out.insert(out.end(), args.begin(), args.end());
    return out;
}

/// ЕДИНЫЙ доступ к фактам вызова на узлах-носителях (`CallExpr`/`Binary`/`RefTakeExpr`/
/// `DictLiteralNode`, [fact.owner]/[call.single-entity-and-axes]): типизированный фасад (аналог
/// общего доступа `CallExpr` в Clang — данные узла закрыты, читатели работают через именованные
/// аксессоры). Фасад фактов НЕ хранит: это проекция на `CallSelection`/`CallResolution`/
/// `RuntimeDispatchPlan` узла; чтение — только аксессоры владельца, запись — семантика.
class CallSiteView {
  public:
    [[nodiscard]] const CallSelection& selection() const noexcept { return *m_selection; }
    [[nodiscard]] const CallResolution& resolution() const noexcept { return *m_resolution; }
    /// План рантайм-выбора ([call.runtime-dispatch]); у носителей без плана — неактивный.
    [[nodiscard]] const RuntimeDispatchPlan& runtimeDispatch() const noexcept { return *m_dispatch; }

    [[nodiscard]] DeclId callee() const noexcept { return m_selection->callee(); }
    [[nodiscard]] TypeId effectiveSignature() const noexcept { return m_selection->effectiveSignature(); }
    [[nodiscard]] TypeId methodOwner() const noexcept { return m_selection->methodOwner(); }
    [[nodiscard]] CallAxes axes() const noexcept { return m_selection->axes(); }

    [[nodiscard]] bool hasBoundArguments() const noexcept { return m_resolution->hasBoundArguments(); }
    [[nodiscard]] std::size_t boundArgumentCount() const noexcept { return m_resolution->boundArgumentCount(); }
    [[nodiscard]] std::span<const BoundArgument> boundArguments() const noexcept { return m_resolution->boundArguments(); }
    [[nodiscard]] const BoundArgument* boundArgumentAt(std::size_t position) const noexcept { return m_resolution->boundArgumentAt(position); }
    [[nodiscard]] const std::vector<BoundArgument>* boundArgumentList() const noexcept { return m_resolution->boundArgumentList(); }
    [[nodiscard]] std::span<const TypeId> argumentCasts() const noexcept { return m_resolution->argumentCasts(); }
    [[nodiscard]] std::span<const TypeId> templateArguments() const noexcept { return m_resolution->templateArguments(); }
    [[nodiscard]] bool isExplicitTemplateArgsRequired() const noexcept { return m_resolution->isExplicitTemplateArgsRequired(); }
    [[nodiscard]] bool isNativeOverloadResolved() const noexcept { return m_resolution->isNativeOverloadResolved(); }

  private:
    friend CallSiteView callSiteOf(const CallExpr& node) noexcept;
    friend CallSiteView callSiteOf(const Binary& node) noexcept;
    friend CallSiteView callSiteOf(const RefTakeExpr& node) noexcept;
    friend CallSiteView callSiteOf(const DictLiteralNode& node) noexcept;

    CallSiteView(const CallSelection& selection, const CallResolution& resolution, const RuntimeDispatchPlan& dispatch) noexcept
    : m_selection(&selection)
    , m_resolution(&resolution)
    , m_dispatch(&dispatch) {}

    const CallSelection* m_selection;
    const CallResolution* m_resolution;
    const RuntimeDispatchPlan* m_dispatch;
};

/// Неактивный план рантайм-выбора для носителей без `runtimeDispatch` (`kind == kNone`).
[[nodiscard]] inline const RuntimeDispatchPlan& noRuntimeDispatch() noexcept {
    static const RuntimeDispatchPlan kNoDispatch{};
    return kNoDispatch;
}

[[nodiscard]] inline CallSiteView callSiteOf(const CallExpr& node) noexcept {
    return CallSiteView{node.selection, node.callResolution, node.runtimeDispatch};
}
[[nodiscard]] inline CallSiteView callSiteOf(const Binary& node) noexcept {
    return CallSiteView{node.selection, node.callResolution, noRuntimeDispatch()};
}
[[nodiscard]] inline CallSiteView callSiteOf(const RefTakeExpr& node) noexcept {
    return CallSiteView{node.selection, node.callResolution, noRuntimeDispatch()};
}
[[nodiscard]] inline CallSiteView callSiteOf(const DictLiteralNode& node) noexcept {
    return CallSiteView{node.selection, node.callResolution, noRuntimeDispatch()};
}

} // namespace trust::ast