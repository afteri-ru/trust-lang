#ifndef BUILTIN_STRING_IMPL_TEST_UTIL_HPP
#define BUILTIN_STRING_IMPL_TEST_UTIL_HPP
// test/unit/transpiler/builtin_string_impl_test_util.hpp
// Реализация шаблона `std::basic_string<Elem, Traits, Alloc>` для юнит-тестов кодогенерации без загрузчика stdlib.
//
// По модели встроенных типов интерфейс строк (`:std::basic_string`) предобъявлен в ядре,
// а C++-класс-шаблон задаётся реализацией stdlib/core/stdcpp/string.src.
// Юнит-тесты транслируют без загрузчика stdlib, поэтому сеют C++-имя шаблона напрямую в target.
#include "support/cpp_facts_test_util.hpp"

namespace trust {

inline void seedStringRuntimeImpl(Context& ctx) {
    const TypeReadModel& read = ctx.readTypes();
    // Абстрактный `:std::basic_string` — реализация шаблона (C++-имя шаблона); семейства рендерятся aliases.
    if (!test::builtinImplemented(read, ctx.target(), type::BasicString)) {
        const TypeId strId = read.getType(type::BasicString);
        CppTypeFacts facts;
        facts.cppTemplate = "std::basic_string";
        facts.preprocIncludes.emplace_back("#include <string>");
        ctx.target().typeCppFacts().set(read.store().cppFactsKeyOf(read.store().desugaredTypeId(strId)), std::move(facts));
    }
}

} // namespace trust
#endif // BUILTIN_STRING_IMPL_TEST_UTIL_HPP