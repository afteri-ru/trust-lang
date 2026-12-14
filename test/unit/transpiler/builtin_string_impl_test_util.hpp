#ifndef BUILTIN_STRING_IMPL_TEST_UTIL_HPP
#define BUILTIN_STRING_IMPL_TEST_UTIL_HPP
// test/unit/transpiler/builtin_string_impl_test_util.hpp
// Реализация шаблона `Str<Elem>` для юнит-тестов кодогенерации без загрузчика stdlib.
//
// По модели встроенных типов интерфейс строк (`:Str`, `Str<Elem>`) предобъявлен в ядре,
// а C++-класс-шаблон ГЕНЕРИРУЕТСЯ из провайдера stdlib/builtin/string.src.
// Юнит-тесты транслируют без загрузчика stdlib, поэтому сеют C++-имя шаблона напрямую в target.
#include "support/cpp_facts_test_util.hpp"

namespace trust {

inline void seedStringRuntimeImpl(Context& ctx) {
    const TypeReadModel& read = ctx.readTypes();
    // Абстрактный `:Str` — реализация шаблона (C++-имя шаблона); семейства рендерятся aliases.
    if (!test::builtinImplemented(read, ctx.target(), type::Str)) {
        const TypeId strId = read.getType(type::Str);
        CppTypeFacts facts;
        facts.cppTemplate = "trust::TString";
        facts.preprocIncludes.emplace_back("#include \"trust/string_support.hpp\"");
        ctx.target().typeCppFacts().set(read.store().cppFactsKeyOf(read.store().desugaredTypeId(strId)), std::move(facts));
    }
}

} // namespace trust
#endif // BUILTIN_STRING_IMPL_TEST_UTIL_HPP