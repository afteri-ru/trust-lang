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
    return call.selection.axes.syntax == CallSyntax::kExplicitInstance ? syntaxArgumentValueAt(call, 0) : nullptr;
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

/// ЕДИНЫЙ доступ к фактам вызова на узлах-носителях (`CallExpr`/`Binary`/`RefTakeExpr`/
/// `DictLiteralNode`, [fact.owner]/[call.single-entity-and-axes]): общие потребители читают оси выбора и аргументные факты через одну
/// проекцию, не дублируя `&node.selection`/`&node.callResolution` по узлам.
struct CallSiteView {
    const CallSelection* selection = nullptr;
    const CallResolution* resolution = nullptr;
};

[[nodiscard]] inline CallSiteView callSiteOf(const CallExpr& node) noexcept {
    return CallSiteView{&node.selection, &node.callResolution};
}
[[nodiscard]] inline CallSiteView callSiteOf(const Binary& node) noexcept {
    return CallSiteView{&node.selection, &node.callResolution};
}
[[nodiscard]] inline CallSiteView callSiteOf(const RefTakeExpr& node) noexcept {
    return CallSiteView{&node.selection, &node.callResolution};
}
[[nodiscard]] inline CallSiteView callSiteOf(const DictLiteralNode& node) noexcept {
    return CallSiteView{&node.selection, &node.callResolution};
}

} // namespace trust::ast