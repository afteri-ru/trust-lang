#pragma once

// Помощники эмиссии объявлений, общие для decl_emit/type_decl_emit/module_emit.

#include "transpiler/emit/emit_ctx.hpp"
#include "transpiler/emit/diag.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/token_base.hpp"
#include "location/decl_id.hpp"
#include "attrs/attr_builtin.hpp"
#include "diag/base_diags.hpp"
#include "utils/strings.hpp"
#include "utils/error.hpp"
#include <functional>
#include <optional>
#include <set>
#include <vector>

namespace trust {

/// Ссылается ли тело на сущность МОДУЛЬНОГО уровня, не опубликованную заголовком.
inline bool bodyUsesNonPublishedEntity(const FuncDecl& func, const std::set<DeclId>& published, ModuleIndex module) {
    if (!func.hasBody()) {
        return false;
    }
    std::vector<const AstNodeBase*> stack;
    for (const AstNodePtr& node : *func.body()) {
        if (node) {
            stack.push_back(node.get());
        }
    }
    while (!stack.empty()) {
        const AstNodeBase* node = stack.back();
        stack.pop_back();
        if (node->is<IdentName>()) {
            const AstNodeBase* resolved = node->as<IdentName>()->resolvedDecl;
            if (resolved != nullptr &&
                (resolved->isFilePrivate() || (module.isValid() && resolved->module == module && published.count(declarationIdOf(*resolved)) == 0))) {
                return true;
            }
        }
        for (const AstNodePtr& child : node->children()) {
            if (child) {
                stack.push_back(child.get());
            }
        }
    }
    return false;
}

/// Тело обязано быть в заголовке модуля, но ссылается на модульную сущность, которую заголовок
/// НЕ публикует: ошибка отчётена (вызывающий НЕ эмитит тело). Вызывать ТОЛЬКО под guard'ом
/// «тело обязано быть в заголовке» (`bodyMustBeInModuleHeader`). `owner` — trust-имя record-типа
/// для метода (`Owner::member`); пусто — свободная функция.
inline bool headerBodyUnpublishable(CppEmitContext& ectx, const FuncDecl& func, std::string_view owner = {}) {
    if (!bodyUsesNonPublishedEntity(func, ectx.m_declFacts.declaredByHeader, ectx.m_output.currentModule)) {
        return false;
    }
    const std::string qualified = owner.empty() ? std::string(func.text()) : utils::qualifyTrustName(owner, func.text());
    ectx.m_services.report(func.range(), trust::transpiler::DiagId::Codegen,
                           "{} '{}' references a module-level entity that the module header does not publish "
                           "(e.g. a '__::' helper): a template or constexpr {} must be defined in the header; "
                           "move the helper out of '__::' or drop the template",
                           owner.empty() ? "function" : "member", qualified, owner.empty() ? "function" : "member");
    return true;
}

/// Разбор типовых параметров объявления в форму C++-шаблона. ЕДИНЫЙ источник для generic-функций,
/// record-классов и обёрток нативных классов: `template <typename T, typename... U>`.
/// Имена НЕ манглируются кодеком C++-имени: ровно этот текст TypeNameResolver видит у типового
/// параметра (`:T` рендерится из реестра, где хранится trust-текст параметра), поэтому
/// манглинг здесь разошёлся бы с использованием.
/// Value-параметр (`<N:Int32>`) эмитится как `int32_t N` (не `typename`): его C++-имя типа даёт
/// резолвер `valueTypeName` (единственный источник — кодек имён кодогена), чтобы не дублировать
/// таблицу «trust-тип → C++» здесь.
struct CppTemplateParams {
    std::string header;             ///< «template <typename T, ...>»; пусто — объявление не шаблон
    std::vector<std::string> names; ///< имена параметров в порядке объявления
    std::vector<bool> packs;        ///< true — параметр объявлен как type-pack (`T...`)
};

/// Резолвер C++-имени типа ЗНАЧЕНИЯ value-параметра (`<N:Int32>` → «int32_t»). Пусто — вызов контекста,
/// где value-параметров быть не может (record/класс); при value-параметре обязателен.
using ValueTemplateTypeNameFn = std::function<std::optional<std::string>(const TemplateParam&)>;

inline CppTemplateParams cppTemplateParams(const std::vector<AstNodePtr>& params, const ValueTemplateTypeNameFn& valueTypeName = {}) {
    CppTemplateParams out;
    for (const auto& p : params) {
        if (!p) {
            continue;
        }
        const auto* arg = p->is<TemplateParam>() ? p->as<TemplateParam>() : nullptr;
        const bool pack = arg != nullptr && arg->isTypePack;
        const bool isValue = arg != nullptr && arg->isValueTemplateParam;
        if (!out.names.empty()) {
            out.header += ", ";
        }
        if (isValue) {
            EXPECT(valueTypeName && "value template parameter requires a C++ value-type name resolver");
            const std::optional<std::string> cpp = valueTypeName(*arg);
            EXPECT(cpp.has_value() && "value template parameter must render a C++ type name");
            out.header += *cpp + " ";
        } else {
            out.header += pack ? "typename... " : "typename ";
        }
        out.header += std::string(requiredText(*p));
        out.names.emplace_back(requiredText(*p));
        out.packs.push_back(pack);
    }
    if (!out.names.empty()) {
        out.header = "template <" + out.header + ">";
    }
    return out;
}

/// Типовые параметры ОБЪЯВЛЕНИЯ (`m_templateParams` record/класса/функции). ЕДИНЫЙ критерий
/// «объявление — шаблон» — непустой `names`: nullopt, пустой список и неименованный узел шаблоном
/// не являются (тот же разбор, что у `std::vector`-перегрузки).
inline CppTemplateParams cppTemplateParams(const std::optional<std::vector<AstNodePtr>>& params, const ValueTemplateTypeNameFn& valueTypeName = {}) {
    static const std::vector<AstNodePtr> kNoParams;
    return cppTemplateParams(params.has_value() ? *params : kNoParams, valueTypeName);
}

/// «Объявление — шаблон» БЕЗ рендера C++-имени типов (для критериев, где C++-имя не нужно и
/// резолвер value-типа недоступен). Единый критерий с `cppTemplateParams`: непустой список
/// типовых параметров с хотя бы одним непустым узлом.
inline bool hasTemplateParams(const std::optional<std::vector<AstNodePtr>>& params) noexcept {
    if (!params.has_value() || params->empty()) {
        return false;
    }
    for (const auto& p : *params) {
        if (p) {
            return true;
        }
    }
    return false;
}

/// Тело метода может жить в заголовке модуля только если его НЕЛЬЗЯ вынести out-of-line:
/// член шаблонного record либо шаблонный метод и `@[comptime@]`. «Шаблонность» метода — тот же
/// критерий, что у `cppTemplateParams` (непустые имена), а не «непустой список узлов».
inline bool methodBodyMustBeInHeader(const FuncDecl& func, bool recordIsTemplate, const AttrPool& attrs) {
    return recordIsTemplate || hasTemplateParams(func.m_templateParams) || func.has_attr(attrs, attr::Comptime);
}

/// Разбор значения члена Enum/Variant из элемента, нормализованного `dictElements(..., kSumMember)`
/// (безнарный член приходит с `value == nullptr`). `outValue` — узел-значение либо nullptr.
/// Возвращает false, если значение нелитерально (массив/словарь/диапазон): диагностика уже выдана
/// (`containerKind` — "enum"/"variant" для текста сообщения), вызывающий НЕ эмитит. ЕДИНАЯ точка.
[[nodiscard]] inline bool resolveEnumVariantMemberValue(CppEmitContext& ectx, const DictElement& element, std::string_view containerKind,
                                                        std::string_view containerTrust, const AstNodeBase*& outValue) {
    outValue = element.value;
    if (outValue != nullptr && !is_literal_kind(outValue->kind())) {
        ectx.m_services.report(element.range, trust::transpiler::DiagId::Codegen, "member value {} '{}' (array/dictionary/range) is not implemented yet",
                               containerKind, containerTrust);
        return false;
    }
    return true;
}

/// Временное снятие forward-режима заголовка на время эмиссии ОДНОГО метода.
class BodyEmitInHeaderGuard {
  public:
    explicit BodyEmitInHeaderGuard(CppEmitContext& ectx)
    : m_ectx(ectx)
    , m_saved(ectx.m_mode.forwardDeclOnly) {
        m_ectx.m_mode.forwardDeclOnly = false;
    }
    ~BodyEmitInHeaderGuard() { m_ectx.m_mode.forwardDeclOnly = m_saved; }
    BodyEmitInHeaderGuard(const BodyEmitInHeaderGuard&) = delete;
    BodyEmitInHeaderGuard& operator=(const BodyEmitInHeaderGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    bool m_saved;
};

/// Временная УСТАНОВКА forward-режима заголовка: сигнатура без тела (прототип). Нужна для
/// single-file эмиссии владельца с вложенными типами — тела методов выносятся out-of-line
/// (после определения вложенного типа и `std::formatter`), а в самой эмиссии прототипа
/// по умолчанию forward-режим НЕ активен.
class PrototypeEmitGuard {
  public:
    explicit PrototypeEmitGuard(CppEmitContext& ectx)
    : m_ectx(ectx)
    , m_saved(ectx.m_mode.forwardDeclOnly) {
        m_ectx.m_mode.forwardDeclOnly = true;
    }
    ~PrototypeEmitGuard() { m_ectx.m_mode.forwardDeclOnly = m_saved; }
    PrototypeEmitGuard(const PrototypeEmitGuard&) = delete;
    PrototypeEmitGuard& operator=(const PrototypeEmitGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
    bool m_saved;
};

/// Направляет вывод (`append` в `file`) в ХВОСТ артефакта (postlude, после тела и всех `namespace`)
/// на время жизни guard'а. Нужно для кода, обязанного стоять после пользовательских `namespace`:
/// `std::formatter<T>` для типа в `ns` и out-of-line методы владельца, использующие форматтер.
class PostludeEmitGuard {
  public:
    PostludeEmitGuard(CppEmitContext& ectx, MapperFile file)
    : m_ectx(ectx) {
        m_ectx.setPostludeTarget(file);
    }
    ~PostludeEmitGuard() { m_ectx.setPostludeTarget(std::nullopt); }
    PostludeEmitGuard(const PostludeEmitGuard&) = delete;
    PostludeEmitGuard& operator=(const PostludeEmitGuard&) = delete;

  private:
    CppEmitContext& m_ectx;
};

} // namespace trust