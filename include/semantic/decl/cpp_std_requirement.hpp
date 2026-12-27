#pragma once
// Материализация требования стандарта `@[cpp_std@]`, объявленного на объявлении ТИПА, в целевые
// C++-факты типа (`CppTypeFacts`, [target.facts-owner]). Тип регистрируется ВСЕГДА; требование проверяется ON-USE
// кодогеном (TypeNameResolver), а НЕ при эмиссии объявления — иначе зонтичный `\std();` отвергал бы
// любую программу под младший стандарт лишь из-за загрузки модуля (напр. Float16 под c++23).
// Носители — имя слева/узел объявления; `@[cpp_std@]` ОБЛАСТИ распространён на объявления
// (`propagateScopeStdAttributes`), локальный приоритетнее (единая точка чтения, [fact.owner]).

#include "session/context.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "target/cpp_include.hpp"
#include "target/cpp_standard.hpp"
#include "types/type_id.hpp"
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace trust {

/// Материализовать требование стандарта объявления ТИПА в целевые факты его КАНОНИЧЕСКОГО ключа
/// (как cppName/include/libs). ЭФФЕКТИВНОЕ окно: явный `@[cpp_std("c++NN"[,"removed"])@]` ПЕРЕБИВАЕТ;
/// при его отсутствии окно ВЫВОДИТСЯ из `@[include("hdr","c++NN"…)@]` (см. `effectiveDeclStdWindow`).
/// Носители проверяются по порядку (первый с непустым окном выигрывает); запись стандарта НЕ помечает
/// тип «реализованным» (тип регистрируется всегда).
inline void materializeDeclaredTypeCppStd(Context& ctx, TypeId typeId, std::initializer_list<const AstNodeBase*> carriers) {
    if (typeId == INVALID_TYPE_ID) {
        return;
    }
    const std::optional<AttrId> cppStdId = ctx.attrs().lookup(attr::CppStd);
    const std::optional<AttrId> includeId = ctx.attrs().lookup(attr::Include);
    CppStdWindow window;
    for (const AstNodeBase* carrier : carriers) {
        const AstNodeAttr* node = carrier != nullptr ? carrier->as_attr() : nullptr;
        if (node == nullptr) {
            continue;
        }
        const std::vector<std::string>* cppStdArgs = (cppStdId.has_value() && node->has_attr(*cppStdId)) ? node->attr_args(*cppStdId) : nullptr;
        const std::vector<std::string>* includeArgs = (includeId.has_value() && node->has_attr(*includeId)) ? node->attr_args(*includeId) : nullptr;
        CppStdWindow current = effectiveDeclStdWindow(cppStdArgs, includeArgs);
        if (!current.empty()) {
            window = current;
            break;
        }
    }
    if (window.empty()) {
        return;
    }
    const TypeId key = ctx.readTypes().store().cppFactsKeyOf(ctx.readTypes().store().desugaredTypeId(typeId));
    ctx.target().typeCppFacts().setCppStandard(key, window.min, window.removed);
}

} // namespace trust
